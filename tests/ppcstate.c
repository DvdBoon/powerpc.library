/*
 * ppcstate.c -- HW_PPCSTATE answers PPCSTATEF_APPRUNNING while a task is ready.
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

#define HW_PPCSTATE_FLAG    13UL

#define SPIN_SAMPLES    20
#define SLEEP_SAMPLES   10
#define ROUNDS          250             /* 20 ms waits for a helper: about five seconds */

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static volatile ULONG g_spinUp, g_spinStop, g_spinDone, g_spins;
static volatile ULONG g_sleepUp, g_sleepDone;

void spinner(void)
{
    g_spinUp = 1;
    while (!g_spinStop)
    {
        g_spins++;
    }
    g_spinDone = 1;
}

void sleeper(void)
{
    g_sleepUp = 1;
    WaitTime(0, 3000000);
    g_sleepDone = 1;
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

static ULONG waitFlag(volatile ULONG* flag)
{
    ULONG rounds;

    for (rounds = 0; (!*flag) && (rounds < ROUNDS); rounds++)
    {
        WaitTime(0, 20000);
    }
    return *flag;
}

static ULONG state(void)
{
    return SetHardware(HW_PPCSTATE_FLAG, NULL);
}

int main(void)
{
    ULONG s, n2, n4, nOther, i;
    int   fails = 0;

    printf("ppcstate -- HW_PPCSTATE answers APPRUNNING while a task is ready (C8)\n\n");

    printf("  with no helper: state %lu (1 = POWERSAVE, 2 = APPACTIVE, 4 = APPRUNNING)\n\n", state());

    /* C1: a helper asleep in WaitTime, the waiting list non-empty and the ready list empty */
    if ((!spawn(sleeper, "ppcstate sleeper")) || (!waitFlag(&g_sleepUp)))
    {
        printf("  the helper that sleeps did not start\n\nINCONCLUSIVE\n");
        return 5;
    }
    WaitTime(0, 5000);                      /* it is in WaitTime by now */
    n2 = n4 = nOther = 0;
    for (i = 0; i < SLEEP_SAMPLES; i++)
    {
        s = state();
        if (s == 2)      n2++;
        else if (s == 4) n4++;
        else             nOther++;
        WaitTime(0, 1000);
    }
    printf("  C1 a helper asleep in WaitTime, %d samples: 2 x%lu, 4 x%lu, other x%lu\n",
           SLEEP_SAMPLES, n2, n4, nOther);
    if (n4)
    {
        printf("     another task was ready, so this run says nothing about the ready list\n\nINCONCLUSIVE\n");
        waitFlag(&g_sleepDone);
        return 5;
    }
    if (n2 != SLEEP_SAMPLES)
    {
        fails++;
    }
    printf("  C1 every sample is 2, APPACTIVE: %s\n\n", (n2 == SLEEP_SAMPLES) ? "ok" : "FAIL");
    waitFlag(&g_sleepDone);                 /* the helper's three seconds are over */

    /* T1: a helper that spins, the ready list non-empty whenever this task runs */
    if ((!spawn(spinner, "ppcstate spinner")) || (!waitFlag(&g_spinUp)))
    {
        printf("  the helper that spins did not start\n\nINCONCLUSIVE\n");
        g_spinStop = 1;
        return 5;
    }
    n2 = n4 = nOther = 0;
    for (i = 0; i < SPIN_SAMPLES; i++)
    {
        s = state();
        if (s == 2)      n2++;
        else if (s == 4) n4++;
        else             nOther++;
        WaitTime(0, 2000);
    }
    g_spinStop = 1;
    printf("  T1 a helper that spins, %d samples: 2 x%lu, 4 x%lu, other x%lu\n",
           SPIN_SAMPLES, n2, n4, nOther);
    if (n4 != SPIN_SAMPLES)
    {
        fails++;
    }
    printf("  T1 every sample is 4, APPRUNNING: %s\n", (n4 == SPIN_SAMPLES) ? "ok" : "FAIL");
    waitFlag(&g_spinDone);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
