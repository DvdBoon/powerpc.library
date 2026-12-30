/*
 * semshare.c -- ReleaseSemaphorePPC's hand-off to a shared waiter.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <exec/ports.h>
#include <exec/semaphores.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <powerpc/portsPPC.h>
#include <powerpc/semaphoresPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#ifndef SM_SHARED
#define SM_SHARED   1L
#endif

#define ROUNDS      250         /* 20 ms waits: about five seconds */

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

/* Shared with the helper task. */
static struct SignalSemaphorePPC* g_sem;
static volatile ULONG             g_holding;    /* the helper has it, shared */
static volatile ULONG             g_letGo;      /* the main task: release it */
static volatile ULONG             g_done;       /* the helper has released it */

void helper(void)
{
    ObtainSemaphoreSharedPPC(g_sem);
    g_holding = 1;

    /* no call until the main task says so: see the top of this file */
    while (!g_letGo)
    {
    }

    ReleaseSemaphorePPC(g_sem);
    g_done = 1;
}

static int fails;

static void check(const char* what, ULONG got, ULONG want, const char* rel)
{
    int ok;

    if (rel[0] == '=')
    {
        ok = (got == want);
    }
    else if (rel[0] == '>')
    {
        ok = (got >= want);
    }
    else
    {
        ok = (got < want);
    }

    if (!ok)
    {
        fails++;
    }
    printf("  %-52s got 0x%08lx %s 0x%08lx  %s\n",
           what, got, rel, want, ok ? "ok" : "FAIL");
}

/* Part 2, shared with its helper task. */
static struct SignalSemaphorePPC* g_sem2;
static volatile ULONG             g_holding2;
static volatile ULONG             g_letGo2;
static volatile ULONG             g_done2;

void helper2(void)
{
    ObtainSemaphoreSharedPPC(g_sem2);
    g_holding2 = 1;

    /* no call until the main task says so, as helper() */
    while (!g_letGo2)
    {
    }

    ReleaseSemaphorePPC(g_sem2);
    g_done2 = 1;
}

