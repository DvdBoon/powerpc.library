/*
 * taskhook.c -- tc_Switch and tc_Launch.
 */

#include <stdio.h>

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/tasks.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")
extern ULONG readTBL(void);

/* taskhook.s */
extern void  switchHook(void);
extern void  launchHook(void);
/*
 * VOLATILE IS LOAD-BEARING. This array is written by the assembler hooks in
 * taskhook.s, from inside the library's scheduler, with nothing in this
 * translation unit that the compiler can see doing it. Without volatile it is
 * free to cache hookData[0] -- and the spin loop below reads it 40 million
 * times, so it hoists the load straight out.
 *
 * That is exactly what happened: SwitchPPC's own counters reported 175 task
 * changes while these said 1 call, and every other explanation -- the flag
 * gate, a TF_PPC collision at 0x04, the hook addresses -- checked out. The
 * earlier C-function version of the hooks had "static volatile ULONG"
 * counters; the volatile was dropped when they moved to assembler.
 */
extern volatile ULONG hookData[4];   /* switches, launches, switchR2, launchR2 */

#define SWITCHES    (hookData[0])
#define LAUNCHES    (hookData[1])
#define SWITCH_R2   (hookData[2])
#define LAUNCH_R2   (hookData[3])

static volatile ULONG g_spin;    /* the second task's heartbeat */
static volatile ULONG g_stop;

void secondTask(void)
{
    while (!g_stop)
    {
        g_spin++;
    }
}

static int fails;

static void report(const char* what, int ok, const char* detail)
{
    if (!ok)
    {
        fails++;
    }
    printf("  %-44s %-22s %s\n", what, detail, ok ? "ok" : "FAIL");
}

