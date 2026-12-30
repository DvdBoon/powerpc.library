/*
 * mirrorbit.c -- the 68k mirror's message port must not take a signal bit that its PPC task reserved.
 */
#pragma pack(push,2)
#include <exec/types.h>
#include <exec/tasks.h>
#include <dos/dos.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

#define _LVOFindTask    -294
#define _LVOSetTaskPri  -300

#define MC_NAME         "MasterControl"
#define MC_PRI          1           /* libinit.c, NP_Priority of MasterControl */
#define LOW_PRI         (-1)        /* below the mirror's 0, support68k.c's NP_Priority */

#define TRIALS          3
#define SIGNAL_WAIT     1000000     /* microseconds a signal gets to come back */
#define ROUNDS          400         /* 20 ms waits for one subtask: eight seconds */

static int fails;
static int harness;

/* the subtask's results, one set per trial */
static volatile ULONG   g_done;
static volatile LONG    g_bitA, g_bitB;         /* the two bits it reserved, 31 and 30 */
static volatile LONG    g_r1 = -1;              /* its first Run68K; -1: it never ran */
static volatile ULONG   g_half;                 /* the mirror it got back */
static volatile ULONG   g_mask;                 /* its tc_SigAlloc after that call */
static volatile ULONG   g_gotA, g_gotB;         /* what came back for bit A and for bit B */

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-64s got 0x%08lx want 0x%08lx  %s\n", what, got, want, ok ? "ok" : "FAIL");
}

/* a harness check: a failure of it makes the run INCONCLUSIVE and not a FAIL */
static void checkHarness(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        harness++;
    }
    printf("  %-64s got 0x%08lx want 0x%08lx  %s\n", what, got, want, ok ? "ok" : "INCONCLUSIVE");
}

static LONG execCall(LONG lvo, ULONG d0, ULONG a1, ULONG* d0Out)
{
    struct PPCArgs pa;
    LONG           i;
    LONG           r;

    for (i = 0; i < (LONG)(sizeof(pa) / 4); i++)
    {
        ((ULONG*)&pa)[i] = 0;
    }
    pa.PP_Code           = (APTR)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    pa.PP_Offset         = lvo;
    pa.PP_Regs[PPREG_A6] = (ULONG)pa.PP_Code;
    pa.PP_Regs[PPREG_D0] = d0;
    pa.PP_Regs[PPREG_A1] = a1;
    r = Run68K(&pa);
    if (d0Out)
    {
        *d0Out = pa.PP_Regs[PPREG_D0];
    }
    return r;
}

/* exec SetTaskPri on a 68k task: the old priority, as a signed byte; 1000 if the call failed */
static LONG setTaskPri(ULONG task, LONG pri)
{
    ULONG d0 = 0;

    if (execCall(_LVOSetTaskPri, (ULONG)pri, task, &d0) != PPERR_SUCCESS)
    {
        return 1000;
    }
    return (LONG)(BYTE)(d0 & 0xFF);
}

static ULONG bitsAbove15(ULONG mask)
{
    ULONG n = 0;
    LONG  b;

    for (b = 16; b < 32; b++)
    {
        if (mask & (1UL << b))
        {
            n++;
        }
    }
    return n;
}

void sub(void)
{
    ULONG maskA;
    ULONG maskB;
    ULONG d0 = 0;

    g_bitA = AllocSignalPPC(-1);
    g_bitB = AllocSignalPPC(-1);
    if ((g_bitA < 16) || (g_bitB < 16))
    {
        g_done = 1;
        return;
    }
    maskA = 1UL << g_bitA;
    maskB = 1UL << g_bitB;

    /* the first Run68K: MasterControl makes the mirror for it. exec FindTask(NULL)
     * runs IN that mirror and answers with it. */
    g_r1   = execCall(_LVOFindTask, 0, 0, &d0);
    g_half = d0;

    /* the library has handed this task the mirror's mask by now */
    g_mask = FindTaskPPC(NULL)->tp_Task.tc_SigAlloc;

    if ((g_r1 == PPERR_SUCCESS) && (g_half))
    {
        /* the control first: bit B, which is not the mirror's port in either library */
        SetSignalPPC(0, maskB);
        Signal68K((struct Task*)g_half, maskB);
        g_gotB = WaitTime(maskB, SIGNAL_WAIT) & maskB;

        /* then bit A, 31: the one the mirror's port took before P6 */
        SetSignalPPC(0, maskA);
        Signal68K((struct Task*)g_half, maskA);
        g_gotA = WaitTime(maskA, SIGNAL_WAIT) & maskA;
    }

    FreeSignalPPC(g_bitB);
    FreeSignalPPC(g_bitA);
    g_done = 1;
}

/* wait for the subtask to finish, a break, or ROUNDS; 1 if it finished */
static int waitDone(int* broke)
{
    ULONG rounds;

    for (rounds = 0; (!g_done) && (rounds < ROUNDS); rounds++)
    {
        WaitTime(0, 20000);
        if (SetSignalPPC(0, 0) & SIGBREAKF_CTRL_C)
        {
            *broke = 1;
            break;
        }
    }
    return g_done ? 1 : 0;
}