static void part2(struct TaskPPC* me)
{
    struct TagItem            ti[6];
    struct TaskPPC*           helperTask = NULL;
    struct MsgPortPPC*        port = NULL;
    struct SemaphoreMessage*  msg = NULL;
    struct Message*           got = NULL;
    struct MinList*           q = NULL;
    ULONG                     rounds, queued = 0, head, owner;
    LONG                      nest, count;
    int                       inited = 0, held = 0, procured = 0;

    printf("\n  part 2 -- a message waiter first, a task behind it (R5)\n\n");

    g_sem2 = (struct SignalSemaphorePPC*)AllocVecPPC(sizeof(struct SignalSemaphorePPC),
                                                     MEMF_PUBLIC | MEMF_CLEAR, 0);
    port   = CreateMsgPortPPC();
    msg    = (struct SemaphoreMessage*)AllocVecPPC(sizeof(struct SemaphoreMessage),
                                                   MEMF_PUBLIC | MEMF_CLEAR, 0);
    if ((g_sem2) && (InitSemaphorePPC(g_sem2)))
    {
        inited = 1;
    }
    if ((!inited) || (!port) || (!msg))
    {
        printf("  could not set up the semaphore, the port or the message\n");
        fails++;
        goto done;
    }
    q = &g_sem2->ssppc_SS.ss_WaitQueue;

    ObtainSemaphorePPC(g_sem2);
    held = 1;

    /* 11. A SHARED procure while this task holds it exclusively: queued. */
    msg->ssm_Message.mn_ReplyPort    = (struct MsgPort*)port;
    msg->ssm_Message.mn_Length       = sizeof(struct SemaphoreMessage);
    msg->ssm_Message.mn_Node.ln_Name = (char*)SM_SHARED;
    ProcurePPC(g_sem2, msg);
    procured = 1;
    check("11 the shared procure is queued, first",
          (ULONG)q->mlh_Head, (ULONG)msg, "=");
    check("11b its waiter word is SM_SHARED, no task",
          *((ULONG*)&msg->ssm_Message.mn_Node.ln_Type), SM_SHARED, "=");

    /* 12. The helper asks for it shared and queues behind the message. */
    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)&helper2;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)"semshare-helper2";
    ti[2].ti_Tag  = TASKATTR_PRI;
    ti[2].ti_Data = (ULONG)(LONG)me->tp_Task.tc_Node.ln_Pri;
    ti[3].ti_Tag  = TASKATTR_STACKSIZE;
    ti[3].ti_Data = 16384;
    ti[4].ti_Tag  = TASKATTR_R2;
    ti[4].ti_Data = getR2();
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;

    if (!(helperTask = CreateTaskPPC(ti)))
    {
        printf("  CreateTaskPPC failed -- part 2 needs a second task\n");
        fails++;
        goto done;
    }
    for (rounds = 0; rounds < ROUNDS; rounds++)
    {
        if ((g_sem2->ssppc_SS.ss_QueueCount == 2) &&
            (q->mlh_TailPred != (struct MinNode*)msg) &&
            (q->mlh_TailPred != (struct MinNode*)q))
        {
            queued = 1;
            break;
        }
        WaitTime(0, 20000);
    }
    check("12 the helper queued behind the message", queued, 1, "=");
    if (!queued)
    {
        goto done;
    }
    check("12b its node is the helper's, marked shared",
          (ULONG)((struct SemaphoreRequest*)q->mlh_TailPred)->sr_Waiter,
          (ULONG)helperTask | SM_SHARED, "=");

    /* 13-16. The release wakes BOTH shared waiters; read it all at once. */
    ReleaseSemaphorePPC(g_sem2);
    held = 0;

    head  = (ULONG)q->mlh_Head;
    nest  = (LONG)g_sem2->ssppc_SS.ss_NestCount;
    count = (LONG)g_sem2->ssppc_SS.ss_QueueCount;
    owner = (ULONG)g_sem2->ssppc_SS.ss_Owner;

    printf("  after the release: head 0x%08lx (tail marker 0x%08lx), nest %ld,"
           " queue %ld, owner 0x%08lx\n\n",
           head, (ULONG)&q->mlh_Tail, nest, count, owner);

    check("13 two nests: the message's and the helper's", (ULONG)nest, 2, "=");
    check("14 the queue is empty: its head is the tail marker",
          head, (ULONG)&q->mlh_Tail, "=");
    check("15 queue count 1: two holders", (ULONG)count, 1, "=");
    check("16 no owner: it is held shared", owner, 0, "=");

    /* 17. The message came back, granted. */
    for (rounds = 0; (!got) && (rounds < ROUNDS); rounds++)
    {
        if (!(got = GetMsgPPC(port)))
        {
            WaitTime(1UL << port->mp_Port.mp_SigBit, 20000);
        }
    }
    check("17 the message came back granted",
          ((got == (struct Message*)msg) &&
           (msg->ssm_Semaphore == (struct SignalSemaphore*)g_sem2)), 1, "=");

    /* 18. The helper woke holding it, alongside the message. */
    for (rounds = 0; (!g_holding2) && (rounds < ROUNDS); rounds++)
    {
        WaitTime(0, 20000);
    }
    check("18 the helper woke holding it too", g_holding2, 1, "=");

done:
    g_letGo2 = 1;
    if (held)
    {
        ReleaseSemaphorePPC(g_sem2);
        held = 0;
    }
    if (procured)
    {
        /* drops the message's hold, or takes it off the queue */
        VacatePPC(g_sem2, msg);
    }
    if (helperTask)
    {
        for (rounds = 0; (!g_done2) && (rounds < ROUNDS); rounds++)
        {
            WaitTime(0, 20000);
        }
        check("19 the helper let it go", g_done2, 1, "=");
    }
    if ((inited) && (g_done2 || !helperTask))
    {
        check("20 free again: no nest",
              (ULONG)(LONG)g_sem2->ssppc_SS.ss_NestCount, 0, "=");
        check("20b queue count -1",
              (ULONG)((LONG)g_sem2->ssppc_SS.ss_QueueCount + 1), 0, "=");
        check("20c no owner", (ULONG)g_sem2->ssppc_SS.ss_Owner, 0, "=");
    }

    if (port)
    {
        while (GetMsgPPC(port));
        DeleteMsgPortPPC(port);
    }
    if ((helperTask) && (!g_done2))
    {
        /* the helper may still use it: leave it allocated */
        printf("  the second helper never let go; its semaphore stays allocated\n");
        fails++;
        return;
    }
    if (g_sem2)
    {
        if (inited)
        {
            FreeSemaphorePPC(g_sem2);
        }
        FreeVecPPC(g_sem2);
    }
    if (msg)
    {
        FreeVecPPC(msg);
    }
}

