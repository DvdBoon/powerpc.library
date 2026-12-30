/*
 * subdemo.c -- a program with many tasks, timers and a screen, built up one ingredient at a time.
 */
#pragma pack(push,2)
#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/tasks.h>
#include <dos/dos.h>
#include <devices/timer.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
/* no lib/ private headers: a test that reaches into the library's own
 * structures is using a mechanism nothing else in tests/ uses */
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>
#include <stdlib.h>

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

#define NSUB_MAX    2
#define ROUNDS      2000        /* a round is a full parent<->subtask cycle */
#define STUCK_SECS  5
#define _LVODelay   -198
#define _LVOWait    -318

/*
 * THE BITS ARE ALLOCATED, NOT HARDCODED, and by the subtask itself, after
 * its first Run68K, out of its own tc_SigAlloc. The library has then merged
 * the mirror's mask into it (kernel.c, ID_DONE), so the bits are free on
 * both sides.
 */
struct Sub
{
    struct TaskPPC* s_Task;
    LONG            s_Bit;          /* the bit its WaitPPC waits on */
    LONG            s_Bit68k;       /* the bit its parked 68k half waits on */
    char            s_Name[32];     /* unique, so the library's mirrors get
                                     * names of their own */
    volatile LONG   s_Ready;        /* both bits allocated */
    volatile LONG   s_Waiting;      /* set before each wait, cleared by the
                                     * parent's answer */
    volatile ULONG  s_Rounds;
    volatile ULONG  s_Run68Ks;      /* successful Run68K calls */
    volatile LONG   s_Err;          /* 1: gave up; 2: finished cleanly */
    LONG            s_UseWaitTime;  /* step 4, subtask 1 */
};

static struct Sub       subs[NSUB_MAX];
static LONG             nsub, park;
static struct TaskPPC*  parent;
static LONG             parentBit;
static volatile LONG    stopNow;

static void clearArgs(struct PPCArgs* pa)
{
    LONG i;

    for (i = 0; i < (LONG)(sizeof(*pa) / 4); i++)
    {
        ((ULONG*)pa)[i] = 0;
    }
}

/* An ordinary 68k library call from a PPC subtask: dos.library/Delay. */
static LONG call68kDelay(struct Library* dosBase, ULONG ticks)
{
    struct PPCArgs pa;

    clearArgs(&pa);
    pa.PP_Code           = (APTR)dosBase;
    pa.PP_Offset         = _LVODelay;
    pa.PP_Regs[PPREG_A6] = (ULONG)dosBase;
    pa.PP_Regs[PPREG_D1] = ticks;
    return Run68K(&pa);
}

static LONG run68kWait(struct ExecBase* sysBase, ULONG sigmask)
{
    struct PPCArgs pa;

    clearArgs(&pa);
    pa.PP_Code           = (APTR)sysBase;
    pa.PP_Offset         = _LVOWait;
    pa.PP_Regs[PPREG_A6] = (ULONG)sysBase;
    pa.PP_Regs[PPREG_D0] = sigmask;
    return Run68K(&pa);
}

