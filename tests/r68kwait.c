/*
 * r68kwait.c -- how long the PPC spends in calls to the 68k, while a game runs.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define _LVOFindTask    -294

#define OFFS_NUMRUN68K  0x430
#define OFFS_TIMEHI     0x54C
#define OFFS_TIMELO     0x550
#define OFFS_TIMED      0x554

#define STEP_S          5UL
#define MAX_S           600UL
#define MAX_STEPS       (MAX_S / STEP_S)

ASMFUNC0(ULONG, tbUpper, "\tmftbu\tr3")
ASMFUNC0(ULONG, tbLower, "\tmftb\tr3")

struct Sample
{
    double tb;          /* the time base, 64 bits */
    double time;        /* pp_Run68kTimeHi:Lo */
    ULONG  calls;       /* pp_Run68kTimed */
    ULONG  run68k;      /* pp_NumRun68k */
};

static struct Sample g_s[MAX_STEPS + 1];
static char          g_fbuf[16][24];
static ULONG         g_fi;
static double        g_ticksMs = 1.0;       /* time base ticks a millisecond */

static void clearArgs(struct PPCArgs* pa)
{
    LONG i;

    for (i = 0; i < (LONG)(sizeof(*pa) / 4); i++)
    {
        ((ULONG*)pa)[i] = 0;
    }
}

/* one 68k library call: PP_Code the base, a6 the base as well (tests/README, the second rule) */
static ULONG libcall(APTR base, LONG lvo, ULONG a1)
{
    struct PPCArgs pa;

    clearArgs(&pa);
    pa.PP_Code           = base;
    pa.PP_Offset         = lvo;
    pa.PP_Regs[PPREG_A6] = (ULONG)base;
    pa.PP_Regs[PPREG_A1] = a1;
    Run68K(&pa);
    return pa.PP_Regs[PPREG_D0];
}

static ULONG getInfo1(ULONG tag)
{
    struct TagItem ti[2];

    ti[0].ti_Tag  = tag;
    ti[0].ti_Data = 0;
    ti[1].ti_Tag  = TAG_END;
    ti[1].ti_Data = 0;
    GetInfo(ti);
    return ti[0].ti_Data;
}

static ULONG baseLong(ULONG offset)
{
    return *(volatile ULONG*)((ULONG)PowerPCBase + offset);
}

/* the counts and the time base, each 64-bit pair read until its upper half holds still */
static void sample(struct Sample* s)
{
    ULONG u1, u2, l;

    do
    {
        u1 = baseLong(OFFS_TIMEHI);
        l  = baseLong(OFFS_TIMELO);
        u2 = baseLong(OFFS_TIMEHI);
    } while (u1 != u2);
    s->time   = ((double)u1 * 4294967296.0) + (double)l;
    s->calls  = baseLong(OFFS_TIMED);
    s->run68k = baseLong(OFFS_NUMRUN68K);

    do
    {
        u1 = tbUpper();
        l  = tbLower();
        u2 = tbUpper();
    } while (u1 != u2);
    s->tb = ((double)u1 * 4294967296.0) + (double)l;
}

/* a value with one decimal, in one of sixteen rotating buffers */
static const char* fx(double v)
{
    char* b = g_fbuf[g_fi & 15];
    ULONG w, t;

    g_fi++;
    if (v < 0.0)
    {
        v = 0.0;
    }
    v = v + 0.05;
    w = (ULONG)v;
    t = (ULONG)((v - (double)w) * 10.0);
    if (t > 9)
    {
        t = 9;
    }
    sprintf(b, "%lu.%lu", w, t);
    return b;
}

static ULONG parseSeconds(const char* s)
{
    ULONG v = 0;

    while ((*s >= '0') && (*s <= '9'))
    {
        v = (v * 10UL) + (ULONG)(*s - '0');
        if (v > 100000UL)
        {
            break;
        }
        s++;
    }
    return v;
}

static void printTotals(const char* when, const struct Sample* s)
{
    double      ms     = s->time / g_ticksMs;
    const char* sTotal = fx(ms / 1000.0);
    const char* sCall  = "-";
    ULONG       calls  = s->calls;
    ULONG       run68k = s->run68k;

    if (calls)
    {
        sCall = fx((ms * 1000.0) / (double)calls);
    }
    printf("  %s: %lu calls to the 68k (Run68K alone: %lu), %s s in them, %s us a call\n",
           when, calls, run68k, sTotal, sCall);
}

