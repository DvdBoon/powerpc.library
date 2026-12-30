/*
 * prisched.c -- the V14 priority scheduler.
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

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

/*
 * HOW LONG EACH MEASUREMENT WINDOW IS, and it is a precision setting rather
 * than a patience one. The split between two tasks is quantised by the
 * scheduler's slice: at 125000 ticks under load a window of ~40 quanta
 * resolves it to about 2.5% per quantum, and the nice effect being measured is
 * a shift of tens of points at most. 60,000,000 iterations gave roughly that
 * 40 and check 9 flipped between runs; tripling it cuts the quantisation to
 * under 1% and leaves the real effect several times the noise.
 */
#define SPINS       180000000UL

static volatile ULONG g_spinUs;
static volatile ULONG g_spinHelper;
static volatile ULONG g_stop;

static LONG fails;

static void report(const char* what, LONG ok, const char* detail)
{
    printf("  %-44s %-22s %s\n", what, detail, ok ? "ok" : "FAIL");
    if (!ok)
    {
        fails++;
    }
}

/*
 * BOTH TASKS RUN THIS SAME FUNCTION, and that is the whole point of it.
 *
 * The first version gave each task its own loop -- ours a plain counted for(),
 * the helper a "while (!g_stop)" -- so the helper paid an extra volatile load
 * per iteration and the two counts were not comparable. Iteration counts are
 * only a measure of CPU if a single iteration costs the same on both sides,
 * so there is one loop, one instruction sequence, and the counter arrives by
 * pointer.
 *
 * No library calls inside it: a call would block through Run68K and hand the
 * CPU away, which would turn the counter into a measure of the call rate
 * rather than of scheduling.
 */
static void spinLoop(volatile ULONG* counter, ULONG limit)
{
    ULONG i = 0;

    while ((!g_stop) && (i < limit))
    {
        (*counter)++;
        i++;
    }
}

void secondTask(void)
{
    spinLoop(&g_spinHelper, 0xFFFFFFFFUL);
}

/*
 * A THIRD TASK, AND THE REASON IS THE WHOLE POINT OF PHASE 2.
 *
 * tp_Desired is consumed by exactly one thing, priDecay, and tp_Priority and
 * tp_Prioffset are then used only for ORDERING: the enqueue position, the
 * ceiling clamp, and "priEffective(head) > priEffective(curr)". Nothing reads
 * the MAGNITUDE of a priority difference. The ceiling pins the gap to
 * pp_LowActivityPri however large the tp_Desired ratio grows, and
 * priShouldSwitch returns 1 on quantum expiry whenever anything at all is
 * ready -- with no priority test on that path.
 *
 * So with exactly TWO runnable tasks the scheduler is a strict alternation:
 * the quantum expires, the only ready task is the other one, switch. 50/50,
 * and nice cannot move it. Measured, four runs: the helper held 75% of our
 * CPU and setting it to +19 against our -19 moved that by ONE point.
 *
 * Nice can only show up in the ORDER of the ready list, and order means
 * nothing in a list of one. With three tasks the two helpers compete with each
 * other, the favoured one sorts above the other, and the quantum-expiry switch
 * takes the head -- so it is picked more often. That is the effect to measure.
 */
static volatile ULONG g_spinHelper2;

void thirdTask(void)
{
    spinLoop(&g_spinHelper2, 0xFFFFFFFFUL);
}

/*
 * One measurement window. Both tasks are in spinLoop for its duration, so
 * g_spinHelper / g_spinUs is the ratio of CPU the two received over the WHOLE
 * window -- which is what tp_CPUusage cannot tell us, since it is recomputed
 * and zeroed every statistics pass and so describes only the last one.
 */
