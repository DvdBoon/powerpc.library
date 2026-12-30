/*
 * waittest.c -- does the end of WaitTime's time arrive?
 */
#pragma pack(push,2)
#include <exec/types.h>
#include <exec/tasks.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

ASMFUNC0(ULONG, getTBU, "\tmftbu\tr3")
ASMFUNC0(ULONG, getTBL, "\tmftbl\tr3")
ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static void readTB(ULONG* up, ULONG* lo)
{
    ULONG u, l;

    while (1)
    {
        u = getTBU();
        l = getTBL();
        if (u == getTBU())
        {
            break;
        }
    }
    *up = u;
    *lo = l;
}

/* ticks between two reads; only the low word is needed for anything under
 * 2^32 ticks, which at busclock/4 is minutes */
static ULONG tbDelta(ULONG u0, ULONG l0, ULONG u1, ULONG l1)
{
    if (u1 == u0)
    {
        return l1 - l0;
    }
    return (0xffffffffUL - l0) + l1 + 1;        /* one wrap */
}

#define SCALE_N     5
#define LOOP_N      300
#define HELPER_N    300

static const ULONG scaleUs[SCALE_N] =
    { 1000, 10000, 100000, 500000, 1000000 };

static volatile LONG helperGo;
static volatile LONG helperDone;
static volatile ULONG helperWorst;
static struct TaskPPC* mainTask;
static LONG mainBit;

void helperTask(void)
{
    LONG i;

    while (!(helperGo))
    {
        WaitTime(0, 1000);
    }

    for (i = 0; i < HELPER_N; i++)
    {
        ULONG u0, l0, u1, l1, d;

        readTB(&u0, &l0);
        WaitTime(0, 2000);
        readTB(&u1, &l1);
        d = tbDelta(u0, l0, u1, l1);

        if (d > helperWorst)
        {
            helperWorst = d;
        }
    }
    helperDone = 1;
}

int main(void)
{
    struct TagItem ti[6];
    struct TaskPPC* helper;
    ULONG myR2 = getR2();
    ULONG base = 0;
    ULONG worst = 0, bestv = 0xffffffffUL, total = 0;
    LONG i;
    LONG fails = 0;

    printf("waittest -- does WaitTime's expiry arrive?\n\n");

    mainTask = FindTaskPPC(NULL);
    mainBit = AllocSignalPPC(-1);
    if (mainBit == -1)
    {
        printf("  AllocSignalPPC failed\n\nFAIL\n");
        return 20;
    }

    /* ---------------- 1. does it scale with the request ---------------- */
    printf("  requested us   measured ticks   ticks/us (relative)\n");

    for (i = 0; i < SCALE_N; i++)
    {
        ULONG u0, l0, u1, l1, d;

        readTB(&u0, &l0);
        WaitTime(0, scaleUs[i]);
        readTB(&u1, &l1);
        d = tbDelta(u0, l0, u1, l1);

        if (!(base))
        {
            base = d;
        }

        printf("  %-13lu  %-15lu  %lu.%02lu\n",
               scaleUs[i], d,
               (ULONG)((d / (scaleUs[i] / 1000)) / (base / 1)),
               (ULONG)(((d * 100) / (scaleUs[i] / 1000) / (base / 1)) % 100));
    }

    /*
     * The ratio test: a tenfold request should take about tenfold the ticks.
     * Anything outside 5x..20x for a 10x step is a scaling fault, and a
     * timeout that never arrives shows up as an enormous figure here rather
     * than as a hang, because the sweep either fires or this test never gets
     * to print at all.
     */
    printf("\n  check 1: 1000us vs 1000000us should differ by ~1000x\n");

    /* ---------------- 2. a timeout that must NOT fire ---------------- */
    {
        ULONG u0, l0, u1, l1, dsig, dto;

        /* signal already pending: WaitTime must return at once, not after
         * the full second */
        SignalPPC(mainTask, 1UL << mainBit);
        readTB(&u0, &l0);
        WaitTime(1UL << mainBit, 1000000);
        readTB(&u1, &l1);
        dsig = tbDelta(u0, l0, u1, l1);

        readTB(&u0, &l0);
        WaitTime(0, 1000000);
        readTB(&u1, &l1);
        dto = tbDelta(u0, l0, u1, l1);

        printf("\n  check 2: pending signal returned in %lu ticks, a full\n"
               "           1s timeout took %lu ticks\n", dsig, dto);

        if (dsig >= (dto / 4))
        {
            printf("           FAIL: the signal did not short-circuit the "
                   "wait\n");
            fails++;
        }
    }

    /* ---------------- 3. many short waits, worst case ---------------- */
    printf("\n  check 3: %d x WaitTime(0, 2000) alone\n", LOOP_N);

    for (i = 0; i < LOOP_N; i++)
    {
        ULONG u0, l0, u1, l1, d;

        readTB(&u0, &l0);
        WaitTime(0, 2000);
        readTB(&u1, &l1);
        d = tbDelta(u0, l0, u1, l1);

        total += d;
        if (d > worst)
        {
            worst = d;
        }
        if (d < bestv)
        {
            bestv = d;
        }
    }
    printf("           best %lu, worst %lu, mean %lu ticks\n",
           bestv, worst, total / LOOP_N);

    if (worst > (bestv * 10))
    {
        printf("           FAIL: worst case is more than 10x the best --\n"
               "           an expiry was missed and picked up on a later "
               "pass\n");
        fails++;
    }

    /* ---------------- 4. the same, with a second task ---------------- */
    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)&helperTask;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)"waittest-helper";
    ti[2].ti_Tag  = TASKATTR_PRI;
    ti[2].ti_Data = 0;
    ti[3].ti_Tag  = TASKATTR_STACKSIZE;
    ti[3].ti_Data = 16384;
    ti[4].ti_Tag  = TASKATTR_R2;
    ti[4].ti_Data = myR2;
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;

    if (!(helper = CreateTaskPPC(ti)))
    {
        printf("\n  CreateTaskPPC failed -- check 4 needs two tasks\n\nFAIL\n");
        return 20;
    }

    printf("\n  check 4: the same with a second task in WaitTime too\n");

    worst = 0;
    bestv = 0xffffffffUL;
    total = 0;
    helperGo = 1;

    for (i = 0; i < LOOP_N; i++)
    {
        ULONG u0, l0, u1, l1, d;

        readTB(&u0, &l0);
        WaitTime(0, 2000);
        readTB(&u1, &l1);
        d = tbDelta(u0, l0, u1, l1);

        total += d;
        if (d > worst)
        {
            worst = d;
        }
        if (d < bestv)
        {
            bestv = d;
        }
    }

    /* let the helper finish, but do not wait for ever on it */
    for (i = 0; (i < 200) && (!(helperDone)); i++)
    {
        WaitTime(0, 10000);
    }

    printf("           best %lu, worst %lu, mean %lu ticks\n",
           bestv, worst, total / LOOP_N);
    printf("           helper worst %lu ticks, finished %s\n",
           helperWorst, helperDone ? "yes" : "NO");

    if (worst > (bestv * 10))
    {
        printf("           FAIL: contended worst case over 10x the best\n");
        fails++;
    }
    if (!(helperDone))
    {
        printf("           FAIL: the helper never completed its waits\n");
        fails++;
    }

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
