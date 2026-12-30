/*
 * procure.c -- ProcurePPC and the semaphore it asks for.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/ports.h>
#include <exec/tasks.h>
#include <exec/semaphores.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <powerpc/portsPPC.h>
#include <powerpc/semaphoresPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#ifndef SM_SHARED
#define SM_SHARED   1L
#endif

/* a cleared waiter word once ReplyMsgPPC has set ln_Type: see the top */
#define REPLIED_WORD    ((ULONG)NT_REPLYMSG << 24)

static int                fails;
static struct TaskPPC*    me;
static struct MsgPortPPC* port;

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

static struct SignalSemaphorePPC* newSem(void)
{
    struct SignalSemaphorePPC* s;

    s = (struct SignalSemaphorePPC*)AllocVecPPC(sizeof(struct SignalSemaphorePPC),
                                                MEMF_PUBLIC | MEMF_CLEAR, 0);
    if ((s) && (!(InitSemaphorePPC(s))))
    {
        FreeVecPPC(s);
        s = NULL;
    }
    return s;
}

static void freeSem(struct SignalSemaphorePPC* s)
{
    FreeSemaphorePPC(s);
    FreeVecPPC(s);
}

static struct SemaphoreMessage* newMsg(ULONG shared)
{
    struct SemaphoreMessage* m;

    m = (struct SemaphoreMessage*)AllocVecPPC(sizeof(struct SemaphoreMessage),
                                              MEMF_PUBLIC | MEMF_CLEAR, 0);
    if (m)
    {
        m->ssm_Message.mn_ReplyPort    = (struct MsgPort*)port;
        m->ssm_Message.mn_Length       = sizeof(struct SemaphoreMessage);
        m->ssm_Message.mn_Node.ln_Name = shared ? (char*)SM_SHARED : NULL;
    }
    return m;
}

/* the waiter word: the four bytes at +8, ln_Type, ln_Pri and ln_Name's top half */
static ULONG waiterWord(struct SemaphoreMessage* m)
{
    return *((ULONG*)&m->ssm_Message.mn_Node.ln_Type);
}

static ULONG isFree(struct SignalSemaphorePPC* s)
{
    return ((s->ssppc_SS.ss_NestCount == 0) &&
            (s->ssppc_SS.ss_QueueCount == -1) &&
            (s->ssppc_SS.ss_Owner == NULL));
}

static void state(const char* when, struct SignalSemaphorePPC* s)
{
    printf("  (%s: nest %ld, queue %ld, owner 0x%08lx)\n", when,
           (LONG)s->ssppc_SS.ss_NestCount, (LONG)s->ssppc_SS.ss_QueueCount,
           (ULONG)s->ssppc_SS.ss_Owner);
}

static ULONG grantedNow(struct Message* got, struct SemaphoreMessage* m,
                        struct SignalSemaphorePPC* s)
{
    return ((got == (struct Message*)m) &&
            (m->ssm_Semaphore == (struct SignalSemaphore*)s));
}

static void drain(void)
{
    while (GetMsgPPC(port));
}

/* A: exclusive procure on a free semaphore */
static void caseA(void)
{
    struct SignalSemaphorePPC* s = newSem();
    struct SemaphoreMessage*   m = newMsg(0);
    struct Message*            got;

    printf("\n  A -- exclusive procure, semaphore free\n");
    if ((!s) || (!m))
    {
        printf("  no memory\n");
        fails++;
        return;
    }
    ProcurePPC(s, m);
    got = GetMsgPPC(port);
    state("after the procure", s);
    check("A1 granted at once: the message is back", grantedNow(got, m, s), 1);
    check("A2 the owner is this task", (ULONG)s->ssppc_SS.ss_Owner, (ULONG)me);
    check("A3 one nest", (ULONG)(LONG)s->ssppc_SS.ss_NestCount, 1);
    check("A4 queue count 0: one holder",
          (ULONG)(LONG)s->ssppc_SS.ss_QueueCount, 0);
    check("A5 the waiter word is cleared (NT_REPLYMSG on top)",
          waiterWord(m), REPLIED_WORD);

    VacatePPC(s, m);
    drain();
    state("after VacatePPC", s);
    check("A6 free again", isFree(s), 1);
    freeSem(s);
    FreeVecPPC(m);
}