/* Part 3, shared with its helper tasks. */
static struct SignalSemaphorePPC* g_sem3;
static volatile ULONG             g_xHolding, g_xLetGo, g_xDone;
static volatile ULONG             g_sHolding, g_sLetGo, g_sDone;
static volatile ULONG             g_tGot, g_tLetGo, g_tDone;
static volatile LONG              g_tResult;

/* exclusive, by ObtainSemaphorePPC; no call while holding, as helper() */
void helperX(void)
{
    ObtainSemaphorePPC(g_sem3);
    g_xHolding = 1;
    while (!g_xLetGo)
    {
    }
    ReleaseSemaphorePPC(g_sem3);
    g_xDone = 1;
}

/* shared, by ObtainSemaphoreSharedPPC */
void helperS(void)
{
    ObtainSemaphoreSharedPPC(g_sem3);
    g_sHolding = 1;
    while (!g_sLetGo)
    {
    }
    ReleaseSemaphorePPC(g_sem3);
    g_sDone = 1;
}

/* exclusive, by TrySemaphorePPC with five seconds */
void helperT(void)
{
    LONG r = TrySemaphorePPC(g_sem3, 5000000);

    g_tResult = r;
    g_tGot    = 1;
    if (r == ATTEMPT_SUCCESS)
    {
        while (!g_tLetGo)
        {
        }
        ReleaseSemaphorePPC(g_sem3);
    }
    g_tDone = 1;
}

