/*
 * decstarve.c -- an external interrupt does not restart the decrementer.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <devices/timer.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define _LVOAllocMem    -198
#define _LVOFreeMem     -210
#define _LVOCacheClearU -636

#define T_EXCF_DEC      (1UL << 9)

#define CODE_LONGS      4
#define CODE_BLOCK      16

#define BASE_MS         500UL
#define FLOOD_US        400000UL
#define GAP_US          300UL
#define CAL_CALLS       40UL
#define CAL_DELAY       20000UL
#define MIN_BASE_DECS   5UL
#define MIN_FLOOD_MS    200UL

#define OFFS_DEVICEID   0x40
#define DEVICE_MPC107   0x0004UL
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL
#define DEVICE_HARRIER  0x480BUL

/* the flood, as 68k words: 4EAE FF94  2A06 5385  66FC 5387  66F2 4E75 */
static const ULONG code68k[CODE_LONGS] =
{
    0x4EAEFF94UL, 0x2A065385UL, 0x66FC5387UL, 0x66F24E75UL
};

/* the counters: countHandler adds 1 to the longword its r2 points at */
static volatile ULONG g_decs;
static volatile ULONG g_ints;

extern ULONG countHandler(struct XContext* xc);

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

/* the flood routine: calls CausePPCInterrupt `calls` times with `delay` between; the microseconds it took, or 0 if Run68K failed */
static ULONG flood(ULONG block, ULONG calls, ULONG delay)
{
    struct PPCArgs pa;
    ULONG          t0, us;

    clearArgs(&pa);
    pa.PP_Code           = (APTR)block;
    pa.PP_Offset         = 0;
    pa.PP_Regs[PPREG_A6] = (ULONG)PowerPCBase;
    pa.PP_Regs[PPREG_D6] = delay ? delay : 1;
    pa.PP_Regs[PPREG_D7] = calls ? calls : 1;
    t0 = usNow();
    if (Run68K(&pa) != PPERR_SUCCESS)
    {
        return 0;
    }
    us = usNow() - t0;
    return us ? us : 1;
}

static APTR install(ULONG excId, volatile ULONG* counter)
{
    struct TagItem ti[6];

    ti[0].ti_Tag  = EXCATTR_CODE;
    ti[0].ti_Data = (ULONG)&countHandler;
    ti[1].ti_Tag  = EXCATTR_DATA;
    ti[1].ti_Data = (ULONG)counter;                 /* r2 on entry: the longword to count in */
    ti[2].ti_Tag  = EXCATTR_EXCID;
    ti[2].ti_Data = excId;
    ti[3].ti_Tag  = EXCATTR_FLAGS;
    ti[3].ti_Data = EXCF_GLOBAL | EXCF_SMALLCONTEXT;
    ti[4].ti_Tag  = EXCATTR_PRI;
    ti[4].ti_Data = 0;
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;
    return SetExcHandler(ti);
}