/* B: shared procure on a free semaphore */
static void caseB(void)
{
    struct SignalSemaphorePPC* s = newSem();
    struct SemaphoreMessage*   m = newMsg(1);
    struct Message*            got;

    printf("\n  B -- shared procure, semaphore free\n");
    if ((!s) || (!m))
    {
        printf("  no memory\n");
        fails++;
        return;
    }
    ProcurePPC(s, m);
    got = GetMsgPPC(port);
    state("after the procure", s);
    check("B1 granted at once: the message is back", grantedNow(got, m, s), 1);
    check("B2 no owner: held shared", (ULONG)s->ssppc_SS.ss_Owner, 0);
    check("B3 one nest", (ULONG)(LONG)s->ssppc_SS.ss_NestCount, 1);
    check("B4 queue count 0: one holder",
          (ULONG)(LONG)s->ssppc_SS.ss_QueueCount, 0);
    check("B5 the waiter word is cleared (NT_REPLYMSG on top)",
          waiterWord(m), REPLIED_WORD);
    check("B6 ln_Name reads SM_SHARED again",
          (ULONG)m->ssm_Message.mn_Node.ln_Name, SM_SHARED);

    VacatePPC(s, m);
    drain();
    state("after VacatePPC", s);
    check("B7 free again", isFree(s), 1);
    freeSem(s);
    FreeVecPPC(m);
}

/* C: exclusive procure by the task that already holds it exclusively */
static void caseC(void)
{
    struct SignalSemaphorePPC* s = newSem();
    struct SemaphoreMessage*   m = newMsg(0);
    struct Message*            got;

    printf("\n  C -- exclusive procure by the exclusive owner (nested)\n");
    if ((!s) || (!m))
    {
        printf("  no memory\n");
        fails++;
        return;
    }
    ObtainSemaphorePPC(s);
    ProcurePPC(s, m);
    got = GetMsgPPC(port);
    state("after the procure", s);
    check("C1 granted at once: the message is back", grantedNow(got, m, s), 1);
    check("C2 the owner is still this task",
          (ULONG)s->ssppc_SS.ss_Owner, (ULONG)me);
    check("C3 two nests", (ULONG)(LONG)s->ssppc_SS.ss_NestCount, 2);
    check("C4 queue count 1", (ULONG)(LONG)s->ssppc_SS.ss_QueueCount, 1);

    VacatePPC(s, m);
    ReleaseSemaphorePPC(s);
    drain();
    state("after VacatePPC and our release", s);
    check("C5 free again", isFree(s), 1);
    freeSem(s);
    FreeVecPPC(m);
}

/* D: exclusive procure against this task's SHARED hold */
static void caseD(void)
{
    struct SignalSemaphorePPC* s = newSem();
    struct SemaphoreMessage*   m = newMsg(0);
    struct Message*            got;

    printf("\n  D -- exclusive procure against our shared hold\n");
    if ((!s) || (!m))
    {
        printf("  no memory\n");
        fails++;
        return;
    }
    ObtainSemaphoreSharedPPC(s);
    ProcurePPC(s, m);
    got = GetMsgPPC(port);
    state("after the procure", s);
    check("D1 not granted at once: no reply", (ULONG)got, 0);
    check("D2 queued: the message heads the wait queue",
          (ULONG)s->ssppc_SS.ss_WaitQueue.mlh_Head, (ULONG)m);
    check("D3 no owner: still held shared", (ULONG)s->ssppc_SS.ss_Owner, 0);
    check("D4 one nest: our shared hold",
          (ULONG)(LONG)s->ssppc_SS.ss_NestCount, 1);

    ReleaseSemaphorePPC(s);
    if (!got)
    {
        got = GetMsgPPC(port);
    }
    state("after our release", s);
    check("D5 our release grants it: the message is back",
          grantedNow(got, m, s), 1);
    check("D6 the owner is this task, the procurer",
          (ULONG)s->ssppc_SS.ss_Owner, (ULONG)me);
    check("D7 one nest: the message's",
          (ULONG)(LONG)s->ssppc_SS.ss_NestCount, 1);
    check("D8 queue count 0", (ULONG)(LONG)s->ssppc_SS.ss_QueueCount, 0);
    check("D9 the wait queue is empty",
          (ULONG)s->ssppc_SS.ss_WaitQueue.mlh_Head,
          (ULONG)&s->ssppc_SS.ss_WaitQueue.mlh_Tail);

    VacatePPC(s, m);
    drain();
    state("after VacatePPC", s);
    check("D10 free again", isFree(s), 1);
    freeSem(s);
    FreeVecPPC(m);
}

