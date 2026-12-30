/*
 * rtsplit.c -- the PPC side and the interrupts of a Run68K round trip.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define _LVOAllocMem     -198
#define _LVOFreeMem      -210
#define _LVOCacheClearU  -636
#define _LVODelay        -198

/* the card: pp_DeviceID and pp_BridgeConfig in the library's base, as tests/killack and tests/rcwlr read them */
#define OFFS_DEVICEID   0x40
#define OFFS_BRIDGECFG  0x44
#define DEVICE_MPC107   0x0004UL
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL
#define DEVICE_HARRIER  0x480BUL

#define STAGE_BYTES     16
#define CODE_EMPTY      0               /* rts */
#define CODE_BELL       4               /* jsr -108(a6) / rts */

#define N_PP            1000UL
#define N_RT            500UL
#define N_POST          500UL
#define N_BELL          500UL
#define N_WARM          50UL

/* the 68k routines: 4E75 4E71 (rts, nop) and 4EAE FF94 4E75 4E71 (jsr -108(a6), rts, nop) */
static const ULONG code68k[2] = { 0x4E754E71UL, 0x4EAEFF94UL };
static const ULONG code68kTail = 0x4E754E71UL;

ASMFUNC0(ULONG, tb, "\tmftb\tr3")
ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

/* rtsplit.s: the one SMALLCONTEXT handler */
extern ULONG tsHandler(struct XContext* xc);

static volatile ULONG g_stamp[2];               /* calls, and the time base at the last call */

static volatile ULONG g_stop, g_childDone, g_childMask, g_mainMask;
static struct TaskPPC* volatile g_mainTask;
static struct TaskPPC* volatile g_childTask;

static ULONG g_a[N_PP];
static ULONG g_b[N_PP];
static ULONG g_c[N_PP];
static ULONG g_sorted[N_PP];

/* ticks of the time base in a millisecond: the measured rate, set once the clock has been checked */
static ULONG g_D = 1;

static const char* card(ULONG dev)
{
    if (dev == DEVICE_MPC8343E) { return "MPC8343E (K1 or PCI M1)"; }
    if (dev == DEVICE_MPC8314E) { return "MPC8314E (PCIe M1)"; }
    if (dev == DEVICE_HARRIER)  { return "Harrier"; }
    if (dev == DEVICE_MPC107)   { return "MPC107"; }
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

static ULONG getInfo1(ULONG tag)
{
    struct TagItem ti[2];

    ti[0].ti_Tag  = tag;
    ti[0].ti_Data = 0xDEADBEEFUL;
    ti[1].ti_Tag  = TAG_END;
    ti[1].ti_Data = 0;
    GetInfo(ti);
    return ti[0].ti_Data;
}

static void sortUL(ULONG* a, ULONG n)
{
    ULONG gap, i, j, v;

    for (gap = n / 2; gap > 0; gap = gap / 2)
    {
        for (i = gap; i < n; i++)
        {
            v = a[i];
            for (j = i; (j >= gap) && (a[j - gap] > v); j = j - gap)
            {
                a[j] = a[j - gap];
            }
            a[j] = v;
        }
    }
}

/* ticks to microseconds, whole and tenths, at the measured rate (up to 4,000,000 ticks) */
static ULONG usWhole(ULONG t)
{
    if (t > 4000000UL) { t = 4000000UL; }
    return (t * 1000UL) / g_D;
}

static ULONG usTenth(ULONG t)
{
    ULONG x;

    if (t > 4000000UL) { t = 4000000UL; }
    x = (t * 1000UL) % g_D;
    return (x * 10UL) / g_D;
}

/* a line of figures for n timed values: minimum, median, mean, 90th and 99th percentile, maximum; the median is returned */
static ULONG stats(const char* what, const ULONG* a, ULONG n)
{
    ULONG i, sum = 0, minT, maxT, med, p90, p99;

    for (i = 0; i < n; i++)
    {
        g_sorted[i] = a[i];
        sum += a[i];
    }
    sortUL(g_sorted, n);
    minT = g_sorted[0];
    maxT = g_sorted[n - 1];
    med  = g_sorted[n / 2];
    p90  = g_sorted[(n * 90UL) / 100UL];
    p99  = g_sorted[(n * 99UL) / 100UL];
    printf("    %-30s min %lu.%lu, median %lu.%lu, mean %lu.%lu, 90th %lu.%lu, 99th %lu.%lu, max %lu.%lu us\n",
           what, usWhole(minT), usTenth(minT), usWhole(med), usTenth(med), usWhole(sum / n), usTenth(sum / n),
           usWhole(p90), usTenth(p90), usWhole(p99), usTenth(p99), usWhole(maxT), usTenth(maxT));
    return med;
}

void childMain(void)
{
    LONG bit = AllocSignalPPC(-1);
    ULONG mask = (bit >= 0) ? (1UL << bit) : 0;

    g_childMask = mask;
    SignalPPC(g_mainTask, g_mainMask);                  /* ready */
    while (mask)
    {
        WaitPPC(mask);
        if (g_stop)
        {
            break;
        }
        SignalPPC(g_mainTask, g_mainMask);
    }
    if (bit >= 0)
    {
        FreeSignalPPC(bit);
    }
    g_childDone = 1;
}

static struct TaskPPC* spawn(void (*code)(void), char* name)
{
    struct TagItem ti[6];

    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)code;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)name;
    ti[2].ti_Tag  = TASKATTR_PRI;
    ti[2].ti_Data = 0;
    ti[3].ti_Tag  = TASKATTR_STACKSIZE;
    ti[3].ti_Data = 16384;
    ti[4].ti_Tag  = TASKATTR_R2;
    ti[4].ti_Data = getR2();
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;
    return CreateTaskPPC(ti);
}