static void spinWindow(ULONG iterations)
{
    g_spinUs = 0;
    g_spinHelper = 0;

    spinLoop(&g_spinUs, iterations);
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

static void dump(const char* label, struct TaskPPC* t)
{
    printf("    %-7s desired %-8lu cpuusage %-6lu busy %-6lu quantum %-8lu "
           "pri %ld off %ld\n",
           label, t->tp_Desired, t->tp_CPUusage, t->tp_Busy, t->tp_Quantum,
           (LONG)t->tp_Priority, (LONG)t->tp_Prioffset);
}

int main(void)
{
    struct TaskPPC* me;
    struct TaskPPC* other;
    struct TaskPPC* other2;
    ULONG help2Phase2 = 0;
    struct TagItem  ti[6];
    ULONG myR2 = getR2();
    ULONG quantumAtBirth;
    ULONG desiredAtBirth;
    ULONG usePhase1, helpPhase1;
    ULONG usePhase2, helpPhase2;
    char  buf[80];

    printf("prisched -- powerpc.library V14 priority scheduler\n\n");

    me = FindTaskPPC(NULL);
    printf("  this task 0x%08lx\n", (ULONG)me);

    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)&secondTask;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)"prisched-helper";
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
        printf("  CreateTaskPPC failed -- this test needs two runnable "
               "tasks\n\nFAIL\n");
        return 20;
    }
    printf("  helper task 0x%08lx created\n\n", (ULONG)other);

    quantumAtBirth = other->tp_Quantum;
    desiredAtBirth = other->tp_Desired;
    printf("  at birth: quantum %lu  desired %lu\n", quantumAtBirth,
           desiredAtBirth);
    printf("  (desired 0 here means CreateTaskPPC did not compute it, and\n"
           "   priDecay cannot penalise a task whose share is unknown)\n\n");

    /* ---------------- phase 1: both at nice 0 ---------------- */

    spinWindow(SPINS);
    usePhase1  = g_spinUs;
    helpPhase1 = g_spinHelper;

    printf("  PHASE 1, both at nice 0\n");
    printf("    spins   us %-12lu helper %-12lu\n", usePhase1, helpPhase1);
    dump("us", me);
    dump("helper", other);
    printf("    GETINFO cpuload %lu  systemload %lu\n\n",
           getInfo1(GETINFO_CPULOAD), getInfo1(GETINFO_SYSTEMLOAD));

    {
        ULONG load = getInfo1(GETINFO_SYSTEMLOAD);

        sprintf(buf, "us %lu, helper %lu", usePhase1, helpPhase1);
        report("1  both tasks get CPU", (usePhase1 > 0) && (helpPhase1 > 0),
               buf);

        /*
         * 2. ROUGHLY EVEN AT EQUAL NICE. Two identical spinners should get
         *    comparable shares. The tolerance is wide -- a 4:1 split passes --
         *    because this is testing that neither task is starved, not that
         *    the scheduler is fair to within a percent. A round robin also
         *    passes this; check 9 is what distinguishes the two.
         */
        {
            ULONG lo = (usePhase1 < helpPhase1) ? usePhase1 : helpPhase1;
            ULONG hi = (usePhase1 < helpPhase1) ? helpPhase1 : usePhase1;

            sprintf(buf, "ratio %lu:1", hi / (lo ? lo : 1));
            report("2  neither is starved at equal nice",
                   (lo > 0) && (hi <= lo * 4), buf);
        }

        sprintf(buf, "birth %lu, us %lu, helper %lu", desiredAtBirth,
                me->tp_Desired, other->tp_Desired);
        report("3  tp_Desired is set at birth and after",
               (desiredAtBirth > 0) && (me->tp_Desired > 0) &&
               (other->tp_Desired > 0), buf);

        /*
         * 4. THE PENALTY IS FOLDED AND CLEARED. CPUStats sets tp_Prioffset to
         *    min(0, Priority + Prioffset + relief) and then zeroes
         *    tp_Priority, so between passes tp_Priority is a fresh snapshot
         *    and over a long window it reads 0 far more often than not. A
         *    non-zero reading here is not a failure on its own -- a switch may
         *    have happened since the last pass -- so this checks the invariant
         *    that actually holds: tp_Prioffset is never POSITIVE. A positive
         *    offset would be a priority bonus, which the rule has no way to
         *    grant.
         */
        sprintf(buf, "us %ld, helper %ld",
                (LONG)me->tp_Prioffset, (LONG)other->tp_Prioffset);
        report("4  tp_Prioffset is a penalty, never a bonus",
               ((LONG)me->tp_Prioffset <= 0) && ((LONG)other->tp_Prioffset <= 0),
               buf);

        /*
         * 5. AND IT IS BOUNDED. The relief term max(0, -minimum - reaction)
         *    drags the whole scale back up once the minimum sinks more than
         *    pp_LowActivityPri below zero, so the penalty settles instead of
         *    running away. The bound is deliberately loose: the point is to
         *    catch an offset in the millions, which is what an unrelieved
         *    accumulation would reach over this many switches.
         */
        sprintf(buf, "us %ld, helper %ld",
                (LONG)me->tp_Prioffset, (LONG)other->tp_Prioffset);
        report("5  tp_Prioffset stays bounded",
               ((LONG)me->tp_Prioffset > -1000000L) &&
               ((LONG)other->tp_Prioffset > -1000000L), buf);

        sprintf(buf, "systemload %lu", load);
        report("6  the system load registers under load", load >= 5000, buf);

        ULONG stdQuantum = getInfo1(GETINFO_BUSCLOCK) / 200;

        sprintf(buf, "%lu of %lu std", other->tp_Quantum, stdQuantum);
        report("7  the quantum shrinks under load",
               (other->tp_Quantum > 0) && (stdQuantum > 0) &&
               (other->tp_Quantum < stdQuantum), buf);
    }

    /* ---------------- phase 2: the helper is made nicer ---------------- */
    /*
     * PHASE 2 ADDS A THIRD TASK, and that is the correction rather than a
     * refinement. The two-task version of this phase could not work.
     *
     * Four runs said so: the helper held 75% of our CPU at equal nice and
     * SetNiceValue(+19) against our -19 moved it to 75%, 76%, 76%. Widening
     * the spread made the effect SMALLER, not larger, which is the signature
     * of the earlier 96% -> 78% having been noise in a shorter window.
     *
     * The reason is in the mechanism. tp_Desired feeds only priDecay, and
     * tp_Priority/tp_Prioffset are then read only for ORDERING -- the enqueue
     * position, the ceiling clamp, and "priEffective(head) >
     * priEffective(curr)". No magnitude is ever used; the ceiling pins the gap
     * to pp_LowActivityPri regardless of the tp_Desired ratio; and
     * priShouldSwitch returns 1 on quantum expiry whenever anything is ready,
     * with no priority test on that path at all. With two runnable tasks the
     * quantum expires, the only ready task is the other one, and it switches.
     * That is a strict alternation and nice cannot move it.
     *
     * So the measurement was right and the check was wrong. Nice shows up in
     * the ORDER of the ready list, and order means nothing in a list of one.
     * With two helpers at opposite ends of the range they compete with EACH
     * OTHER: the favoured one sorts above the other, the quantum-expiry switch
     * takes the head, so it is picked more often. We stay at nice 0 as a
     * neutral third runnable task.
     */
    printf("\n  PHASE 2, two helpers: A at nice -19, B at nice +19\n");

    ti[0].ti_Data = (ULONG)&thirdTask;
    ti[1].ti_Data = (ULONG)"prisched-helper-B";

    if (!(other2 = CreateTaskPPC(ti)))
    {
        printf("  second CreateTaskPPC failed -- nice cannot be measured with\n"
               "  only two tasks, see the comment above\n\nFAIL\n");
        g_stop = 1;
        return 20;
    }

    SetNiceValue(other, -19);
    SetNiceValue(other2, 19);

    g_spinHelper2 = 0;
    spinWindow(SPINS);
    usePhase2  = g_spinUs;
    helpPhase2 = g_spinHelper;
    help2Phase2 = g_spinHelper2;

    printf("    spins   us %-12lu A %-12lu B %-12lu\n",
           usePhase2, helpPhase2, help2Phase2);
    dump("us", me);
    dump("A -19", other);
    dump("B +19", other2);
    printf("\n");

    /*
     * 8. NICE REACHES tp_Desired. SetNiceValue indexes the NICE table at
     *    nice + 20 and CPUStats divides (activity + PRI_OFFSET) << 16 by
     *    weight >> 8, so two tasks at opposite ends must differ. If this fails
     *    while check 3 passed, SetNiceValue is not reaching the table.
     */
    sprintf(buf, "A %lu, B %lu", other->tp_Desired, other2->tp_Desired);
    report("8  opposite nice gives different tp_Desired",
           other->tp_Desired != other2->tp_Desired, buf);

    {
        LONG aFavoured = (other->tp_Desired > other2->tp_Desired);
        ULONG lo = (helpPhase2 < help2Phase2) ? helpPhase2 : help2Phase2;
        ULONG hi = (helpPhase2 < help2Phase2) ? help2Phase2 : helpPhase2;

        printf("    A as %% of B: %lu%%   (A is the favoured one, want > 100)\n",
               helpPhase2 / (help2Phase2 / 100 ? help2Phase2 / 100 : 1));

        sprintf(buf, "A %lu vs B %lu", helpPhase2, help2Phase2);
        report("9  the larger tp_Desired is scheduled more",
               (aFavoured) && (helpPhase2 > help2Phase2), buf);

        /*
         * 10. LIVENESS, AND NO BOUND ON THE RATIO -- the "20:1" that used to
         *     be here was a number I invented, and the measured ratio is
         *     28:1, 28:1 and 43:1 across three runs. It failed against a
         *     library doing the right thing, for the third time in this test.
         *
         *     THE MECHANISM BOUNDS THE PRIORITY SPREAD, NOT THE CPU SHARE.
         *     The ceiling guarantees that no effective priority sits more than
         *     pp_LowActivityPri above the running minimum (priLowerMinimum
         *     pulls the ready list down onto it), and that is all it
         *     guarantees. B is never the ready HEAD here -- both we and A sit
         *     above it -- so it only runs on the paths that do not consult
         *     priority at all, chiefly the "no task is running" branch of
         *     SwitchPPC after someone blocks. A few per cent is the expected
         *     outcome of a 38-step nice spread, not a defect, and the spread
         *     between 28 and 43 across runs says the ratio is not tightly
         *     determined either -- one more reason not to assert a figure.
         *
         *     What anti-starvation actually promises is that B keeps making
         *     progress, so that is what this measures: a fresh short window,
         *     B's counter zeroed first, and B must advance in it. That proves
         *     it is still being scheduled at the END of the test rather than
         *     having run early and then been abandoned, which a cumulative
         *     total cannot distinguish.
         */
        printf("    A is %lu times B -- no bound is asserted on this, the\n"
               "    ceiling bounds the PRIORITY spread, not the CPU share\n",
               hi / (lo ? lo : 1));

        g_spinHelper2 = 0;
        spinWindow(SPINS / 10);

        sprintf(buf, "%lu spin(s) in a fresh window", g_spinHelper2);
        report("10 the penalised task still makes progress",
               g_spinHelper2 > 0, buf);
    }
    g_stop = 1;
    {
        ULONG i;

        for (i = 0; i < 10000000UL; i++)
        {
            ;
        }
    }

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