void subTask(struct Sub* s)         /* s arrives in r3: TASKATTR_R3 */
{
    struct Library*  dosBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_DosLib;
    struct ExecBase* sysBase = (struct ExecBase*)((struct PPCBase*)PowerPCBase)->PPC_SysLib;

    /* the first Run68K is what makes MasterControl create the mirror */
    if (call68kDelay(dosBase, 1) != PPERR_SUCCESS)
    {
        s->s_Err = 1;
        return;
    }
    s->s_Run68Ks++;

    s->s_Bit68k = AllocSignalPPC(-1);
    s->s_Bit    = AllocSignalPPC(-1);
    if ((s->s_Bit68k == -1) || (s->s_Bit == -1))
    {
        s->s_Err = 1;
        return;
    }
    s->s_Ready = 1;

    while ((!stopNow) && (s->s_Rounds < ROUNDS))
    {
        if (park)
        {
            /* steps 3-4: tell the parent, then park the 68k half until its
             * SignalPPC, relayed by the library, wakes the Wait */
            s->s_Waiting = 1;
            SignalPPC(parent, 1UL << parentBit);
            if (run68kWait(sysBase, 1UL << s->s_Bit68k) != PPERR_SUCCESS)
            {
                s->s_Err = 1;
                break;
            }
            s->s_Run68Ks++;
        }
        else
        {
            /* steps 1-2: an ordinary 68k call first, then tell the parent,
             * so its answer reaches a task that is not inside Run68K */
            if (call68kDelay(dosBase, 1) != PPERR_SUCCESS)
            {
                s->s_Err = 1;
                break;
            }
            s->s_Run68Ks++;
            s->s_Waiting = 1;
            SignalPPC(parent, 1UL << parentBit);
        }

        if (s->s_UseWaitTime)
        {
            WaitTime(0, 1000);
        }
        WaitPPC(1UL << s->s_Bit);
        s->s_Rounds++;
    }

    s->s_Err |= 2;
}

static void dumpTask(const char* what, struct TaskPPC* t)
{
    if (!(t))
    {
        printf("  %-18s (none)\n", what);
        return;
    }
    printf("  %-18s %08lx  alloc=%08lx wait=%08lx recvd=%08lx state=%ld\n",
           what, (ULONG)t, t->tp_Task.tc_SigAlloc, t->tp_Task.tc_SigWait,
           t->tp_Task.tc_SigRecvd, (LONG)t->tp_Task.tc_State);
}

