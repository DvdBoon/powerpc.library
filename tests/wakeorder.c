/*
 * wakeorder.c -- a task that wakes from WaitTime runs ahead of CPU-bound tasks of its priority.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/tasks.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define NSPIN       3           /* CPU-bound tasks at this task's priority */
#define RUNS        64          /* run lengths one spinner records */
#define BASE_N      20          /* waits on the idle PPC: the baseline */
#define WAKES       60          /* waits under load */
#define WAIT_US     10000       /* every wait is 10 ms */
#define WARM_US     300000      /* the spinners run this long before the first wait */
#define ROUNDS      250         /* 20 ms waits for the spinners: about five seconds */

ASMFUNC0(ULONG, getTBL, "\tmftbl\tr3")
ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static volatile ULONG g_stop, g_gap;
static volatile ULONG g_up[NSPIN], g_done[NSPIN], g_n[NSPIN];
static volatile ULONG g_run[NSPIN][RUNS];

void spinner(ULONG idx)
{
    ULONG start, last, now, n = 0, gap = g_gap;
    ULONG first = 1;

    g_up[idx] = 1;
    start = last = getTBL();
    while (!g_stop)
    {
        now = getTBL();
        if ((now - last) > gap)
        {
            /* the task was off the CPU from last to now: a run of mine ended at last */
            if (first)
            {
                first = 0;              /* the first run began at the task's start, not a slice's */
            }
            else if (n < RUNS)
            {
                g_run[idx][n] = last - start;
                n++;
            }
            start = now;
        }
        last = now;
    }
    g_n[idx]    = n;
    g_done[idx] = 1;
}

static void sortU(ULONG* a, ULONG n)
{
    ULONG i, j, v;

    for (i = 1; i < n; i++)
    {
        v = a[i];
        for (j = i; (j > 0) && (a[j - 1] > v); j--)
        {
            a[j] = a[j - 1];
        }
        a[j] = v;
    }
}

static struct TaskPPC* spawn(void (*code)(ULONG), char* name, ULONG arg)
{
    struct TagItem ti[7];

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
    ti[5].ti_Tag  = TASKATTR_R3;
    ti[5].ti_Data = arg;
    ti[6].ti_Tag  = TAG_END;
    ti[6].ti_Data = 0;
    return CreateTaskPPC(ti);
}

static ULONG allSet(volatile ULONG* flags)
{
    ULONG i;

    for (i = 0; i < NSPIN; i++)
    {
        if (!flags[i])
        {
            return 0;
        }
    }
    return 1;
}

static void waitAll(volatile ULONG* flags)
{
    ULONG rounds;

    for (rounds = 0; (!allSet(flags)) && (rounds < ROUNDS); rounds++)
    {
        WaitTime(0, 20000);
    }
}

int main(void)
{
    static char* names[NSPIN] = { "wakeorder spinner 0", "wakeorder spinner 1", "wakeorder spinner 2" };
    ULONG base[BASE_N], late[WAKES], runs[NSPIN * RUNS];
    ULONG e0, s, l, t0, t1, d, i, j, total, tpu;
    int   fails = 0;

    printf("wakeorder -- a task that wakes from WaitTime runs ahead of CPU-bound tasks of its priority (T9)\n\n");

    /* the baseline: the same wait on the idle PPC */
    for (i = 0; i < BASE_N; i++)
    {
        t0 = getTBL();
        WaitTime(0, WAIT_US);
        t1 = getTBL();
        base[i] = t1 - t0;
    }
    sortU(base, BASE_N);
    e0 = base[BASE_N / 2];
    g_gap = e0 / 100;
    tpu = e0 / WAIT_US;
    if (!tpu)
    {
        tpu = 1;
    }
    printf("  idle PPC: a wait of 10 ms takes %lu ticks (the median of %d; %lu to %lu), about %lu ticks to the microsecond\n",
           e0, BASE_N, base[0], base[BASE_N - 1], tpu);
    if (!g_gap)
    {
        printf("  the baseline wait took too few ticks to calibrate against\n\nINCONCLUSIVE\n");
        return 5;
    }

    /* the spinners, then a time for them to run before the first wait */
    for (i = 0; i < NSPIN; i++)
    {
        if (!spawn(spinner, names[i], i))
        {
            printf("  CreateTaskPPC failed for spinner %lu\n\nINCONCLUSIVE\n", i);
            g_stop = 1;
            return 5;
        }
    }
    waitAll(g_up);
    if (!allSet(g_up))
    {
        printf("  the spinners did not all start\n\nINCONCLUSIVE\n");
        g_stop = 1;
        return 5;
    }
    WaitTime(0, WARM_US);

    /* the waits under load: how long after its deadline this task runs again */
    for (i = 0; i < WAKES; i++)
    {
        t0 = getTBL();
        WaitTime(0, WAIT_US);
        t1 = getTBL();
        d = t1 - t0;
        late[i] = (d > e0) ? (d - e0) : 0;
    }
    g_stop = 1;
    waitAll(g_done);

    /* the slice: the median run of the spinners between two gaps */
    total = 0;
    for (i = 0; i < NSPIN; i++)
    {
        for (j = 0; j < g_n[i]; j++)
        {
            runs[total++] = g_run[i][j];
        }
    }
    sortU(late, WAKES);
    l = late[WAKES / 2];
    if ((total < 20) || (!allSet(g_done)))
    {
        printf("  only %lu runs of the spinners were seen: they were not sliced, or did not stop\n\nINCONCLUSIVE\n", total);
        return 5;
    }
    sortU(runs, total);
    s = runs[total / 2];
    if (s <= (3 * g_gap))
    {
        printf("  the spinners' median run is %lu ticks, not more than three gaps (%lu): what they measured is\n"
               "  not a slice\n\nINCONCLUSIVE\n", s, g_gap);
        return 5;
    }

    printf("  harness: %lu runs of the spinners seen; a slice (the median run) is %lu ticks, about %lu us\n\n",
           total, s, s / tpu);
    printf("  %d waits of 10 ms with %d spinners of the same priority:\n", WAKES, NSPIN);
    printf("    delay after the deadline: smallest %lu, median %lu, largest %lu ticks\n", late[0], l, late[WAKES - 1]);
    printf("    the median delay is %lu us, %lu percent of a slice\n\n", l / tpu, (l * 100) / s);

    if (!(l < (s / 2)))
    {
        fails++;
    }
    printf("  T1 the median delay is less than half a slice (%lu < %lu)  %s\n", l, s / 2,
           (l < (s / 2)) ? "ok" : "FAIL");

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
