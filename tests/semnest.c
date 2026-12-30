/*
 * semnest.c -- ObtainSemaphoreSharedPPC counts its grant under pp_Mutex.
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

#define RUN_ROUNDS  50          /* 100 ms rounds: about five seconds */
#define ROUNDS      250         /* 20 ms waits for the tasks to finish: about five seconds */
#define MINWAKES    2000        /* fewer wake-ups than this prove nothing */

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static struct SignalSemaphorePPC* g_sem;

static volatile ULONG g_stop;       /* this task, or a task that found a fault: end the loops */
static volatile ULONG g_wDone;      /* the worker has left its loop */
static volatile ULONG g_pDone;      /* the preemptor has left its loop and let go */
static volatile ULONG g_loops;      /* the worker's obtain and release pairs */
static volatile ULONG g_wakes;      /* the preemptor's wake-ups */
static volatile ULONG g_wBad;       /* the worker read a count below 1 while holding */
static volatile LONG  g_wBadNest;
static volatile ULONG g_pBad;       /* the preemptor read a count below 1 while holding */
static volatile LONG  g_pBadNest;
static volatile ULONG g_pHolding;   /* the preemptor holds it shared */

void worker(void)
{
    LONG nest;

    while (!g_stop)
    {
        ObtainSemaphoreSharedPPC(g_sem);

        nest = (LONG)g_sem->ssppc_SS.ss_NestCount;
        if (nest < 1)
        {
            /* a lost update; the release would take the count below 0 and halt this task */
            g_wBadNest = nest;
            g_wBad = 1;
            g_stop = 1;
            break;
        }

        ReleaseSemaphorePPC(g_sem);
        g_loops++;
    }
    g_wDone = 1;
}

void preemptor(void)
{
    ULONG rnd = 12345;
    LONG  nest;

    while (!g_stop)
    {
        rnd = rnd * 1664525UL + 1013904223UL;
        WaitTime(0, 50 + ((rnd >> 20) & 63));

        if (g_stop)
        {
            break;
        }
        g_wakes++;

        if (!g_pHolding)
        {
            ObtainSemaphoreSharedPPC(g_sem);
            g_pHolding = 1;
        }
        else
        {
            nest = (LONG)g_sem->ssppc_SS.ss_NestCount;
            if (nest < 1)
            {
                g_pBadNest = nest;
                g_pBad = 1;
                g_stop = 1;
                break;
            }
            ReleaseSemaphorePPC(g_sem);
            g_pHolding = 0;
        }
    }

    /* let go of it, if the loop ended while this task held it and the count is sane */
    if ((g_pHolding) && (!g_pBad))
    {
        nest = (LONG)g_sem->ssppc_SS.ss_NestCount;
        if (nest < 1)
        {
            g_pBadNest = nest;
            g_pBad = 1;
        }
        else
        {
            ReleaseSemaphorePPC(g_sem);
            g_pHolding = 0;
        }
    }
    g_pDone = 1;
}

static int fails;

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-58s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
}

static struct TaskPPC* spawn(void (*code)(void), char* name, LONG pri)
{
    struct TagItem ti[6];

    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)code;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)name;
    ti[2].ti_Tag  = TASKATTR_PRI;
    ti[2].ti_Data = (ULONG)pri;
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