int main(int argc, char** argv)
{
    struct TagItem ti[7];
    struct timeval now;
    ULONG          myR2 = getR2();
    ULONG          lastTotal = 0, quietSince, lastPrint = ~0UL;
    LONG           step = (argc > 1) ? atol(argv[1]) : 0;
    LONG           i, failed = 0, timeouts = 0;

    if ((step < 1) || (step > 4))
    {
        printf("usage: subdemo <step>\n"
               "  1  one subtask: Run68K Delay(1), SignalPPC, WaitPPC\n"
               "  2  + a second subtask (two mirrors at once)\n"
               "  3  + the park: Run68K into exec Wait, released by SignalPPC\n"
               "  4  + subtask 1 waits in WaitTime(0, 1000)\n");
        return 5;
    }
    nsub = (step >= 2) ? 2 : 1;
    park = (step >= 3);

    printf("subdemo step %ld -- %ld subtask(s); each round %s%s\n\n", step, nsub,
           park ? "parks its 68k half in exec Wait until the parent's SignalPPC"
                : "makes a Run68K into dos Delay(1)",
           (step >= 4) ? "; subtask 1 also waits in WaitTime(0, 1000)" : "");

    parent    = FindTaskPPC(NULL);
    parentBit = AllocSignalPPC(-1);
    if (parentBit == -1)
    {
        printf("  AllocSignalPPC failed for the parent\n\nFAIL\n");
        return 20;
    }
    printf("  parent %08lx, its bit %ld\n", (ULONG)parent, parentBit);

    for (i = 0; i < nsub; i++)
    {
        subs[i].s_UseWaitTime = ((step >= 4) && (i == 1));
        sprintf(subs[i].s_Name, "subdemo sub%ld", i);

        ti[0].ti_Tag  = TASKATTR_CODE;
        ti[0].ti_Data = (ULONG)&subTask;
        ti[1].ti_Tag  = TASKATTR_NAME;
        ti[1].ti_Data = (ULONG)subs[i].s_Name;
        ti[2].ti_Tag  = TASKATTR_PRI;
        ti[2].ti_Data = 0;
        ti[3].ti_Tag  = TASKATTR_STACKSIZE;
        ti[3].ti_Data = 32768;
        ti[4].ti_Tag  = TASKATTR_R2;
        ti[4].ti_Data = myR2;
        ti[5].ti_Tag  = TASKATTR_R3;
        ti[5].ti_Data = (ULONG)&subs[i];
        ti[6].ti_Tag  = TAG_END;
        ti[6].ti_Data = 0;

        if (!(subs[i].s_Task = CreateTaskPPC(ti)))
        {
            printf("  CreateTaskPPC failed for subtask %ld\n\nFAIL\n", i);
            stopNow = 1;
            return 20;
        }
        printf("  subtask %ld %08lx%s\n", i, (ULONG)subs[i].s_Task,
               subs[i].s_UseWaitTime ? ", plus WaitTime" : "");
    }

    printf("\n  round     sub0        sub1        run68k calls\n");

    GetSysTimePPC(&now);
    quietSince = now.tv_secs;

    while (1)
    {
        ULONG total = 0, calls = 0;
        LONG  done  = 0;

        if (!(WaitTime(1UL << parentBit, 1000000) & (1UL << parentBit)))
        {
            timeouts++;
        }

        for (i = 0; i < nsub; i++)
        {
            total += subs[i].s_Rounds;
            calls += subs[i].s_Run68Ks;
            if (subs[i].s_Err)
            {
                done++;
            }
            /* answer a subtask that has said it waits -- once. Steps 3-4
             * first release its parked 68k half; the second bit is for its
             * WaitPPC. Both go to the PPC subtask, never to a mirror. */
            if ((subs[i].s_Ready) && (subs[i].s_Waiting))
            {
                subs[i].s_Waiting = 0;
                if (park)
                {
                    SignalPPC(subs[i].s_Task, 1UL << subs[i].s_Bit68k);
                }
                SignalPPC(subs[i].s_Task, 1UL << subs[i].s_Bit);
            }
        }

        GetSysTimePPC(&now);
        if (total != lastTotal)
        {
            lastTotal  = total;
            quietSince = now.tv_secs;
            if (now.tv_secs != lastPrint)
            {
                lastPrint = now.tv_secs;
                if (nsub > 1)
                {
                    printf("  %-9lu %-11lu %-11lu %lu\n", total,
                           subs[0].s_Rounds, subs[1].s_Rounds, calls);
                }
                else
                {
                    printf("  %-9lu %-11lu %-11s %lu\n", total,
                           subs[0].s_Rounds, "-", calls);
                }
            }
        }
        else if ((now.tv_secs - quietSince) >= STUCK_SECS)
        {
            printf("\n  STALLED: no round completed in %d seconds\n\n", STUCK_SECS);
            failed = 1;
            break;
        }

        if (done >= nsub)
        {
            break;
        }
    }

    /* let every subtask still in its loop out before this program ends; a
     * subtask that has finished is gone, and must not be signalled */
    stopNow = 1;
    for (i = 0; i < nsub; i++)
    {
        if ((subs[i].s_Ready) && (!(subs[i].s_Err & 2)))
        {
            SignalPPC(subs[i].s_Task, (1UL << subs[i].s_Bit68k) | (1UL << subs[i].s_Bit));
        }
    }
    WaitTime(0, 500000);

    printf("\n  rounds: sub0 %lu, sub1 %lu, run68k calls %lu\n",
           subs[0].s_Rounds, (nsub > 1) ? subs[1].s_Rounds : 0,
           subs[0].s_Run68Ks + ((nsub > 1) ? subs[1].s_Run68Ks : 0));
    printf("  parent WaitTime timeouts: %ld\n", timeouts);

    dumpTask("parent", parent);
    for (i = 0; i < nsub; i++)
    {
        dumpTask("subtask", subs[i].s_Task);
    }

    if (failed)
    {
        printf("\n  Run sigdump alongside this to see both halves of each\n"
               "  pair at the moment it stopped.\n\nFAIL\n");
        return 20;
    }

    printf("\nPASS\n");
    return 0;
}