int main(void)
{
    struct TagItem ti[6];
    struct TaskPPC* me;
    struct TaskPPC* other;
    ULONG myR2 = getR2();
    ULONG i;
    ULONG tb0, tb1;
    char  buf[48];

    printf("taskhook -- powerpc.library tc_Switch / tc_Launch\n\n");

    me = FindTaskPPC(NULL);
    if (!me)
    {
        printf("  FindTaskPPC(NULL) returned NULL\n\nFAIL\n");
        return 20;
    }
    printf("  this task 0x%08lx, our r2 0x%08lx\n", (ULONG)me, myR2);

    *(ULONG*)&me->tp_Task.tc_Switch = (ULONG)switchHook;
    *(ULONG*)&me->tp_Task.tc_Launch = (ULONG)launchHook;
    me->tp_Task.tc_Flags |= (TF_SWITCH | TF_LAUNCH);

    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)&secondTask;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)"taskhook-helper";
    ti[2].ti_Tag  = TASKATTR_PRI;
    ti[2].ti_Data = 0;
    ti[3].ti_Tag  = TASKATTR_STACKSIZE;
    ti[3].ti_Data = 16384;
    ti[4].ti_Tag  = TASKATTR_R2;
    ti[4].ti_Data = myR2;
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;

    if (!(other = CreateTaskPPC(ti)))
    {
        me->tp_Task.tc_Flags &= ~(TF_SWITCH | TF_LAUNCH);
        printf("  CreateTaskPPC failed -- cannot force a context switch "
               "without a second task\n\nFAIL\n");
        return 20;
    }
    printf("  helper task 0x%08lx created\n", (ULONG)other);

    *(ULONG*)&other->tp_Task.tc_Switch = (ULONG)switchHook;
    *(ULONG*)&other->tp_Task.tc_Launch = (ULONG)launchHook;
    other->tp_Task.tc_Flags |= (TF_SWITCH | TF_LAUNCH);

    printf("\n  read back, to prove the writes landed:\n");
    printf("    us      flags 0x%02lx  state %lu  switch 0x%08lx  "
           "launch 0x%08lx\n",
           (ULONG)me->tp_Task.tc_Flags, (ULONG)me->tp_Task.tc_State,
           *(ULONG*)&me->tp_Task.tc_Switch, *(ULONG*)&me->tp_Task.tc_Launch);
    printf("    helper  flags 0x%02lx  state %lu  switch 0x%08lx  "
           "launch 0x%08lx\n",
           (ULONG)other->tp_Task.tc_Flags, (ULONG)other->tp_Task.tc_State,
           *(ULONG*)&other->tp_Task.tc_Switch,
           *(ULONG*)&other->tp_Task.tc_Launch);
    printf("    hooks   switch 0x%08lx  launch 0x%08lx  data 0x%08lx\n\n",
           (ULONG)switchHook, (ULONG)launchHook, (ULONG)&hookData[0]);

    /*
     * ZERO EVERY COUNTER FIRST, so the numbers below describe THE SPIN and
     * nothing else.
     *
     * Without this they accumulate over the whole program, and every printf
     * goes out through Run68K, which blocks this task and hands the CPU away.
     * The previous run showed 592 switches against about 53 quanta, so most
     * were voluntary rather than timer-driven, and the totals could not say
     * whether the decrementer preempts at all. Inside the spin there are no
     * library calls, so anything counted here is preemption.
     */
    SWITCHES = 0;
    LAUNCHES = 0;

    tb0 = readTBL();
    for (i = 0; i < 40000000UL; i++)
    {
        if (SWITCHES > 8)
        {
            break;
        }
    }
    tb1 = readTBL();

    printf("  spun %lu iteration(s), %lu timebase tick(s)\n", i, tb1 - tb0);
    printf("  = about %lu quantum(s) of 500000 ticks, so that many "
           "preemptions were due\n\n", (tb1 - tb0) / 500000UL);

    printf("  is CPUStats' periodic block running? (all zero = no)\n");
    printf("    us      activity %-6lu busy %-6lu cpuusage %-6lu "
           "quantum %lu\n",
           me->tp_Activity, me->tp_Busy, me->tp_CPUusage, me->tp_Quantum);
    printf("    helper  activity %-6lu busy %-6lu cpuusage %-6lu "
           "quantum %lu\n",
           other->tp_Activity, other->tp_Busy, other->tp_CPUusage,
           other->tp_Quantum);
    printf("    desired us %lu, helper %lu   (0 = never computed)\n\n",
           me->tp_Desired, other->tp_Desired);

    printf("  after the spin, our own two writes read back:\n");
    printf("    flags 0x%02lx  (we set 0xc0)   tc_Switch 0x%08lx\n\n",
           (ULONG)me->tp_Task.tc_Flags,
           *(ULONG*)&me->tp_Task.tc_Switch);

    sprintf(buf, "%lu call(s)", SWITCHES);
    report("1  tc_Switch is called", SWITCHES > 0, buf);

    sprintf(buf, "%lu call(s)", LAUNCHES);
    report("2  tc_Launch is called", LAUNCHES > 0, buf);

    {
        LONG diff = (LONG)SWITCHES - (LONG)LAUNCHES;

        if (diff < 0)
        {
            diff = -diff;
        }
        sprintf(buf, "differ by %ld", diff);
        report("3  the two are balanced", diff <= 1, buf);
    }

    /*
     * The helper was given our own r2 via TASKATTR_R2 and this task's r2 is
     * the same, so both hooks should see it. Weaker than it looks for
     * tc_Launch, but it does catch the scheduler passing zero, a stack
     * address, or the ExcData pattern's r2.
     */
    sprintf(buf, "0x%08lx", LAUNCH_R2);
    report("4  tc_Launch's r2 is the task's", LAUNCH_R2 == myR2, buf);

    sprintf(buf, "0x%08lx", SWITCH_R2);
    report("5  tc_Switch's r2 is usable", SWITCH_R2 != 0, buf);

    me->tp_Task.tc_Flags &= ~(TF_SWITCH | TF_LAUNCH);
    other->tp_Task.tc_Flags &= ~(TF_SWITCH | TF_LAUNCH);

    /*
     * Settle before snapshotting. A hook that had already passed the gate when
     * the clear landed still has its increment to do, and counting that
     * against the gate would be a race rather than a defect.
     */
    for (i = 0; i < 2000000UL; i++)
    {
        ;
    }

    {
        ULONG s = SWITCHES;
        ULONG l = LAUNCHES;

        for (i = 0; i < 20000000UL; i++)
        {
            ;
        }
        sprintf(buf, "+%lu / +%lu", SWITCHES - s, LAUNCHES - l);
        report("6  clearing the flags silences them",
               (SWITCHES == s) && (LAUNCHES == l), buf);
    }

    g_stop = 1;
    for (i = 0; i < 10000000UL; i++)
    {
        ;
    }

    *(ULONG*)&me->tp_Task.tc_Switch = 0;
    *(ULONG*)&me->tp_Task.tc_Launch = 0;

    printf("\n  helper heartbeat %lu\n", g_spin);
    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
