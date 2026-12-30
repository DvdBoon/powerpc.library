/*
 * gortwatch.c -- who picks up the PPC's messages on the 68k, and when GortInt sees them.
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

/* the library base, as tests/rtsplit, tests/rcwlr and tests/l2find read it */
#define OFFS_DEVICEID   0x40
#define OFFS_BRIDGECFG  0x44
#define OFFS_PPCMEMBASE 0x60
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL

/* lib/constants.h FIFO_END and the counts' line in struct killFIFO (lib/libstructs.h) */
#define FIFO_END        0x3C0000UL
#define DIAG_OFFSET     0x80UL
#define D_OURS          0
#define D_OTHER         1
#define D_INT2FRAMES    2
#define D_ZENFRAMES     3

#define STAGE_BYTES     16
#define CODE_EMPTY      0               /* rts */
#define CODE_BELL       4               /* jsr -108(a6) / rts */

#define N_CALLS         500UL
#define N_WARM          50UL
#define TIMEOUT_MS      30UL

static const ULONG code68k[2] = { 0x4E754E71UL, 0x4EAEFF94UL };
static const ULONG code68kTail = 0x4E754E71UL;

ASMFUNC0(ULONG, tb, "\tmftb\tr3")
ASMFUNC1(void, flushLine, ULONG, "\tdcbf\t0,r3\n\tsync")

/* gortwatch.s: the one SMALLCONTEXT handler */
extern ULONG gwHandler(struct XContext* xc);

static volatile ULONG g_stamp[2];               /* calls, and the time base at the last call */
static volatile ULONG* g_diag;
static volatile ULONG g_spin;

static ULONG g_a[N_CALLS];
static ULONG g_b[N_CALLS];
static ULONG g_c[N_CALLS];
static ULONG g_d[N_CALLS];
static ULONG g_sorted[N_CALLS];

/* ticks of the time base in a millisecond: the measured rate, set once the clock has been checked */
static ULONG g_D = 1;

