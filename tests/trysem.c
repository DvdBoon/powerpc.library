/*
 * trysem.c -- TrySemaphorePPC: an atomic waiter is granted, and a timeout leaves the semaphore as it found it.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <exec/semaphores.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <powerpc/semaphoresPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define HELPER1         "trysem timeout"
#define HELPER2         "trysem atomic"

#define TIMEOUT_US      100000      /* part 1: runs out while we hold it */
#define LONGWAIT_US     5000000     /* part 2: long enough never to run out */
#define ROUNDS          250         /* 20 ms polls: about five seconds */

#define FREE_COUNTS     0x0000ffff  /* nest 0, queue -1 */

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static struct SignalSemaphorePPC* g_sem1;
static struct SignalSemaphorePPC* g_sem2;
static volatile LONG              g_result1;
static volatile ULONG             g_done1;
static volatile LONG              g_result2;
static volatile ULONG             g_done2;

static int fails;

void helper1(void)
{
    LONG r = TrySemaphorePPC(g_sem1, TIMEOUT_US);

    if (r == ATTEMPT_SUCCESS)       /* not expected: the main task holds it */
    {
        ReleaseSemaphorePPC(g_sem1);
    }
    g_result1 = r;
    g_done1 = 1;
}

/* atomic: no call and no spin on the main task -- it cannot run meanwhile */
void helper2(void)
{
    LONG r = TrySemaphorePPC(g_sem2, LONGWAIT_US);

    if (r == ATTEMPT_SUCCESS)
    {
        ReleaseSemaphorePPC(g_sem2);
    }
    g_result2 = r;
    g_done2 = 1;
}

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-56s got 0x%08lx want 0x%08lx  %s\n",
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

static struct SignalSemaphorePPC* newSem(void)
{
    struct SignalSemaphorePPC* s;

    s = (struct SignalSemaphorePPC*)AllocVecPPC(sizeof(struct SignalSemaphorePPC),
                                                MEMF_PUBLIC | MEMF_CLEAR, 0);
    if ((s) && (!InitSemaphorePPC(s)))
    {
        FreeVecPPC(s);
        s = NULL;
    }
    return s;
}

static ULONG counts(struct SignalSemaphorePPC* s)
{
    return ((ULONG)(UWORD)s->ssppc_SS.ss_NestCount << 16) |
           (ULONG)(UWORD)s->ssppc_SS.ss_QueueCount;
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

static ULONG waitQueued(struct SignalSemaphorePPC* s, LONG count)
{
    ULONG rounds;

    for (rounds = 0; rounds < ROUNDS; rounds++)
    {
        if (s->ssppc_SS.ss_QueueCount == count)
        {
            return 1;
        }
        WaitTime(0, 20000);
    }
    return 0;
}

int main(void)
{
    struct TaskPPC* me = FindTaskPPC(NULL);
    ULONG           ok;

    printf("trysem -- TrySemaphorePPC: a timeout, and an atomic waiter (T4)\n");
    printf("  (counts: ss_NestCount << 16 | ss_QueueCount & 0xffff)\n");

    /* PART 1: a TrySemaphorePPC that times out */
    printf("\n  part 1 -- a timeout leaves the semaphore as it found it\n\n");

    if (!(g_sem1 = newSem()))
    {
        printf("  could not set up semaphore 1\n\nFAIL\n");
        return 20;
    }
    ObtainSemaphorePPC(g_sem1);

    if (!(makeTask((APTR)helper1, HELPER1, 0)))
    {
        printf("  CreateTaskPPC failed\n\nFAIL\n");
        ReleaseSemaphorePPC(g_sem1);
        FreeSemaphorePPC(g_sem1);
        FreeVecPPC(g_sem1);
        return 20;
    }
    if (!(waitFlag(&g_done1)))
    {
        /* the helper may still use it: leave it allocated */
        printf("  the helper's TrySemaphorePPC did not return within 5 s\n\nFAIL\n");
        return 20;
    }

    check("1 a TrySemaphorePPC that timed out: ATTEMPT_FAILURE",
          (ULONG)g_result1, (ULONG)ATTEMPT_FAILURE);
    check("2 after it: nest 1, queue 0, as before the call",
          counts(g_sem1), 0x00010000);

    ReleaseSemaphorePPC(g_sem1);

    check("3 our release frees it: nest 0, queue -1",
          counts(g_sem1), FREE_COUNTS);
    check("4 and it has no owner",
          (ULONG)g_sem1->ssppc_SS.ss_Owner, 0);

    /* with the timeout fault it is still ours, one nest: let go of that too */
    if ((g_sem1->ssppc_SS.ss_Owner == (struct Task*)me) &&
        (g_sem1->ssppc_SS.ss_NestCount == 1))
    {
        ReleaseSemaphorePPC(g_sem1);
    }
    FreeSemaphorePPC(g_sem1);
    FreeVecPPC(g_sem1);

    /* PART 2: an atomic waiter, woken by our release */
    printf("\n  part 2 -- an atomic TrySemaphorePPC waiter is granted\n\n");

    if (!(g_sem2 = newSem()))
    {
        printf("  could not set up semaphore 2\n\nFAIL\n");
        return 20;
    }
    ObtainSemaphorePPC(g_sem2);

    if (!(makeTask((APTR)helper2, HELPER2, 1)))
    {
        printf("  CreateTaskPPC failed\n\nFAIL\n");
        ReleaseSemaphorePPC(g_sem2);
        FreeSemaphorePPC(g_sem2);
        FreeVecPPC(g_sem2);
        return 20;
    }

    ok = waitQueued(g_sem2, 1);
    check("5 an atomic TrySemaphorePPC waiter queued behind us", ok, 1);
    if (!ok)
    {
        /* it may still queue: leave the semaphore allocated */
        ReleaseSemaphorePPC(g_sem2);
        printf("\nFAIL\n");
        return 20;
    }

    printf("  (releasing it: a library with T4 freezes the PPC here -- then reset)\n");
    fflush(stdout);

    ReleaseSemaphorePPC(g_sem2);

    ok = waitFlag(&g_done2);
    check("6 the release hands it over: ATTEMPT_SUCCESS",
          ok ? (ULONG)g_result2 : 0, (ULONG)ATTEMPT_SUCCESS);
    check("7 it let go: nest 0, queue -1, no owner",
          ((counts(g_sem2) == FREE_COUNTS) && (!(g_sem2->ssppc_SS.ss_Owner))), 1);

    if (ok)
    {
        FreeSemaphorePPC(g_sem2);
        FreeVecPPC(g_sem2);
    }

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