int main(int argc, char** argv)
{
    struct Library* sysBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    struct Sample a, b;
    ULONG busclock, secs, steps, i, i0, i1, dc, dr, best = 0, posSize, offHi, offCount;
    double dtb, dt, sec, share, rate, bestShare = -1.0;
    const char *sRate, *sMs, *sShare, *sCall, *sOne;

    printf("r68kwait -- how long the PPC spends in calls to the 68k (G1 R)\n\n");

    busclock = getInfo1(GETINFO_BUSCLOCK);
    if (busclock < 4000UL)
    {
        printf("  GetInfo gives no bus clock\n\nINCONCLUSIVE\n");
        return 5;
    }
    g_ticksMs = (double)busclock / 4000.0;
    printf("  the time base at the library's bus clock / 4: %s ticks a millisecond (bus %lu Hz)\n",
           fx(g_ticksMs), busclock);

    /* is the base long enough to hold the counts: an older base ends before them */
    posSize  = (ULONG)((struct Library*)PowerPCBase)->lib_PosSize;
    offCount = OFFS_TIMED;
    offHi    = OFFS_TIMEHI;
    if (posSize < (offCount + 4UL))
    {
        printf("  the library base is %lu bytes long, too short for the counts at base + 0x%lx: this\n"
               "  library keeps none (it is older than G1 R)\n\nINCONCLUSIVE\n", posSize, offHi);
        return 5;
    }

    /* does this library keep the counts: one call to the 68k must move them */
    sample(&a);
    libcall(sysBase, _LVOFindTask, 0);
    sample(&b);
    if ((b.calls == a.calls) || (b.time <= a.time))
    {
        printf("  a call to the 68k (exec FindTask) moved neither the count at base + 0x%lx nor the time at\n"
               "  base + 0x%lx: this library keeps no such counts (it is older than G1 R)\n\nINCONCLUSIVE\n",
               offCount, offHi);
        return 5;
    }
    sOne = fx(((b.time - a.time) * 1000.0) / g_ticksMs);
    printf("  one call to the 68k here (exec FindTask): %s us\n", sOne);
    printTotals("SINCE THE LIBRARY STARTED", &b);

    if (argc < 2)
    {
        printf("\nDONE (the counts only; \"r68kwait 180\" samples for 180 seconds)\n");
        return 0;
    }

    secs = parseSeconds(argv[1]);
    if (secs < STEP_S)
    {
        secs = STEP_S;
    }
    if (secs > MAX_S)
    {
        secs = MAX_S;
    }
    steps = secs / STEP_S;
    printf("\n  SAMPLING every %lu s for %lu s. The program sleeps between the samples and makes no call\n"
           "  to the 68k until it prints.\n", STEP_S, steps * STEP_S);
    fflush(stdout);

    sample(&g_s[0]);
    for (i = 1; i <= steps; i++)
    {
        WaitTime(0, STEP_S * 1000000UL);
        sample(&g_s[i]);
    }

    printf("  interval        calls (a second, Run68K)     time in them (share)    a call\n");
    for (i = 1; i <= steps; i++)
    {
        dtb = g_s[i].tb - g_s[i - 1].tb;
        dt  = g_s[i].time - g_s[i - 1].time;
        dc  = g_s[i].calls - g_s[i - 1].calls;
        dr  = g_s[i].run68k - g_s[i - 1].run68k;
        sec = dtb / (g_ticksMs * 1000.0);
        share = 0.0;
        if (dtb > 0.0)
        {
            share = (dt * 100.0) / dtb;
        }
        rate = 0.0;
        if (sec > 0.0)
        {
            rate = (double)dc / sec;
        }
        if (share > bestShare)
        {
            bestShare = share;
            best = i;
        }
        /* every value into a variable first: no conditional in the printf (see FIXED above) */
        i0     = (i - 1) * STEP_S;
        i1     = i * STEP_S;
        sRate  = fx(rate);
        sMs    = fx(dt / g_ticksMs);
        sShare = fx(share);
        sCall  = "-";
        if (dc)
        {
            sCall = fx((dt * 1000.0) / (g_ticksMs * (double)dc));
        }
        printf("  %4lu-%4lu s  %6lu (%s, %lu)        %s ms (%s %%)      %s us\n",
               i0, i1, dc, sRate, dr, sMs, sShare, sCall);
    }
    if (best)
    {
        i0     = (best - 1) * STEP_S;
        i1     = best * STEP_S;
        sShare = fx(bestShare);
        printf("  the interval with the largest share: %lu-%lu s, %s %%\n", i0, i1, sShare);
    }
    printTotals("AT THE END", &g_s[steps]);

    printf("\nDONE (a measurement: no pass or fail)\n");
    return 0;
}