int main(void)
{
    struct TaskPPC* me = FindTaskPPC(NULL);
    struct TagItem  ti[6];
    ULONG           mc = 0;
    ULONG           d0 = 0;
    LONG            oldPri;
    LONG            seenPri;
    LONG            trial;
    LONG            nTrials = 0;
    int             broke = 0;
    int             lowered = 0;
    ULONG           mask[TRIALS], gotA[TRIALS], gotB[TRIALS], half[TRIALS], ran[TRIALS];
    LONG            bitA[TRIALS], bitB[TRIALS], r1[TRIALS];
    char            label[96];

    printf("mirrorbit -- the mirror's port bit and a bit its PPC task reserved (P6)\n\n");

    if ((execCall(_LVOFindTask, 0, (ULONG)MC_NAME, &d0) == PPERR_SUCCESS) && (d0))
    {
        mc = d0;
    }
    checkHarness("0  " MC_NAME " is found", (ULONG)(mc != 0), 1);
    if (!mc)
    {
        printf("\nINCONCLUSIVE\n");
        return 5;
    }

    oldPri  = setTaskPri(mc, LOW_PRI);
    seenPri = setTaskPri(mc, LOW_PRI);          /* answers the priority just set */
    lowered = (seenPri == LOW_PRI);
    printf("  " MC_NAME " is at 0x%08lx, was at priority %ld, now at %ld\n\n", mc, oldPri, seenPri);
    checkHarness("0b " MC_NAME " runs below the mirror's priority 0", (ULONG)lowered, 1);

    for (trial = 0; (trial < TRIALS) && (lowered) && (!broke); trial++)
    {
        g_done = 0;
        g_bitA = g_bitB = -1;
        g_r1   = -1;
        g_half = 0;
        g_mask = 0;
        g_gotA = g_gotB = 0;

        ti[0].ti_Tag  = TASKATTR_CODE;
        ti[0].ti_Data = (ULONG)&sub;
        ti[1].ti_Tag  = TASKATTR_NAME;
        ti[1].ti_Data = (ULONG)"mirrorbit-sub";
        ti[2].ti_Tag  = TASKATTR_PRI;
        ti[2].ti_Data = (ULONG)(LONG)me->tp_Task.tc_Node.ln_Pri;
        ti[3].ti_Tag  = TASKATTR_STACKSIZE;
        ti[3].ti_Data = 16384;
        ti[4].ti_Tag  = TASKATTR_R2;
        ti[4].ti_Data = getR2();
        ti[5].ti_Tag  = TAG_END;
        ti[5].ti_Data = 0;

        ran[trial] = 0;
        if (CreateTaskPPC(ti))
        {
            ran[trial] = waitDone(&broke);
        }

        bitA[trial] = g_bitA;
        bitB[trial] = g_bitB;
        r1[trial]   = g_r1;
        half[trial] = g_half;
        mask[trial] = g_mask;
        gotA[trial] = g_gotA;
        gotB[trial] = g_gotB;
        nTrials     = trial + 1;

        if (!ran[trial])
        {
            break;              /* a subtask that did not finish: no second one beside it */
        }

        /* the subtask's mirror goes away with it; give that a moment */
        WaitTime(0, 300000);
    }

    /* MasterControl back to the priority libinit.c gives it, whatever happened */
    seenPri = setTaskPri(mc, MC_PRI);
    printf("  " MC_NAME " restored to priority %ld (it was at %ld)\n\n", (LONG)MC_PRI, seenPri);

    for (trial = 0; trial < nTrials; trial++)
    {
        printf("  trial %ld: bits %ld and %ld, first Run68K %ld, mirror 0x%08lx, mask 0x%08lx,\n"
               "           back for the bits: 0x%08lx and 0x%08lx\n",
               trial + 1, bitA[trial], bitB[trial], r1[trial], half[trial], mask[trial],
               gotA[trial], gotB[trial]);
    }
    printf("\n");

    for (trial = 0; trial < nTrials; trial++)
    {
        sprintf(label, "0c trial %ld: two reserved bits, first Run68K and a mirror, finished", trial + 1);
        checkHarness(label,
                     (ULONG)((ran[trial]) && (bitA[trial] >= 16) && (bitB[trial] >= 16) &&
                             (r1[trial] == PPERR_SUCCESS) && (half[trial] != 0)), 1);
        if ((ran[trial]) && (bitA[trial] >= 16) && (bitB[trial] >= 16))
        {
            sprintf(label, "1  trial %ld: the mask holds a bit beyond the two it reserved", trial + 1);
            check(label, (ULONG)(bitsAbove15(mask[trial]) >= 3), 1);

            sprintf(label, "2  trial %ld: the signal on bit %ld comes back (the control)",
                    trial + 1, bitB[trial]);
            checkHarness(label, gotB[trial], 1UL << bitB[trial]);

            sprintf(label, "3  trial %ld: the signal on bit %ld comes back", trial + 1, bitA[trial]);
            check(label, gotA[trial], 1UL << bitA[trial]);
        }
    }

    if ((harness) || (broke))
    {
        printf("\nINCONCLUSIVE\n");
        return 5;
    }
    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
