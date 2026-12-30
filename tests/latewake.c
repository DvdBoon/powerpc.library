/*
 * latewake.c -- a signal that comes while WaitPPC goes to sleep wakes it at once.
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

/* The decrementer's EXCID bit is not in the public header (tests/timedexc.c). */
#define T_EXCF_DEC  (1UL << 9)

#define SWEEP       200             /* ticks: 8 us at a 25 MHz time base */
#define ROUNDS      2000            /* sweeps */
#define SECONDS     25              /* or this long */
#define ENOUGH      20              /* late wake-ups that stop the test */

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")
ASMFUNC0(ULONG, tbl, "\tmftb\tr3")
ASMFUNC1(void, setDec, ULONG, "\tmtdec\tr3")

/* Shared with the handler. */
static struct TaskPPC* volatile g_task;
static volatile ULONG           g_mask;
static volatile ULONG           g_armed;
static volatile ULONG           g_stamp;
static volatile ULONG           g_state;

ULONG handler(struct EXCContext* ctx)
{
    if (g_armed)
    {
        g_armed = 0;
        g_state = g_task->tp_Task.tc_State;
        SignalPPC(g_task, g_mask);
        g_stamp = tbl();
    }
    return EXCRETURN_NORMAL;
}

int main(void)
{
    struct TagItem ti[6];
    APTR           xlock;
    LONG           bit;
    ULONG          mask, key, n, round, t0, late, tick10, limit, start;
    ULONG          waits = 0, missed = 0, running = 0, changing = 0, lates = 0, worst = 0, firstN = 0;

    printf("latewake -- a signal that comes while WaitPPC goes to sleep\n\n");

    if ((bit = AllocSignalPPC(-1)) < 0)
    {
        printf("  no signal\n\nINCONCLUSIVE\n");
        return 5;
    }
    mask   = 1UL << bit;
    g_mask = mask;
    g_task = FindTaskPPC(NULL);

    /* the time base, against WaitTime: a wait of 100 ms */
    t0     = tbl();
    WaitTime(0, 100000);
    tick10 = (tbl() - t0) / 10;                 /* 10 ms */
    limit  = tick10 / 5;                        /* 2 ms */
    if (tick10 < 10000)
    {
        printf("  the time base does not run\n\nINCONCLUSIVE\n");
        FreeSignalPPC(bit);
        return 5;
    }

    ti[0].ti_Tag  = EXCATTR_CODE;
    ti[0].ti_Data = (ULONG)&handler;
    ti[1].ti_Tag  = EXCATTR_DATA;
    ti[1].ti_Data = getR2();
    ti[2].ti_Tag  = EXCATTR_EXCID;
    ti[2].ti_Data = T_EXCF_DEC;
    ti[3].ti_Tag  = EXCATTR_FLAGS;
    ti[3].ti_Data = EXCF_GLOBAL | EXCF_LARGECONTEXT;
    ti[4].ti_Tag  = EXCATTR_PRI;
    ti[4].ti_Data = 0;
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;
    if (!(xlock = SetExcHandler(ti)))
    {
        printf("  SetExcHandler failed\n\nINCONCLUSIVE\n");
        FreeSignalPPC(bit);
        return 5;
    }

    start = tbl();
    for (round = 0; (round < ROUNDS) && (lates < ENOUGH); round++)
    {
        for (n = 1; (n <= SWEEP) && (lates < ENOUGH); n++)
        {
            SetSignalPPC(0, mask);
            g_armed = 1;
            key     = Super();
            setDec(n);
            User(key);
            WaitPPC(mask);
            late    = tbl() - g_stamp;
            waits++;
            if (g_armed)
            {
                g_armed = 0;
                missed++;
                continue;
            }
            if (g_state == TS_CHANGING)
            {
                changing++;
            }
            else
            {
                running++;
            }
            if (late > worst)
            {
                worst = late;
            }
            if (late > limit)
            {
                lates++;
                if (!firstN)
                {
                    firstN = n;
                }
            }
        }
        if ((tbl() - start) > (tick10 * 100 * SECONDS))
        {
            break;
        }
    }
    RemExcHandler(xlock);
    FreeSignalPPC(bit);

    printf("  %lu waits in %lu sweeps of 1 to %lu ticks (10 ms = %lu ticks)\n", waits, round, (ULONG)SWEEP, tick10);
    printf("  the signal found the task running %lu times and going to sleep %lu times\n", running, changing);
    printf("  the longest from signal to wake-up: %lu us\n", worst / (tick10 / 10000));
    if (lates)
    {
        printf("  the first late one with %lu ticks\n", firstN);
    }
    if ((missed) || (!running) || (!changing))
    {
        printf("\n  0  the sweep did not cross the gap (%lu waits without the handler)\n\nINCONCLUSIVE\n", missed);
        return 5;
    }
    printf("  1  wake-ups more than 2 ms late: %lu  ", lates);
    printf("%s\n", lates ? "FAIL" : "ok");
    printf("\n%s\n", lates ? "FAIL" : "PASS");
    return lates ? 20 : 0;
}
