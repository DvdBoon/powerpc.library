/*
 * waitdelete.c -- a task deleted inside WaitTime leaves no timer behind.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/tasks.h>
#include <devices/timer.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define WAITER          "waitdelete waiter"
#define HELPER          "waitdelete helper"

#define WAIT_US         300000      /* the waiter's WaitTime */
#define DELETE_US       50000       /* it is deleted this far in */
#define SPIN_MS         600         /* the helper spins past the deadline */
#define CONTROL_US      100000

#define SIGF_WAIT       (1UL<<10)

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")
ASMFUNC0(ULONG, getTBL, "\tmftbl\tr3")

static volatile ULONG          g_waiterUp;
static volatile ULONG          g_waiterBack;
static volatile ULONG          g_helperDone;
static volatile ULONG          g_spinTicks;
static volatile ULONG          g_state;
static volatile ULONG          g_sigs;
static struct TaskPPC* volatile g_waiter;

static int fails;

void waiter(void)
{
    g_waiterUp = 1;
    WaitTime(0, WAIT_US);
    g_waiterBack = 1;           /* never: it is deleted while it waits */
}

void helper(void)
{
    struct TaskPPC* w = g_waiter;
    ULONG           t0;

    t0 = getTBL();
    while ((ULONG)(getTBL() - t0) < g_spinTicks)
    {
    }
    g_state = *((volatile UBYTE*)&w->tp_Task.tc_State);
    g_sigs  = *((volatile ULONG*)&w->tp_Task.tc_SigRecvd);
    g_helperDone = 1;
}

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-52s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
}

static struct TaskPPC* makeTask(APTR code, STRPTR name, ULONG atomic)
{
    struct TaskPPC* me = FindTaskPPC(NULL);
    struct TagItem  ti[7];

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
    ti[5].ti_Tag  = atomic ? TASKATTR_ATOMIC : TAG_END;
    ti[5].ti_Data = 1;
    ti[6].ti_Tag  = TAG_END;
    ti[6].ti_Data = 0;
    return CreateTaskPPC(ti);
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

static ULONG micros(void)
{
    struct timeval t;

    GetSysTimePPC(&t);
    return t.tv_secs * 1000000UL + t.tv_micro;
}

int main(void)
{
    struct TaskPPC* w;
    ULONG           busClock, i, t0, took;

    printf("waitdelete -- a task deleted inside WaitTime leaves no timer behind (T2)\n\n");

    /* the timebase counts at a quarter of the bus clock, as GetSysTimePPC has it */
    busClock    = getInfo1(GETINFO_BUSCLOCK);
    g_spinTicks = (busClock / 4 / 1000) * SPIN_MS;
    printf("  (bus clock %lu Hz: the helper spins %lu timebase ticks)\n",
           busClock, g_spinTicks);

    if (!(w = makeTask((APTR)waiter, WAITER, 0)))
    {
        printf("  CreateTaskPPC failed\n\nFAIL\n");
        return 20;
    }
    g_waiter = w;

    for (i = 0; (!g_waiterUp) && (i < 300); i++)
    {
        WaitTime(0, 10000);
    }
    WaitTime(0, DELETE_US);     /* the waiter is asleep in its WaitTime */

    check("1 before the delete the waiter is waiting (TS_WAIT)",
          *((volatile UBYTE*)&w->tp_Task.tc_State), TS_WAIT);

    DeleteTaskPPC(w);

    if (!(makeTask((APTR)helper, HELPER, 1)))
    {
        printf("  CreateTaskPPC failed\n\nFAIL\n");
        return 20;
    }
    for (i = 0; (!g_helperDone) && (i < 300); i++)
    {
        WaitTime(0, 10000);
    }
    if (!g_helperDone)
    {
        printf("  the atomic helper did not finish within 3 s\n");
        fails++;
    }

    check("2 past its deadline the waiter is still TS_REMOVED",
          g_state, TS_REMOVED);
    check("3 and its WaitTime signal was never set",
          (g_sigs & SIGF_WAIT), 0);

    t0 = micros();
    WaitTime(0, CONTROL_US);
    took = micros() - t0;
    printf("  (the control WaitTime took %lu us)\n", took);
    check("4 a 100 ms WaitTime afterwards returns on time",
          ((took >= CONTROL_US - 10000) && (took < 1000000)), 1);

    if (g_waiterBack)
    {
        printf("  the deleted waiter ran again\n");
        fails++;
    }

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