int main(void)
{
    struct TaskPPC*  me;
    struct TaskPPC*  w = NULL;
    struct TaskPPC*  p = NULL;
    struct MinList*  q;
    ULONG            r, wDone = 1, pDone = 1, owner, attempt, fault;
    LONG             pri, nest, count;
    int              ok, inited = 0;

    printf("semnest -- ObtainSemaphoreSharedPPC counts its grant under pp_Mutex (W5)\n\n");

    me    = FindTaskPPC(NULL);
    g_sem = (struct SignalSemaphorePPC*)AllocVecPPC(sizeof(struct SignalSemaphorePPC),
                                                    MEMF_PUBLIC | MEMF_CLEAR, 0);
    if ((g_sem) && (InitSemaphorePPC(g_sem)))
    {
        inited = 1;
    }
    if (!inited)
    {
        printf("  could not set up the semaphore\n\nINCONCLUSIVE\n");
        if (g_sem)
        {
            FreeVecPPC(g_sem);
        }
        return 5;
    }
    q = &g_sem->ssppc_SS.ss_WaitQueue;

    /* 0: the harness -- one shared obtain and release by this task, counted right */
    ObtainSemaphoreSharedPPC(g_sem);
    ok = ((LONG)g_sem->ssppc_SS.ss_NestCount == 1) &&
         ((LONG)g_sem->ssppc_SS.ss_QueueCount == 0) &&
         (g_sem->ssppc_SS.ss_Owner == NULL);
    ReleaseSemaphorePPC(g_sem);
    ok = ok && ((LONG)g_sem->ssppc_SS.ss_NestCount == 0) &&
         ((LONG)g_sem->ssppc_SS.ss_QueueCount == -1) &&
         (g_sem->ssppc_SS.ss_Owner == NULL);
    if (!ok)
    {
        printf("  one shared obtain and release did not count 1, 0, 0 and then 0, -1, 0\n\nINCONCLUSIVE\n");
        FreeSemaphorePPC(g_sem);
        FreeVecPPC(g_sem);
        return 5;
    }
    printf("  harness: one shared obtain and release by this task is counted right\n");

    pri = (LONG)me->tp_Task.tc_Node.ln_Pri;
    w = spawn(&worker, "semnest-worker", pri);
    p = spawn(&preemptor, "semnest-preemptor", pri + 1);
    if ((!w) || (!p))
    {
        printf("  CreateTaskPPC failed -- this test needs two more tasks\n");
        g_stop = 1;
        if (w)
        {
            waitFlag(&g_wDone);
        }
        if (p)
        {
            waitFlag(&g_pDone);
        }
        FreeSemaphorePPC(g_sem);
        FreeVecPPC(g_sem);
        printf("\nINCONCLUSIVE\n");
        return 5;
    }
    printf("  worker 0x%08lx, preemptor 0x%08lx, semaphore 0x%08lx; running for about five seconds\n\n",
           (ULONG)w, (ULONG)p, (ULONG)g_sem);

    for (r = 0; (r < RUN_ROUNDS) && (!g_stop); r++)
    {
        WaitTime(0, 100000);
    }
    g_stop = 1;

    wDone = waitFlag(&g_wDone);
    pDone = waitFlag(&g_pDone);

    nest    = (LONG)g_sem->ssppc_SS.ss_NestCount;
    count   = (LONG)g_sem->ssppc_SS.ss_QueueCount;
    owner   = (ULONG)g_sem->ssppc_SS.ss_Owner;

    printf("  the worker made %lu obtain and release pairs, the preemptor woke %lu times\n",
           (ULONG)g_loops, (ULONG)g_wakes);
    printf("  at the end: count %ld, queue count %ld, owner 0x%08lx\n\n", nest, count, owner);

    check("T1 the worker finished", wDone, 1);
    check("T2 the preemptor finished", pDone, 1);
    check("1 reads of a count below 1 by the worker, while holding", g_wBad, 0);
    if (g_wBad)
    {
        printf("    it read %ld at a release\n", (LONG)g_wBadNest);
    }
    check("2 reads of a count below 1 by the preemptor, while holding", g_pBad, 0);
    if (g_pBad)
    {
        printf("    it read %ld at a release\n", (LONG)g_pBadNest);
    }
    check("3 at the end the count is 0", (ULONG)nest, 0);
    check("4 ... the queue count is -1", (ULONG)(count + 1), 0);
    check("5 ... the owner is 0", owner, 0);
    check("6 ... the wait queue is empty",
          (ULONG)(q->mlh_TailPred == (struct MinNode*)q), 1);

    attempt = (ULONG)AttemptSemaphorePPC(g_sem);
    check("7 ... AttemptSemaphorePPC succeeds", attempt, ATTEMPT_SUCCESS);
    if (attempt == ATTEMPT_SUCCESS)
    {
        ReleaseSemaphorePPC(g_sem);
        check("7b ... and a release leaves it free",
              (ULONG)(((LONG)g_sem->ssppc_SS.ss_NestCount == 0) &&
                      ((LONG)g_sem->ssppc_SS.ss_QueueCount == -1) &&
                      (g_sem->ssppc_SS.ss_Owner == NULL)), 1);
    }

    fault = fails;
    if ((!fault) && (g_wakes < MINWAKES))
    {
        printf("\n  no fault, but the preemptor woke only %lu times (%lu needed): too few preemptions to say anything\n"
               "\nINCONCLUSIVE\n", (ULONG)g_wakes, (ULONG)MINWAKES);
        fails = 0;
        ok = 0;
    }
    else
    {
        ok = 1;
    }

    if ((wDone) && (pDone))
    {
        FreeSemaphorePPC(g_sem);
        FreeVecPPC(g_sem);
    }
    else
    {
        /* a task may still use it: leave it allocated */
        printf("  a task is still running; the semaphore stays allocated\n");
    }

    if (!ok)
    {
        return 5;
    }
    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