/* E: shared procure against this task's EXCLUSIVE hold -- the control */
static void caseE(void)
{
    struct SignalSemaphorePPC* s = newSem();
    struct SemaphoreMessage*   m = newMsg(1);
    struct Message*            got;

    printf("\n  E -- shared procure against our exclusive hold (the control)\n");
    if ((!s) || (!m))
    {
        printf("  no memory\n");
        fails++;
        return;
    }
    ObtainSemaphorePPC(s);
    ProcurePPC(s, m);
    got = GetMsgPPC(port);
    state("after the procure", s);
    check("E1 queued, not granted",
          ((!got) && (s->ssppc_SS.ss_WaitQueue.mlh_Head == (struct MinNode*)m)),
          1);

    ReleaseSemaphorePPC(s);
    if (!got)
    {
        got = GetMsgPPC(port);
    }
    state("after our release", s);
    check("E2 our release grants it: the message is back",
          grantedNow(got, m, s), 1);
    check("E3 no owner: held shared", (ULONG)s->ssppc_SS.ss_Owner, 0);
    check("E4 one nest", (ULONG)(LONG)s->ssppc_SS.ss_NestCount, 1);
    check("E5 queue count 0", (ULONG)(LONG)s->ssppc_SS.ss_QueueCount, 0);
    check("E6 ln_Name reads SM_SHARED again",
          (ULONG)m->ssm_Message.mn_Node.ln_Name, SM_SHARED);

    VacatePPC(s, m);
    drain();
    state("after VacatePPC", s);
    check("E7 free again", isFree(s), 1);
    freeSem(s);
    FreeVecPPC(m);
}

/* F: a SHARED message vacated while queued, then used again -- R8 */
static void caseF(void)
{
    struct SignalSemaphorePPC* s = newSem();
    struct SemaphoreMessage*   m = newMsg(1);
    struct Message*            got;

    printf("\n  F -- a shared message vacated while queued, used again (R8)\n");
    if ((!s) || (!m))
    {
        printf("  no memory\n");
        fails++;
        return;
    }
    ObtainSemaphorePPC(s);
    ProcurePPC(s, m);
    got = GetMsgPPC(port);
    check("F1 queued behind our exclusive hold",
          ((!got) && (s->ssppc_SS.ss_WaitQueue.mlh_Head == (struct MinNode*)m)),
          1);

    VacatePPC(s, m);
    got = GetMsgPPC(port);
    state("after VacatePPC", s);
    check("F2 vacated: the message is back, with no semaphore",
          ((got == (struct Message*)m) && (m->ssm_Semaphore == NULL)), 1);
    check("F3 the waiter word is cleared (NT_REPLYMSG on top)",
          waiterWord(m), REPLIED_WORD);
    check("F4 ln_Name reads SM_SHARED again",
          (ULONG)m->ssm_Message.mn_Node.ln_Name, SM_SHARED);

    /*
     * The same message again, queued: its waiter word must be SM_SHARED
     * with no task. With ln_Name still changed it carries 0x00010000 as a
     * task, which a release would signal -- so it is vacated, not released
     * to, and a library without R8 does not get that far.
     */
    ProcurePPC(s, m);
    got = GetMsgPPC(port);
    check("F5 used again and queued: waiter word SM_SHARED, no task",
          ((!got) ? waiterWord(m) : 0xFFFFFFFFUL), SM_SHARED);
    VacatePPC(s, m);
    drain();
    ReleaseSemaphorePPC(s);
    state("after VacatePPC and our release", s);
    check("F6 free again", isFree(s), 1);
    freeSem(s);
    FreeVecPPC(m);
}

int main(void)
{
    printf("procure -- ProcurePPC against WarpOS's rule (R7), VacatePPC (R8)\n");

    me   = FindTaskPPC(NULL);
    port = CreateMsgPortPPC();
    if (!port)
    {
        printf("  CreateMsgPortPPC failed\n\nFAIL\n");
        return 20;
    }

    caseA();
    caseB();
    caseC();
    caseD();
    caseE();
    caseF();

    drain();
    DeleteMsgPortPPC(port);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
