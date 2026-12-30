/*
 * proxytime.c -- the DSI proxy's wait for the 68k's answer to a load ends.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define _LVOAllocMem    -198
#define _LVOFreeMem     -210
#define _LVOCacheClearU -636

#ifndef PPERR_MISCERR
#define PPERR_MISCERR   3
#endif

/* the card: pp_DeviceID at base + 0x40, as tests/frep and decstarve */
#define OFFS_DEVICEID   0x40
#define DEVICE_MPC107   0x0004UL
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL
#define DEVICE_HARRIER  0x480BUL

/* lib/constants.h PROXY_WAIT_SECONDS: change both together */
#define BOUND_S         2UL
#define HOLD_S          (2UL * BOUND_S)

#define CODE_LONGS      7
#define CODE_BYTES      32
#define CHIP_BYTES      64
#define MAGIC           0x5051544DUL

#define FLOOD_MS        3000UL
#define FLOOD_MIN       200UL
#define PARK_MS         200UL           /* the 68k enters Disable() within this */

/* the routine, as 68k words: 4EAE FF88  5387 66FC  4EAE FF82  4E75 + a pad word */
static const ULONG code68k[CODE_LONGS] =
{
    0x4EAEFF88UL, 0x538766FCUL, 0x4EAEFF82UL, 0x4E750000UL, 0, 0, 0
};

ASMFUNC2(void, store32, volatile ULONG*, ULONG, "\tstw\tr4,0(r3)")
ASMFUNC1(ULONG, load32, volatile ULONG*, "\tlwz\tr3,0(r3)")
ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

/* the children's */
static volatile ULONG* g_addr;
static volatile ULONG  g_go;
static volatile ULONG  g_stop;
static volatile ULONG  g_done;
static volatile ULONG  g_value;
static volatile ULONG  g_loads;

static int fails;

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-62s got 0x%08lx want 0x%08lx  %s\n", what, got, want, ok ? "ok" : "FAIL");
}

static const char* cardName(ULONG dev)
{
    if (dev == DEVICE_HARRIER)  { return "Harrier"; }
    if (dev == DEVICE_MPC107)   { return "MPC107"; }
    if (dev == DEVICE_MPC8343E) { return "MPC8343E (K1 or PCI M1)"; }
    if (dev == DEVICE_MPC8314E) { return "MPC8314E (PCIe M1)"; }
    return "not known";
}

static void clearArgs(struct PPCArgs* pa)
{
    LONG i;

    for (i = 0; i < (LONG)(sizeof(*pa) / 4); i++)
    {
        ((ULONG*)pa)[i] = 0;
    }
}

static ULONG usNow(void)
{
    struct timeval t;

    GetSysTimePPC(&t);
    return t.tv_secs * 1000000UL + t.tv_micro;
}

/* one 68k library call: PP_Code the base, a6 the base as well (tests/README, the second rule) */
static ULONG libcall(APTR base, LONG lvo, ULONG d0, ULONG d1, ULONG a1)
{
    struct PPCArgs pa;

    clearArgs(&pa);
    pa.PP_Code           = base;
    pa.PP_Offset         = lvo;
    pa.PP_Regs[PPREG_A6] = (ULONG)base;
    pa.PP_Regs[PPREG_D0] = d0;
    pa.PP_Regs[PPREG_D1] = d1;
    pa.PP_Regs[PPREG_A1] = a1;
    Run68K(&pa);
    return pa.PP_Regs[PPREG_D0];
}

/* the hold routine, `count` rounds; a6 = exec. flags 0 waits for it, PPF_ASYNC does not. */
static LONG holdRun(ULONG block, ULONG sysBase, ULONG count, ULONG flags, struct PPCArgs* pa)
{
    clearArgs(pa);
    pa->PP_Code           = (APTR)block;
    pa->PP_Offset         = 0;
    pa->PP_Flags          = flags;
    pa->PP_Regs[PPREG_A6] = sysBase;
    pa->PP_Regs[PPREG_D7] = count ? count : 1;
    return Run68K(pa);
}

void loadTask(void)
{
    while (!g_go)
    {
        WaitTime(0, 5000);
    }
    g_value = load32(g_addr);
    g_done  = 1;
}

/* a child that loads for as long as it is let */
void floodTask(void)
{
    ULONG n = 0;

    while (!g_stop)
    {
        g_value = load32(g_addr);
        n++;
        g_loads = n;
    }
    g_done = 1;
}

static struct TaskPPC* makeTask(APTR code, STRPTR name)
{
    struct TaskPPC* me = FindTaskPPC(NULL);
    struct TagItem  ti[6];

    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)code;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)name;
    ti[2].ti_Tag  = TASKATTR_PRI;
    ti[2].ti_Data = (ULONG)(LONG)me->tp_Task.tc_Node.ln_Pri;
    ti[3].ti_Tag  = TASKATTR_STACKSIZE;
    ti[3].ti_Data = 16384;
    ti[4].ti_Tag  = TASKATTR_R2;
    ti[4].ti_Data = getR2();
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;
    return CreateTaskPPC(ti);
}