int main(void)
{
    struct Library* sysBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    ULONG block, i, t0 = 0, baseUs = 0, calUs = 0, perIterNs = 0, delay = 0, calls = 0, floodUs = 0;
    ULONG d0 = 0, d1 = 0, i0 = 0, i1 = 0, baseDecs = 0, floodDecs = 0, floodInts = 0;
    ULONG dev = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DEVICEID);
    APTR  decLock, intLock;
    int   inconclusive = 0;
    int   fails = 0;
    int   broken = 0;

    printf("decstarve -- an external interrupt does not restart the decrementer (T1),\n"
           "             and the 68k's CausePPCInterrupt reaches the PPC (E8)\n\n");
    printf("  card: %s, device id 0x%04lx\n", cardName(dev), dev);
    fflush(stdout);

    block = libcall(sysBase, _LVOAllocMem, CODE_BLOCK, MEMF_PUBLIC | MEMF_CLEAR, 0);
    if (!block)
    {
        printf("  AllocMem on the 68k side failed\n\nFAIL\n");
        return 20;
    }
    for (i = 0; i < CODE_LONGS; i++)
    {
        ((volatile ULONG*)block)[i] = code68k[i];       /* ordinary stores: the block is PPC RAM */
    }
    libcall(sysBase, _LVOCacheClearU, 0, 0, 0);

    decLock = install(T_EXCF_DEC, &g_decs);
    intLock = install(EXCF_INTERRUPT, &g_ints);
    if ((!decLock) || (!intLock))
    {
        printf("  SetExcHandler failed (dec %lx, int %lx)\n", (ULONG)decLock, (ULONG)intLock);
        broken = 1;
    }

    /*
     * Everything from here to "cleanup" leaves through that label: a handler
     * still registered when this program ends points into freed memory.
     */
    if (!broken)
    {
        /* 1: the baseline, this task running and no flood */
        d0 = g_decs;
        t0 = usNow();
        while ((usNow() - t0) < (BASE_MS * 1000UL))
        {
        }
        baseUs   = usNow() - t0;
        baseDecs = g_decs - d0;
        printf("  baseline, no flood: %lu decrementer exceptions in %lu ms\n", baseDecs, baseUs / 1000UL);

        /* 2: how long the 68k's delay loop takes, so that the gap between interrupts is about GAP_US */
        calUs = flood(block, CAL_CALLS, CAL_DELAY);
        if (!calUs)
        {
            printf("  Run68K of the flood routine failed\n");
            broken = 1;
        }
    }

    if (!broken)
    {
        perIterNs = (calUs * 1000UL) / (CAL_CALLS * CAL_DELAY);
        if (!perIterNs)
        {
            perIterNs = 1;
        }
        delay = (GAP_US * 1000UL) / perIterNs;
        if (delay < 1)
        {
            delay = 1;
        }
        calls = FLOOD_US / (GAP_US + 10UL);
        printf("  the 68k's delay loop: %lu ns per round; %lu calls, %lu rounds apart\n", perIterNs, calls, delay);
        fflush(stdout);

        /* 3: the flood */
        d0 = g_decs;
        i0 = g_ints;
        floodUs = flood(block, calls, delay);
        d1 = g_decs;
        i1 = g_ints;
        if (!floodUs)
        {
            printf("  Run68K of the flood routine failed\n");
            broken = 1;
        }
        else
        {
            floodDecs = d1 - d0;
            floodInts = i1 - i0;
            printf("  flood: %lu calls in %lu ms; %lu external interrupts reached the PPC, %lu decrementer exceptions\n",
                   calls, floodUs / 1000UL, floodInts, floodDecs);
        }
    }

    /* cleanup */
    if (decLock)
    {
        RemExcHandler(decLock);
    }
    if (intLock)
    {
        RemExcHandler(intLock);
    }
    libcall(sysBase, _LVOFreeMem, CODE_BLOCK, 0, block);

    if (broken)
    {
        printf("\nFAIL\n");
        return 20;
    }

    /* check 0 (E8): the 68k's CausePPCInterrupt reaches the PPC as an interrupt, at least half the calls */
    if ((floodInts * 2) < calls)
    {
        if ((dev != DEVICE_HARRIER) && (dev != DEVICE_MPC107) && (dev != DEVICE_MPC8343E) && (dev != DEVICE_MPC8314E))
        {
            printf("  control: fewer than half of the calls reached the PPC as an interrupt, "
                   "on a card this program does not know\n");
        }
        else
        {
            printf("  FAIL  %lu of %lu calls reached the PPC as an interrupt on this card: "
                   "the 68k's CausePPCInterrupt raised none (E8)\n", floodInts, calls);
            printf("\nFAIL\n");
            return 20;
        }
        printf("\nINCONCLUSIVE\n");
        return 5;
    }
    printf("  ok    %lu of %lu calls reached the PPC as an interrupt\n", floodInts, calls);

    /* the controls for check 1 */
    if (baseDecs < MIN_BASE_DECS)
    {
        printf("  control: the baseline saw only %lu decrementer exceptions, too few to compare with\n", baseDecs);
        inconclusive = 1;
    }
    if ((floodUs / 1000UL) < MIN_FLOOD_MS)
    {
        printf("  control: the flood lasted only %lu ms\n", floodUs / 1000UL);
        inconclusive = 1;
    }
    if (inconclusive)
    {
        printf("\nINCONCLUSIVE\n");
        return 5;
    }

    /* check 1 (T1): the decrementer rate in the flood, at least half the baseline's */
    printf("\n  decrementer exceptions per second: baseline %lu, flood %lu\n",
           (baseDecs * 1000000UL) / baseUs, (floodDecs * 1000000UL) / floodUs);
    if ((floodDecs * baseUs * 2) < (baseDecs * floodUs))
    {
        printf("  FAIL  the decrementer kept running in the flood at less than half its rate\n");
        fails++;
    }
    else
    {
        printf("  ok    the decrementer kept running in the flood\n");
    }

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