/* n timed calls of the 68k code at code; the ticks of each go to out; 1 if all went well */
static int timeCalls(ULONG code, ULONG n, ULONG* out)
{
    struct PPCArgs pa;
    ULONG i, t0, t1;

    for (i = 0; i < n; i++)
    {
        clearArgs(&pa);
        pa.PP_Code           = (APTR)code;
        pa.PP_Offset         = 0;
        pa.PP_Regs[PPREG_A6] = (ULONG)PowerPCBase;
        t0 = tb();
        if (Run68K(&pa) != PPERR_SUCCESS)
        {
            return 0;
        }
        t1 = tb();
        if (out)
        {
            out[i] = t1 - t0;
        }
    }
    return 1;
}

int main(void)
{
    struct Library* sysBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    struct Library* dosBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_DosLib;
    struct PPCArgs  pa;
    struct TagItem  ti[6];
    ULONG dev = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DEVICEID);
    ULONG cfg = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_BRIDGECFG);
    ULONG stage = 0, busclock, modelD, ticksCal = 0, ratio100;
    ULONG i, t0, t1, th, t2, medPP, medRT, medPost, medWait, medA, medB, medR, ran0, ranMissed = 0;
    LONG  mainBit = -1;
    APTR  xlock = NULL;
    int   haveChild = 0;

    printf("rtsplit -- the PPC side and the interrupts of a Run68K round trip (G1 C)\n\n");
    printf("  card: %s, device id 0x%04lx, the card's registers at 0x%08lx\n", card(dev), dev, cfg);
    fflush(stdout);

    if ((dev != DEVICE_MPC8343E) && (dev != DEVICE_MPC8314E) && (dev != DEVICE_HARRIER) && (dev != DEVICE_MPC107))
    {
        printf("  this card is not one the program knows\n\nINCONCLUSIVE\n");
        return 5;
    }

    /* the 68k routines, in PPC RAM */
    stage = libcall(sysBase, _LVOAllocMem, STAGE_BYTES, MEMF_PUBLIC | MEMF_CLEAR, 0);
    if (!stage)
    {
        printf("  AllocMem on the 68k side failed\n\nINCONCLUSIVE\n");
        return 5;
    }
    ((volatile ULONG*)stage)[0] = code68k[0];
    ((volatile ULONG*)stage)[1] = code68k[1];
    ((volatile ULONG*)stage)[2] = code68kTail;
    libcall(sysBase, _LVOCacheClearU, 0, 0, 0);

    /* the time base against the Amiga's clock */
    busclock = getInfo1(GETINFO_BUSCLOCK);
    modelD   = busclock / 4000UL;
    t0 = tb();
    libcall((APTR)dosBase, _LVODelay, 0, 100, 0);
    t1 = tb();
    ticksCal = t1 - t0;
    printf("  TIME BASE. The library's bus clock is %lu, so the time base should tick %lu times a\n"
           "  millisecond.\n", busclock, modelD);
    if (ticksCal > 2000UL)
    {
        g_D = ticksCal / 2000UL;
        ratio100 = modelD ? ((g_D * 100UL) / modelD) : 0;
        printf("  dos Delay(100) through Run68K, 2.00 s give or take one tick of 20 ms, took %lu ticks: %lu a\n"
               "  millisecond, %lu percent of the model. Every time below uses the measured rate.\n\n",
               ticksCal, g_D, ratio100);
    }
    else
    {
        g_D = modelD ? modelD : 1;
        printf("  the clock could not be measured: the model's rate is used.\n\n");
    }

    /* 1. two PPC tasks passing a signal */
    g_mainTask = FindTaskPPC(NULL);
    mainBit    = AllocSignalPPC(-1);
    if ((!g_mainTask) || (mainBit < 0))
    {
        printf("  AllocSignalPPC or FindTaskPPC failed\n\nINCONCLUSIVE\n");
        libcall(sysBase, _LVOFreeMem, STAGE_BYTES, 0, stage);
        return 5;
    }
    g_mainMask = 1UL << mainBit;
    SetSignalPPC(0, g_mainMask);
    g_childTask = spawn(childMain, "rtsplit child");
    if (g_childTask)
    {
        haveChild = 1;
        WaitTime(g_mainMask, 1000000);                  /* the child's ready signal */
    }
    if ((!haveChild) || (!g_childMask))
    {
        printf("  1. TWO PPC TASKS: the second task could not be started: not measured\n\n");
        medPP = 0;
    }
    else
    {
        for (i = 0; i < N_WARM; i++)
        {
            SignalPPC(g_childTask, g_childMask);
            WaitPPC(g_mainMask);
        }
        for (i = 0; i < N_PP; i++)
        {
            t0 = tb();
            SignalPPC(g_childTask, g_childMask);
            WaitPPC(g_mainMask);
            t1 = tb();
            g_a[i] = t1 - t0;
        }
        printf("  1. TWO PPC TASKS passing a signal back and forth, no 68k: %lu passes\n", N_PP);
        medPP = stats("one pass (two switches)", g_a, N_PP);
        printf("       so a task switch with its signal costs about %lu.%lu us\n\n", usWhole(medPP / 2), usTenth(medPP / 2));
        g_stop = 1;
        SignalPPC(g_childTask, g_childMask);
        for (i = 0; (i < 100) && (!g_childDone); i++)
        {
            WaitTime(0, 20000);
        }
    }
    FreeSignalPPC(mainBit);

    /* 2. the baseline: an empty round trip */
    if ((!timeCalls(stage + CODE_EMPTY, N_WARM, 0)) || (!timeCalls(stage + CODE_EMPTY, N_RT, g_a)))
    {
        printf("  Run68K of the empty routine failed\n\nFAIL\n");
        libcall(sysBase, _LVOFreeMem, STAGE_BYTES, 0, stage);
        return 20;
    }
    printf("  2. ROUND TRIP of a 68k routine that is just rts: %lu calls\n", N_RT);
    medRT = stats("the round trip", g_a, N_RT);
    printf("\n");

    /* 3. the post: Run68K with PPF_ASYNC returns when the frame is posted; WaitFor68K takes the rest */
    for (i = 0; i < (N_POST + N_WARM); i++)
    {
        clearArgs(&pa);
        pa.PP_Code           = (APTR)(stage + CODE_EMPTY);
        pa.PP_Offset         = 0;
        pa.PP_Flags          = PPF_ASYNC;
        pa.PP_Regs[PPREG_A6] = (ULONG)PowerPCBase;
        t0 = tb();
        if (Run68K(&pa) != PPERR_SUCCESS)
        {
            printf("  Run68K with PPF_ASYNC failed\n\nFAIL\n");
            libcall(sysBase, _LVOFreeMem, STAGE_BYTES, 0, stage);
            return 20;
        }
        t1 = tb();
        if (WaitFor68K(&pa) != PPERR_SUCCESS)
        {
            printf("  WaitFor68K failed\n\nFAIL\n");
            libcall(sysBase, _LVOFreeMem, STAGE_BYTES, 0, stage);
            return 20;
        }
        t2 = tb();
        if (i >= N_WARM)
        {
            g_a[i - N_WARM] = t1 - t0;
            g_b[i - N_WARM] = t2 - t1;
        }
    }
    printf("  3. THE POST: Run68K with PPF_ASYNC, then WaitFor68K, %lu calls\n", N_POST);
    medPost = stats("Run68K returns after", g_a, N_POST);
    medWait = stats("WaitFor68K then takes", g_b, N_POST);
    printf("       the first is the PPC's own work to build and post a call; the second is the 68k, the reply\n"
           "       and the PPC's wake-up\n\n");

    /* 4. the doorbell: a 68k routine that calls CausePPCInterrupt, a handler that stamps the time base */
    ti[0].ti_Tag  = EXCATTR_CODE;
    ti[0].ti_Data = (ULONG)&tsHandler;
    ti[1].ti_Tag  = EXCATTR_DATA;
    ti[1].ti_Data = (ULONG)g_stamp;                     /* r2 on entry: the two longwords */
    ti[2].ti_Tag  = EXCATTR_EXCID;
    ti[2].ti_Data = EXCF_INTERRUPT;
    ti[3].ti_Tag  = EXCATTR_FLAGS;
    ti[3].ti_Data = EXCF_GLOBAL | EXCF_SMALLCONTEXT;
    ti[4].ti_Tag  = EXCATTR_PRI;
    ti[4].ti_Data = 0;
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;
    xlock = SetExcHandler(ti);
    if (!xlock)
    {
        printf("  SetExcHandler failed: the doorbell part is not measured\n\n");
    }
    else
    {
        for (i = 0; i < (N_BELL + N_WARM); i++)
        {
            ran0 = g_stamp[0];
            g_stamp[1] = 0;
            clearArgs(&pa);
            pa.PP_Code           = (APTR)(stage + CODE_BELL);
            pa.PP_Offset         = 0;
            pa.PP_Regs[PPREG_A6] = (ULONG)PowerPCBase;
            t0 = tb();
            if (Run68K(&pa) != PPERR_SUCCESS)
            {
                printf("  Run68K of the doorbell routine failed\n\nFAIL\n");
                RemExcHandler(xlock);
                libcall(sysBase, _LVOFreeMem, STAGE_BYTES, 0, stage);
                return 20;
            }
            t1 = tb();
            th = g_stamp[1];
            if (g_stamp[0] != (ran0 + 1))
            {
                ranMissed++;                            /* the handler did not run exactly once for this call */
            }
            if (i >= N_WARM)
            {
                g_a[i - N_WARM] = th - t0;
                g_b[i - N_WARM] = t1 - th;
                g_c[i - N_WARM] = t1 - t0;
            }
        }
        RemExcHandler(xlock);
        printf("  4. THE DOORBELL: a 68k routine that calls CausePPCInterrupt, %lu calls; the handler ran %lu times,\n"
               "     and not exactly once for %lu of the %lu calls\n", N_BELL, g_stamp[0], ranMissed, N_BELL + N_WARM);
        medA = stats("call began to interrupt (Th - T0)", g_a, N_BELL);
        medB = stats("interrupt to return (T1 - Th)", g_b, N_BELL);
        medR = stats("the whole call (T1 - T0)", g_c, N_BELL);
        printf("       the first holds the PPC's post, the way to the 68k, the 68k's start, the doorbell and its way\n"
               "       back; the second the rest of the 68k's call, the reply and the PPC's wake-up\n\n");
        printf("  READING. The empty round trip %lu.%lu us; the PPC's own post %lu.%lu us of it, and the 68k side, the reply\n"
               "  and the wake-up %lu.%lu us after it. A pass of two PPC tasks costs %lu.%lu us. The doorbell cut the call at\n"
               "  %lu.%lu us (Th - T0) and %lu.%lu us (T1 - Th); the whole call %lu.%lu us.\n",
               usWhole(medRT), usTenth(medRT), usWhole(medPost), usTenth(medPost), usWhole(medWait), usTenth(medWait),
               usWhole(medPP), usTenth(medPP), usWhole(medA), usTenth(medA), usWhole(medB), usTenth(medB),
               usWhole(medR), usTenth(medR));
    }

    libcall(sysBase, _LVOFreeMem, STAGE_BYTES, 0, stage);
    printf("\nDONE (a measurement: no pass or fail)\n");
    return 0;
}