#define TS_GONE(t)  (*((volatile UBYTE*)&(t)->tp_Task.tc_State) == TS_REMOVED)

/* 1 = the child finished, 2 = it was torn down, 0 = neither within `limitUs` of `t0`; `maxGap` is the longest gap between two wakeups */
static int watchChild(struct TaskPPC* t, ULONG t0, ULONG limitUs, ULONG* endUs, ULONG* maxGap)
{
    ULONG last = usNow(), now;

    *maxGap = 0;
    for (;;)
    {
        WaitTime(0, 10000);
        now = usNow();
        if ((now - last) > *maxGap)
        {
            *maxGap = now - last;
        }
        last = now;
        if (g_done)
        {
            *endUs = now - t0;
            return 1;
        }
        if (TS_GONE(t))
        {
            *endUs = now - t0;
            return 2;
        }
        if ((now - t0) > limitUs)
        {
            *endUs = now - t0;
            return 0;
        }
    }
}

int main(void)
{
    struct Library* sysBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    ULONG           dev     = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DEVICEID);
    ULONG           block, chip, i, count, us, ms, perMs, holdCount = 0;
    ULONG           t0, tHold0, holdUs, endUs, maxGap, loads, waitRes;
    struct PPCArgs  pa;
    struct TaskPPC* child;
    int             res, broken = 0, inconclusive = 0;

    printf("proxytime -- the proxy's wait for the 68k's answer to a load ends (Q3)\n\n");
    printf("  card: %s, device id 0x%04lx; the bound is %lu s, the hold %lu s\n", cardName(dev), dev, BOUND_S, HOLD_S);
    fflush(stdout);

    block = libcall(sysBase, _LVOAllocMem, CODE_BYTES, MEMF_PUBLIC | MEMF_CLEAR, 0);
    chip  = libcall(sysBase, _LVOAllocMem, CHIP_BYTES, MEMF_PUBLIC | MEMF_CHIP | MEMF_CLEAR, 0);
    if ((!block) || (!chip))
    {
        printf("  AllocMem on the 68k side failed (code %lx, chip %lx)\n\nFAIL\n", block, chip);
        return 20;
    }
    for (i = 0; i < CODE_LONGS; i++)
    {
        ((volatile ULONG*)block)[i] = code68k[i];       /* ordinary stores: the block is PPC RAM */
    }
    libcall(sysBase, _LVOCacheClearU, 0, 0, 0);

    g_addr = (volatile ULONG*)chip;
    store32(g_addr, MAGIC);                             /* a proxied store: chip RAM is Amiga memory */

    /* phase 0: the harness */
    g_go = 1; g_stop = 0; g_done = 0; g_value = 0;
    child = makeTask((APTR)loadTask, (STRPTR)"proxytime harness");
    if (!child)
    {
        printf("  CreateTaskPPC failed\n\nFAIL\n");
        return 20;
    }
    t0  = usNow();
    res = watchChild(child, t0, 5000000UL, &endUs, &maxGap);
    if ((res != 1) || (g_value != MAGIC))
    {
        printf("  control: with the 68k answering, the child %s and read 0x%08lx, not 0x%08lx\n",
               res == 1 ? "finished" : (res == 2 ? "was torn down" : "did not finish"), (ULONG)g_value, MAGIC);
        inconclusive = 1;
    }
    else
    {
        printf("  harness: a proxied load of the chip RAM longword returned its value, in %lu ms\n", endUs / 1000UL);
    }

    /* the calibration of the 68k's loop; each run is Disable()d for a fraction of a second */
    if (!inconclusive)
    {
        count = 100000;
        us    = 0;
        for (i = 0; i < 6; i++)
        {
            t0 = usNow();
            if (holdRun(block, (ULONG)sysBase, count, 0, &pa) != PPERR_SUCCESS)
            {
                printf("  Run68K of the hold routine failed\n");
                broken = 1;
                break;
            }
            us = usNow() - t0;
            if (us >= 120000UL)
            {
                break;
            }
            ms = us / 1000UL;
            if (!ms)
            {
                ms = 1;
            }
            count = (count / ms) * 200UL;
            if (count > 0x3FFFFFFFUL)
            {
                count = 0x3FFFFFFFUL;
            }
        }
        if (!broken)
        {
            ms    = us / 1000UL;
            perMs = ms ? (count / ms) : count;
            if ((us < 20000UL) || (!perMs))
            {
                printf("  control: the 68k's loop could not be timed (%lu rounds took %lu us)\n", count, us);
                inconclusive = 1;
            }
            else if (perMs > 1000000UL)
            {
                printf("  control: the 68k's loop is too fast to count %lu s with a longword (%lu rounds a ms)\n", HOLD_S, perMs);
                inconclusive = 1;
            }
            holdCount = perMs * (HOLD_S * 1000UL);
            printf("  the 68k's loop: %lu rounds a millisecond; %lu rounds for %lu s\n", perMs, holdCount, HOLD_S);
            fflush(stdout);
        }
    }

    if (broken)
    {
        libcall(sysBase, _LVOFreeMem, CODE_BYTES, 0, block);
        libcall(sysBase, _LVOFreeMem, CHIP_BYTES, 0, chip);
        printf("\nFAIL\n");
        return 20;
    }
    if (inconclusive)
    {
        libcall(sysBase, _LVOFreeMem, CODE_BYTES, 0, block);
        libcall(sysBase, _LVOFreeMem, CHIP_BYTES, 0, chip);
        printf("\nINCONCLUSIVE\n");
        return 5;
    }

    /* phase 1: the hold, and one load during it. Nothing is printed until it is over. */
    g_go = 0; g_stop = 0; g_done = 0; g_value = 0;
    child = makeTask((APTR)loadTask, (STRPTR)"proxytime load");
    if (!child)
    {
        printf("  CreateTaskPPC failed\n\nFAIL\n");
        return 20;
    }
    printf("  holding the 68k in Disable() for %lu s and loading from the PPC meanwhile; nothing prints until it is over\n", HOLD_S);
    fflush(stdout);

    tHold0 = usNow();
    if (holdRun(block, (ULONG)sysBase, holdCount, PPF_ASYNC, &pa) != PPERR_SUCCESS)
    {
        printf("  Run68K with PPF_ASYNC failed\n\nFAIL\n");
        return 20;
    }
    WaitTime(0, PARK_MS * 1000UL);                      /* the 68k is deaf by now */
    g_go = 1;
    t0   = usNow();
    res  = watchChild(child, t0, (HOLD_S + 4UL) * 1000000UL, &endUs, &maxGap);
    g_stop = 1;

    /* the end of the hold: WaitFor68K returns when the 68k has come out of Disable() */
    waitRes = WaitFor68K(&pa);
    holdUs  = usNow() - tHold0;
    printf("  the hold lasted %lu ms (Run68K to WaitFor68K; WaitFor68K returned %lu)\n", holdUs / 1000UL, waitRes);
    printf("  the child: %s after %lu ms; the PPC stood still for %lu ms at the longest\n",
           res == 1 ? "finished (the load was answered)" : (res == 2 ? "was torn down (the load was refused)" : "was still waiting"),
           endUs / 1000UL, maxGap / 1000UL);

    if (holdUs < (BOUND_S * 1500000UL))
    {
        printf("  control: the hold lasted less than 1.5 times the bound: the 68k's loop ran faster than it was timed\n");
        inconclusive = 1;
    }
    else
    {
        check("Q3.1 the load during the hold was refused (task torn down)", res == 2, 1);
        if (res == 2)
        {
            check("Q3.2 ... after about the bound: 0.8 to 1.5 times", (endUs >= (BOUND_S * 800000UL)) && (endUs <= (BOUND_S * 1500000UL)), 1);
        }
        check("Q3.3 the PPC stood still for less than 1.5 times the bound", maxGap < (BOUND_S * 1500000UL), 1);
    }

    /* phase 2: the 68k answers again; the library is whole */
    if (!inconclusive)
    {
        g_go = 1; g_stop = 0; g_done = 0; g_value = 0;
        child = makeTask((APTR)loadTask, (STRPTR)"proxytime after");
        if (!child)
        {
            printf("  CreateTaskPPC failed\n");
            fails++;
        }
        else
        {
            t0  = usNow();
            res = watchChild(child, t0, 5000000UL, &endUs, &maxGap);
            check("Q3.4 a load once the 68k answers again returns the value", (res == 1) ? (ULONG)g_value : 0UL, MAGIC);
        }
    }

    /* phase 3: a flood of loads with the 68k answering */
    if (!inconclusive)
    {
        g_go = 1; g_stop = 0; g_done = 0; g_value = 0; g_loads = 0;
        printf("  flooding: loads for %lu ms with the 68k answering\n", FLOOD_MS);
        fflush(stdout);
        child = makeTask((APTR)floodTask, (STRPTR)"proxytime flood");
        if (!child)
        {
            printf("  CreateTaskPPC failed\n");
            fails++;
        }
        else
        {
            t0  = usNow();
            for (;;)
            {
                WaitTime(0, 10000);
                if (TS_GONE(child) || ((usNow() - t0) >= (FLOOD_MS * 1000UL)))
                {
                    break;
                }
            }
            loads = g_loads;
            if (TS_GONE(child))
            {
                printf("  FAIL  the flood's child was torn down after %lu loads: a load was refused with the 68k answering\n"
                       "        (a window on the 68k side, r0 = 4554494D: the ID_DONE was overwritten by ID_FREE before it was seen)\n", loads);
                fails++;
            }
            else
            {
                g_stop = 1;
                for (i = 0; (i < 300) && (!g_done); i++)
                {
                    WaitTime(0, 10000);
                }
                printf("  the flood made %lu loads in %lu ms\n", loads, (usNow() - t0) / 1000UL);
                check("Q3.5 the flood's child was alive at the end, and made enough loads", loads >= FLOOD_MIN, 1);
            }
        }
    }

    libcall(sysBase, _LVOFreeMem, CODE_BYTES, 0, block);
    libcall(sysBase, _LVOFreeMem, CHIP_BYTES, 0, chip);

    if (inconclusive)
    {
        printf("\nINCONCLUSIVE\n");
        return 5;
    }
    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