static const char* card(ULONG dev)
{
    if (dev == DEVICE_MPC8343E) { return "MPC8343E (K1 or PCI M1)"; }
    if (dev == DEVICE_MPC8314E) { return "MPC8314E (PCIe M1)"; }
    return "not a K1 or an M1";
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

/* GortInt's counts, read past the PPC's data cache */
static void readDiag(ULONG* out)
{
    flushLine((ULONG)g_diag);
    out[0] = g_diag[D_OURS];
    out[1] = g_diag[D_OTHER];
    out[2] = g_diag[D_INT2FRAMES];
    out[3] = g_diag[D_ZENFRAMES];
}

static ULONG readOurs(void)
{
    flushLine((ULONG)g_diag);
    return g_diag[D_OURS];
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

/* a line of figures for n timed values; the median is returned */
static ULONG stats(const char* what, const ULONG* a, ULONG n)
{
    ULONG i, sum = 0, minT, maxT, p10, p25, med, p90, p99, mean;

    for (i = 0; i < n; i++)
    {
        g_sorted[i] = a[i];
        sum += a[i];
    }
    sortUL(g_sorted, n);
    minT = g_sorted[0];
    maxT = g_sorted[n - 1];
    p10  = g_sorted[(n * 10UL) / 100UL];
    p25  = g_sorted[(n * 25UL) / 100UL];
    med  = g_sorted[n / 2];
    p90  = g_sorted[(n * 90UL) / 100UL];
    p99  = g_sorted[(n * 99UL) / 100UL];
    mean = sum / n;
    printf("    %-34s min %lu.%lu, 10th %lu.%lu, 25th %lu.%lu, median %lu.%lu, mean %lu.%lu,\n"
           "    %-34s 90th %lu.%lu, 99th %lu.%lu, max %lu.%lu us\n",
           what, usWhole(minT), usTenth(minT), usWhole(p10), usTenth(p10), usWhole(p25), usTenth(p25),
           usWhole(med), usTenth(med), usWhole(mean), usTenth(mean),
           "", usWhole(p90), usTenth(p90), usWhole(p99), usTenth(p99), usWhole(maxT), usTenth(maxT));
    return med;
}

static void printCounts(const char* when, const ULONG* d)
{
    printf("  %s: INT2 entries with the card's message interrupt %lu, INT2 entries without it %lu,\n"
           "  messages served from INT2 %lu, messages served by ZenInt (the vertical blank) %lu\n",
           when, d[0], d[1], d[2], d[3]);
}

int main(int argc, char** argv)
{
    struct Library* sysBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    struct Library* dosBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_DosLib;
    struct PPCArgs  pa;
    struct TagItem  ti[6];
    ULONG dev = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DEVICEID);
    ULONG cfg = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_BRIDGECFG);
    ULONG mem = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_PPCMEMBASE);
    ULONG d0[4], d1[4], dLoop0[4], dLoop1[4];
    ULONG stage = 0, busclock, modelD, ticksCal, ratio100, timeoutTicks;
    ULONG i, k, t0, tg, th, t1, m0, ran0, v, noMark = 0, neither = 0, ranMissed = 0;
    ULONG medA = 0, medB = 0, medD = 0;
    APTR  xlock;

    printf("gortwatch -- who picks up the PPC's messages on the 68k, and when GortInt sees them (G1 G)\n\n");
    printf("  card: %s, device id 0x%04lx, the card's registers at 0x%08lx\n", card(dev), dev, cfg);

    if ((dev != DEVICE_MPC8343E) && (dev != DEVICE_MPC8314E))
    {
        printf("  GortInt counts on the K1 and the M1s only\n\nINCONCLUSIVE\n");
        return 5;
    }

    g_diag = (volatile ULONG*)(mem + FIFO_END + DIAG_OFFSET);
    printf("  GortInt's counts at 0x%08lx (PPC memory 0x%08lx + 0x%06lx)\n", (ULONG)g_diag, mem, FIFO_END + DIAG_OFFSET);
    readDiag(d0);
    printCounts("SINCE START", d0);
    fflush(stdout);

    if ((argc > 1) && (argv[1][0] == 'c'))
    {
        printf("\nDONE (the counts only)\n");
        return 0;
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

    /* does this library count at all: one empty call must move a count */
    readDiag(d0);
    clearArgs(&pa);
    pa.PP_Code           = (APTR)(stage + CODE_EMPTY);
    pa.PP_Regs[PPREG_A6] = (ULONG)PowerPCBase;
    if (Run68K(&pa) != PPERR_SUCCESS)
    {
        printf("  Run68K of the empty routine failed\n\nFAIL\n");
        libcall(sysBase, _LVOFreeMem, STAGE_BYTES, 0, stage);
        return 20;
    }
    readDiag(d1);
    if ((d1[0] == d0[0]) && (d1[3] == d0[3]))
    {
        printf("  a call moved neither GortInt's INT2 count nor its ZenInt count: this library keeps no\n"
               "  counts (it is older than G1 G)\n\nINCONCLUSIVE\n");
        libcall(sysBase, _LVOFreeMem, STAGE_BYTES, 0, stage);
        return 5;
    }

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
    timeoutTicks = TIMEOUT_MS * g_D;

    /* the doorbell handler */
    ti[0].ti_Tag  = EXCATTR_CODE;
    ti[0].ti_Data = (ULONG)&gwHandler;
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
        printf("  SetExcHandler failed\n\nINCONCLUSIVE\n");
        libcall(sysBase, _LVOFreeMem, STAGE_BYTES, 0, stage);
        return 5;
    }

    /* the loop */
    readDiag(dLoop0);
    k = 0;
    for (i = 0; i < (N_CALLS + N_WARM); i++)
    {
        m0   = readOurs();
        ran0 = g_stamp[0];
        g_stamp[1] = 0;
        clearArgs(&pa);
        pa.PP_Code           = (APTR)(stage + CODE_BELL);
        pa.PP_Flags          = PPF_ASYNC;
        pa.PP_Regs[PPREG_A6] = (ULONG)PowerPCBase;
        t0 = tb();
        if (Run68K(&pa) != PPERR_SUCCESS)
        {
            printf("  Run68K with PPF_ASYNC failed\n\nFAIL\n");
            RemExcHandler(xlock);
            libcall(sysBase, _LVOFreeMem, STAGE_BYTES, 0, stage);
            return 20;
        }
        tg = 0;
        while (1)
        {
            v = readOurs();
            if (v != m0)
            {
                tg = tb();
                break;
            }
            if (g_stamp[0] != ran0)
            {
                noMark++;                               /* the doorbell came first: picked up another way */
                break;
            }
            if ((tb() - t0) > timeoutTicks)
            {
                neither++;
                break;
            }
            for (g_spin = 0; g_spin < 16; g_spin++)
            {
            }
        }
        if (WaitFor68K(&pa) != PPERR_SUCCESS)
        {
            printf("  WaitFor68K failed\n\nFAIL\n");
            RemExcHandler(xlock);
            libcall(sysBase, _LVOFreeMem, STAGE_BYTES, 0, stage);
            return 20;
        }
        t1 = tb();
        th = g_stamp[1];
        if (g_stamp[0] != (ran0 + 1))
        {
            ranMissed++;
        }
        if ((i >= N_WARM) && tg && th)
        {
            g_a[k] = tg - t0;
            g_b[k] = th - tg;
            g_c[k] = t1 - th;
            g_d[k] = t1 - t0;
            k++;
        }
    }
    readDiag(dLoop1);
    RemExcHandler(xlock);

    printf("  THE LOOP: %lu calls of a 68k routine that rings the PPC's doorbell (CausePPCInterrupt), after\n"
           "  %lu to warm up. The PPC posts each call (Run68K with PPF_ASYNC), watches GortInt's count, and\n"
           "  waits for the reply; %lu calls are in the split below.\n", N_CALLS, N_WARM, k);
    if (k)
    {
        medA = stats("post to GortInt (Tg - T0)", g_a, k);
        medB = stats("GortInt to the doorbell (Th - Tg)", g_b, k);
        stats("doorbell to return (T1 - Th)", g_c, k);
        medD = stats("the whole call (T1 - T0)", g_d, k);
    }
    printf("  calls in which GortInt's count did not move before the doorbell: %lu of %lu; calls that saw\n"
           "  neither in %lu ms: %lu\n", noMark, N_CALLS + N_WARM, TIMEOUT_MS, neither);
    printf("  the doorbell handler ran %lu times, and not exactly once for %lu of the %lu calls\n",
           g_stamp[0], ranMissed, N_CALLS + N_WARM);
    printf("  DURING THE LOOP: INT2 entries with the card's message interrupt +%lu, without it +%lu,\n"
           "  messages served from INT2 +%lu, messages served by ZenInt +%lu\n",
           dLoop1[0] - dLoop0[0], dLoop1[1] - dLoop0[1], dLoop1[2] - dLoop0[2], dLoop1[3] - dLoop0[3]);
    if (k)
    {
        printf("  READING. Post to GortInt %lu.%lu us (median) of a %lu.%lu us call; GortInt to the doorbell\n"
               "  %lu.%lu us.\n", usWhole(medA), usTenth(medA), usWhole(medD), usTenth(medD),
               usWhole(medB), usTenth(medB));
    }

    libcall(sysBase, _LVOFreeMem, STAGE_BYTES, 0, stage);
    printf("\nDONE (a measurement: no pass or fail)\n");
    return 0;
}
