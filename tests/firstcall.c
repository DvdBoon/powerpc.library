/*
 * firstcall.c -- a signal that reaches a PPC task during its FIRST Run68K, before the task has a 68k mirror.
 */
#pragma pack(push,2)
#include <exec/types.h>
#include <exec/tasks.h>
#include <dos/dos.h>
#include <devices/timer.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

#define _LVODelay       -198
#define CALL_TICKS      150         /* each Delay: three seconds */
#define SIGNAL_AFTER    300000      /* microseconds into each call */
#define TEST_BIT        24          /* see sub() */
#define ROUNDS          750         /* 20 ms waits: fifteen seconds */

static struct TaskPPC*  g_sub;
static volatile ULONG   g_inCall1, g_inCall2, g_done;
static volatile LONG    g_err;
static volatile LONG    g_r1 = -1, g_r2 = -1;     /* -1: the call never ran */
static volatile LONG    g_pend1, g_pend2;
static volatile ULONG   g_mask1, g_mask2;         /* all pending signals after each call */

/* Milliseconds since g_t0, from GetSysTimePPC; ~0 means "never". */
static struct timeval   g_t0;
static volatile ULONG   g_start1 = ~0UL, g_end1 = ~0UL, g_sig1 = ~0UL;
static volatile ULONG   g_start2 = ~0UL, g_end2 = ~0UL, g_sig2 = ~0UL;

static int fails;

static ULONG msNow(void)
{
    struct timeval t;

    GetSysTimePPC(&t);
    return (t.tv_secs - g_t0.tv_secs) * 1000UL + (t.tv_micro / 1000UL) -
           (g_t0.tv_micro / 1000UL);
}

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-62s got 0x%08lx = 0x%08lx  %s\n", what, got, want, ok ? "ok" : "FAIL");
}

static LONG call68kDelay(struct Library* dosBase, ULONG ticks)
{
    struct PPCArgs pa;
    LONG           i;

    for (i = 0; i < (LONG)(sizeof(pa) / 4); i++)
    {
        ((ULONG*)&pa)[i] = 0;
    }
    pa.PP_Code           = (APTR)dosBase;
    pa.PP_Offset         = _LVODelay;
    pa.PP_Regs[PPREG_A6] = (ULONG)dosBase;
    pa.PP_Regs[PPREG_D1] = ticks;
    return Run68K(&pa);
}

void sub(void)
{
    struct Library* dosBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_DosLib;
    ULONG           mask    = 1UL << TEST_BIT;

    if (AllocSignalPPC(TEST_BIT) != TEST_BIT)
    {
        g_err  = 1;
        g_done = 1;
        return;
    }
    SetSignalPPC(0, mask);

    /* 1-2. The first call: no mirror yet. */
    g_start1  = msNow();
    g_inCall1 = 1;
    g_r1      = call68kDelay(dosBase, CALL_TICKS);
    g_end1    = msNow();
    g_mask1   = SetSignalPPC(0, 0);
    g_pend1   = (g_mask1 & mask) ? 1 : 0;
    SetSignalPPC(0, mask);                  /* then clear it */

    /* 3-4. The second call: the mirror exists now. */
    g_start2  = msNow();
    g_inCall2 = 1;
    g_r2      = call68kDelay(dosBase, CALL_TICKS);
    g_end2    = msNow();
    g_mask2   = SetSignalPPC(0, 0);
    g_pend2   = (g_mask2 & mask) ? 1 : 0;
    SetSignalPPC(0, mask);

    FreeSignalPPC(TEST_BIT);
    g_done = 1;
}

/* Wait for a flag, giving up if the subtask has finished or after ROUNDS. */
static ULONG waitFlag(volatile ULONG* flag)
{
    ULONG rounds;

    for (rounds = 0; (!*flag) && (!g_done) && (rounds < ROUNDS); rounds++)
    {
        WaitTime(0, 20000);
    }
    return *flag;
}

int main(void)
{
    struct TaskPPC* me = FindTaskPPC(NULL);
    struct TagItem  ti[6];

    printf("firstcall -- a signal during a PPC task's first Run68K (Q2)\n\n");

    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)&sub;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)"firstcall-sub";
    ti[2].ti_Tag  = TASKATTR_PRI;
    ti[2].ti_Data = (ULONG)(LONG)me->tp_Task.tc_Node.ln_Pri;
    ti[3].ti_Tag  = TASKATTR_STACKSIZE;
    ti[3].ti_Data = 16384;
    ti[4].ti_Tag  = TASKATTR_R2;
    ti[4].ti_Data = getR2();
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;

    GetSysTimePPC(&g_t0);
    if (!(g_sub = CreateTaskPPC(ti)))
    {
        printf("  CreateTaskPPC failed\n\nFAIL\n");
        return 20;
    }

    /* 1-2. Signal it 300 ms into its first call. */
    if (waitFlag(&g_inCall1))
    {
        WaitTime(0, SIGNAL_AFTER);
        g_sig1 = msNow();
        SignalPPC(g_sub, 1UL << TEST_BIT);
    }

    /* 3-4. And 300 ms into its second. */
    if (waitFlag(&g_inCall2))
    {
        WaitTime(0, SIGNAL_AFTER);
        g_sig2 = msNow();
        SignalPPC(g_sub, 1UL << TEST_BIT);
    }
    waitFlag(&g_done);

    printf("  call 1: %lu..%lu ms, signal at %lu ms, signals after it 0x%08lx\n",
           g_start1, g_end1, g_sig1, g_mask1);
    printf("  call 2: %lu..%lu ms, signal at %lu ms, signals after it 0x%08lx\n\n",
           g_start2, g_end2, g_sig2, g_mask2);

    check("0  the subtask got signal bit 24", (ULONG)g_err, 0);
    check("1  its first Run68K returned PPERR_SUCCESS", (ULONG)g_r1, PPERR_SUCCESS);
    check("1b the signal was sent INSIDE that call",
          ((g_start1 <= g_sig1) && (g_sig1 < g_end1) && (g_end1 != ~0UL)), 1);
    check("2  the signal sent during it is pending after it", (ULONG)g_pend1, 1);
    check("3  its second Run68K (the mirror exists) returned PPERR_SUCCESS",
          (ULONG)g_r2, PPERR_SUCCESS);
    check("3b the signal was sent INSIDE that call",
          ((g_start2 <= g_sig2) && (g_sig2 < g_end2) && (g_end2 != ~0UL)), 1);
    check("4  the signal sent during that one is pending after it", (ULONG)g_pend2, 1);
    check("5  the subtask finished", g_done, 1);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