static struct TaskPPC* spawn(struct TaskPPC* me, void (*code)(void), char* name)
{
    struct TagItem ti[6];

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

static ULONG sem3Free(void)
{
    return ((g_sem3->ssppc_SS.ss_NestCount == 0) &&
            (g_sem3->ssppc_SS.ss_QueueCount == -1) &&
            (g_sem3->ssppc_SS.ss_Owner == NULL));
}

static void part3(struct TaskPPC* me)
{
    struct TaskPPC* x = NULL;
    struct TaskPPC* sh = NULL;
    struct TaskPPC* t = NULL;
    struct MinList* q;
    ULONG           ok;
    int             held = 0;

    printf("\n  part 3 -- hand-offs to exclusive waiters and TrySemaphorePPC"
           " (R1 regression)\n\n");

    g_sem3 = (struct SignalSemaphorePPC*)AllocVecPPC(sizeof(struct SignalSemaphorePPC),
                                                     MEMF_PUBLIC | MEMF_CLEAR, 0);
    if ((!g_sem3) || (!InitSemaphorePPC(g_sem3)))
    {
        printf("  could not set up the semaphore\n");
        fails++;
        return;
    }
    q = &g_sem3->ssppc_SS.ss_WaitQueue;

    /* 21-28. An exclusive task first, a shared one behind it. */
    ObtainSemaphorePPC(g_sem3);
    held = 1;
    if (!(x = spawn(me, &helperX, "semshare-x")))
    {
        printf("  CreateTaskPPC failed\n");
        fails++;
        goto done;
    }
    ok = waitQueued(g_sem3, 1);
    if (!(sh = spawn(me, &helperS, "semshare-s")))
    {
        printf("  CreateTaskPPC failed\n");
        fails++;
        goto done;
    }
    ok = ok && waitQueued(g_sem3, 2);
    check("21 an exclusive task, then a shared one, queued behind us",
          (ok &&
           (((struct SemaphoreRequest*)q->mlh_Head)->sr_Waiter == (struct Task*)x) &&
           ((ULONG)((struct SemaphoreRequest*)q->mlh_TailPred)->sr_Waiter ==
            ((ULONG)sh | SM_SHARED))), 1, "=");
    if (!ok)
    {
        goto done;
    }

    ReleaseSemaphorePPC(g_sem3);
    held = 0;
    check("22 the release makes the exclusive task the owner",
          (ULONG)g_sem3->ssppc_SS.ss_Owner, (ULONG)x, "=");
    check("23 one nest", (ULONG)(LONG)g_sem3->ssppc_SS.ss_NestCount, 1, "=");
    check("24 queue count 1: the owner and the shared waiter",
          (ULONG)(LONG)g_sem3->ssppc_SS.ss_QueueCount, 1, "=");
    check("25 the shared task is still queued",
          (ULONG)((struct SemaphoreRequest*)q->mlh_Head)->sr_Waiter,
          (ULONG)sh | SM_SHARED, "=");
    check("26 the exclusive task woke holding it", waitFlag(&g_xHolding), 1, "=");

    g_xLetGo = 1;
    ok = waitFlag(&g_sHolding);
    check("27 its release hands it to the shared task",
          (ok && (g_sem3->ssppc_SS.ss_Owner == NULL) &&
           (g_sem3->ssppc_SS.ss_NestCount == 1) &&
           (g_sem3->ssppc_SS.ss_QueueCount == 0)), 1, "=");
    g_sLetGo = 1;
    waitFlag(&g_xDone);
    waitFlag(&g_sDone);
    check("28 both let go: free again", sem3Free(), 1, "=");

    /* 29-32. A TrySemaphorePPC waiter. */
    ObtainSemaphorePPC(g_sem3);
    held = 1;
    if (!(t = spawn(me, &helperT, "semshare-t")))
    {
        printf("  CreateTaskPPC failed\n");
        fails++;
        goto done;
    }
    ok = waitQueued(g_sem3, 1);
    check("29 a TrySemaphorePPC waiter queued behind us", ok, 1, "=");
    if (!ok)
    {
        goto done;
    }
    ReleaseSemaphorePPC(g_sem3);
    held = 0;
    check("30 the release makes it the owner",
          (ULONG)g_sem3->ssppc_SS.ss_Owner, (ULONG)t, "=");
    ok = waitFlag(&g_tGot);
    check("31 its TrySemaphorePPC returned ATTEMPT_SUCCESS",
          ok ? (ULONG)g_tResult : 0, (ULONG)ATTEMPT_SUCCESS, "=");
    g_tLetGo = 1;
    waitFlag(&g_tDone);
    check("32 it let go: free again", sem3Free(), 1, "=");

done:
    g_xLetGo = 1;
    g_sLetGo = 1;
    g_tLetGo = 1;
    if (held)
    {
        ReleaseSemaphorePPC(g_sem3);
    }
    if (((x) && (!waitFlag(&g_xDone))) || ((sh) && (!waitFlag(&g_sDone))) ||
        ((t) && (!waitFlag(&g_tDone))))
    {
        /* a helper may still use it: leave it allocated */
        printf("  a part 3 helper never finished; its semaphore stays allocated\n");
        fails++;
        return;
    }
    FreeSemaphorePPC(g_sem3);
    FreeVecPPC(g_sem3);
}

/* Part 4, shared with its helper task. */
static struct SignalSemaphorePPC* g_sem4;
static volatile ULONG             g_4Done;
static volatile LONG              g_4Result, g_4Nest;

void helper4(void)
{
    LONG r = TrySemaphorePPC(g_sem4, 100000);

    g_4Result = r;
    if (r == ATTEMPT_SUCCESS)
    {
        g_4Nest = (LONG)g_sem4->ssppc_SS.ss_NestCount;
        if (g_4Nest > 0)
        {
            ReleaseSemaphorePPC(g_sem4);    /* below a nest of 0 it would halt */
        }
    }
    g_4Done = 1;
}

static ULONG sem4Free(void)
{
    return ((g_sem4->ssppc_SS.ss_NestCount == 0) &&
            (g_sem4->ssppc_SS.ss_QueueCount == -1) &&
            (g_sem4->ssppc_SS.ss_Owner == NULL));
}

static void part4(struct TaskPPC* me)
{
    struct TaskPPC* t = NULL;
    LONG            r, nest, count;
    ULONG           owner;

    printf("\n  part 4 -- TrySemaphorePPC's immediate grants (W2)\n\n");

    g_sem4 = (struct SignalSemaphorePPC*)AllocVecPPC(sizeof(struct SignalSemaphorePPC),
                                                     MEMF_PUBLIC | MEMF_CLEAR, 0);
    if ((!g_sem4) || (!InitSemaphorePPC(g_sem4)))
    {
        printf("  could not set up the semaphore\n");
        fails++;
        return;
    }

    /* 33. A free semaphore: granted at once, one nest. */
    r     = TrySemaphorePPC(g_sem4, 100000);
    nest  = (LONG)g_sem4->ssppc_SS.ss_NestCount;
    count = (LONG)g_sem4->ssppc_SS.ss_QueueCount;
    owner = (ULONG)g_sem4->ssppc_SS.ss_Owner;
    check("33 TrySemaphorePPC on a free one: ATTEMPT_SUCCESS",
          (ULONG)r, (ULONG)ATTEMPT_SUCCESS, "=");
    check("33b this task owns it", owner, (ULONG)me, "=");
    check("33c one nest", (ULONG)nest, 1, "=");
    check("33d queue count 0", (ULONG)count, 0, "=");

    /* 34. Again, as its owner: a second nest. */
    r     = TrySemaphorePPC(g_sem4, 100000);
    nest  = (LONG)g_sem4->ssppc_SS.ss_NestCount;
    count = (LONG)g_sem4->ssppc_SS.ss_QueueCount;
    check("34 again, as the owner: ATTEMPT_SUCCESS",
          (ULONG)r, (ULONG)ATTEMPT_SUCCESS, "=");
    check("34b two nests", (ULONG)nest, 2, "=");
    check("34c queue count 1", (ULONG)count, 1, "=");

    /*
     * A release below a nest of 0 halts the task (ReleaseSemaphorePPC's
     * ERR_ESEM): that is what W2 did to every caller. Release only what the
     * library counted -- on a library without W2 it counted none.
     */
    if ((nest != 2) || (count != 1))
    {
        printf("  the library counted %ld nest(s) for two grants: a release would\n"
               "  halt this task, so 35-38 are not run and the semaphore stays held\n",
               nest);
        fails++;
        return;
    }

    /* 35-36. Two releases: the first keeps it, the second frees it. */
    ReleaseSemaphorePPC(g_sem4);
    check("35 one release: still ours, one nest",
          ((g_sem4->ssppc_SS.ss_Owner == (struct Task*)me) &&
           (g_sem4->ssppc_SS.ss_NestCount == 1) &&
           (g_sem4->ssppc_SS.ss_QueueCount == 0)), 1, "=");
    ReleaseSemaphorePPC(g_sem4);
    check("36 the second release frees it", sem4Free(), 1, "=");

    /* 37-38. Another task takes it the same way and lets it go. */
    if (!(t = spawn(me, &helper4, "semshare-4")))
    {
        printf("  CreateTaskPPC failed\n");
        fails++;
        goto done;
    }
    check("37 the helper's TrySemaphorePPC: granted at once, one nest",
          (waitFlag(&g_4Done) && (g_4Result == ATTEMPT_SUCCESS) && (g_4Nest == 1)),
          1, "=");
    check("38 its release frees it", sem4Free(), 1, "=");

done:
    if ((t) && (!waitFlag(&g_4Done)))
    {
        /* the helper may still use it: leave it allocated */
        printf("  the part 4 helper never finished; its semaphore stays allocated\n");
        fails++;
        return;
    }
    FreeSemaphorePPC(g_sem4);
    FreeVecPPC(g_sem4);
}

int main(void)
{
    struct TagItem   ti[6];
    struct TaskPPC*  me;
    struct TaskPPC*  helperTask = NULL;
    struct MinList*  q = NULL;
    ULONG            plant = 0, rounds, queued = 0, stray;
    ULONG            head, tail, tailPred, owner, word;
    LONG             pri, nest, count;
    int              inited = 0, held = 0;

    printf("semshare -- ReleaseSemaphorePPC's hand-off to a shared waiter\n\n");
    printf("  part 1 -- the end of the queue (R2)\n\n");

    me    = FindTaskPPC(NULL);
    g_sem = (struct SignalSemaphorePPC*)AllocVecPPC(sizeof(struct SignalSemaphorePPC),
                                                    MEMF_PUBLIC | MEMF_CLEAR, 0);
    if ((g_sem) && (InitSemaphorePPC(g_sem)))
    {
        inited = 1;
    }
    if (!inited)
    {
        printf("  could not set up the semaphore\n");
        fails++;
        goto cleanup;
    }

    /*
     * The word the tail marker's "sw_Task" reads: odd, so the shared bit is
     * set, and pointing at this task, so a walk that takes it for a waiter
     * signals this task rather than something unknown.
     */
    q     = &g_sem->ssppc_SS.ss_WaitQueue;
    plant = (ULONG)me | SM_SHARED;
    g_sem->ssppc_SS.ss_MultipleLink.sr_Link.mln_Succ = (struct MinNode*)plant;

    ObtainSemaphorePPC(g_sem);
    held = 1;

    pri = (LONG)me->tp_Task.tc_Node.ln_Pri;

    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)&helper;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)"semshare-helper";
    ti[2].ti_Tag  = TASKATTR_PRI;
    ti[2].ti_Data = (ULONG)pri;
    ti[3].ti_Tag  = TASKATTR_STACKSIZE;
    ti[3].ti_Data = 16384;
    ti[4].ti_Tag  = TASKATTR_R2;
    ti[4].ti_Data = getR2();
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;

    if (!(helperTask = CreateTaskPPC(ti)))
    {
        printf("  CreateTaskPPC failed -- this test needs a second task\n");
        fails++;
        goto cleanup;
    }
    printf("  this task 0x%08lx pri %ld, helper 0x%08lx pri %ld, semaphore 0x%08lx\n\n",
           (ULONG)me, (LONG)me->tp_Task.tc_Node.ln_Pri, (ULONG)helperTask, pri,
           (ULONG)g_sem);

    /* 1. The helper asks for it shared and queues behind this task. */
    for (rounds = 0; rounds < ROUNDS; rounds++)
    {
        if ((g_sem->ssppc_SS.ss_QueueCount == 1) &&
            (q->mlh_TailPred != (struct MinNode*)q))
        {
            queued = 1;
            break;
        }
        WaitTime(0, 20000);
    }
    check("1 the helper queued for it", queued, 1, "=");
    if (!queued)
    {
        goto cleanup;
    }
    check("1b the queued node is the helper's, marked shared",
          (ULONG)((struct SemaphoreRequest*)q->mlh_Head)->sr_Waiter,
          (ULONG)helperTask | SM_SHARED, "=");

    /* 2-7. The release hands it to the helper; read everything at once. */
    SetSignalPPC(0, SIGF_SINGLE);
    ReleaseSemaphorePPC(g_sem);
    held = 0;

    stray    = SetSignalPPC(0, SIGF_SINGLE) & SIGF_SINGLE;
    head     = (ULONG)q->mlh_Head;
    tail     = (ULONG)q->mlh_Tail;
    tailPred = (ULONG)q->mlh_TailPred;
    nest     = (LONG)g_sem->ssppc_SS.ss_NestCount;
    count    = (LONG)g_sem->ssppc_SS.ss_QueueCount;
    owner    = (ULONG)g_sem->ssppc_SS.ss_Owner;
    word     = (ULONG)g_sem->ssppc_SS.ss_MultipleLink.sr_Link.mln_Succ;

    printf("  after the release: head 0x%08lx (tail marker 0x%08lx), tail 0x%08lx,\n"
           "  tailpred 0x%08lx, nest %ld, queue %ld, owner 0x%08lx\n\n",
           head, (ULONG)&q->mlh_Tail, tail, tailPred, nest, count, owner);

    check("2 no stray SIGF_SINGLE on this task", stray, 0, "=");
    check("3 the queue is empty: its head is the tail marker",
          head, (ULONG)&q->mlh_Tail, "=");
    check("3b the marker's own fields are intact",
          ((tail == 0) && (tailPred == (ULONG)q)), 1, "=");
    check("4 one nest: the helper's shared hold", (ULONG)nest, 1, "=");
    check("5 no owner: it is held shared", owner, 0, "=");
    check("6 queue count 0: one holder", (ULONG)count, 0, "=");
    check("7 the planted word is untouched", word, plant, "=");

    /* 8-9. The helper woke holding it, and lets it go when told. */
    for (rounds = 0; (!g_holding) && (rounds < ROUNDS); rounds++)
    {
        WaitTime(0, 20000);
    }
    check("8 the helper woke holding it", g_holding, 1, "=");

    g_letGo = 1;
    for (rounds = 0; (!g_done) && (rounds < ROUNDS); rounds++)
    {
        WaitTime(0, 20000);
    }
    check("9 the helper let it go", g_done, 1, "=");

    /* 10. Free again. */
    check("10 free again: no nest",
          (ULONG)(LONG)g_sem->ssppc_SS.ss_NestCount, 0, "=");
    check("10b queue count -1",
          (ULONG)((LONG)g_sem->ssppc_SS.ss_QueueCount + 1), 0, "=");
    check("10c no owner", (ULONG)g_sem->ssppc_SS.ss_Owner, 0, "=");

cleanup:
    g_letGo = 1;
    if (held)
    {
        ReleaseSemaphorePPC(g_sem);
        held = 0;
    }
    if ((helperTask) && (!g_done))
    {
        for (rounds = 0; (!g_done) && (rounds < ROUNDS); rounds++)
        {
            WaitTime(0, 20000);
        }
        if (!g_done)
        {
            /* the helper may still use it: leave it allocated */
            printf("  the helper never let go; the semaphore stays allocated\n");
            fails++;
            g_sem = NULL;
        }
    }
    if (g_sem)
    {
        if (inited)
        {
            FreeSemaphorePPC(g_sem);
        }
        FreeVecPPC(g_sem);
    }

    part2(me);
    part3(me);
    part4(me);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
