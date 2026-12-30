/*
 * taskdelete.c -- the end of a task: a frame cannot revive a task that is being removed, the notice TASKATTR_NOTIFYMSG asks for is sent, and no block of a task outlives it.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/ports.h>
#include <exec/tasks.h>
#include <devices/timer.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <powerpc/portsPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define _LVODelay       -198
#define _LVOAvailMem    -216

#define SLEEPERS        10
#define CYCLES          100
#define LEAK_LIMIT      40960UL
#define NOTICE_WAIT_MS  12000
#define SIGBIT_NOBODY   28          /* a signal nothing sends */

#define SLEEPER         "taskdelete sleeper"
#define NOTIFIER        "taskdelete notifier"
#define CYCLER          "taskdelete cycle"

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static volatile ULONG g_up;
static volatile ULONG g_release;
static volatile ULONG g_exited;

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

/* Delay(ticks) on the 68k side; a6 is passed, as tests/async68k does */
static void delayCall(struct PPCArgs* pa, ULONG ticks, ULONG flags)
{
    struct Library* dosBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_DosLib;
    LONG            i;

    for (i = 0; i < (LONG)(sizeof(*pa) / 4); i++)
    {
        ((ULONG*)pa)[i] = 0;
    }
    pa->PP_Code           = (APTR)dosBase;
    pa->PP_Offset         = _LVODelay;
    pa->PP_Flags          = flags;
    pa->PP_Regs[PPREG_A6] = (ULONG)dosBase;
    pa->PP_Regs[PPREG_D1] = ticks;
}

/* exec AvailMem(MEMF_ANY) on the 68k side, as tests/poolfit does */
static ULONG availMem(void)
{
    struct PPCArgs pa;
    LONG           i;

    for (i = 0; i < (LONG)(sizeof(pa) / 4); i++)
    {
        ((ULONG*)&pa)[i] = 0;
    }
    pa.PP_Code           = (APTR)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    pa.PP_Offset         = _LVOAvailMem;
    pa.PP_Regs[PPREG_D1] = MEMF_ANY;
    pa.PP_Regs[PPREG_A6] = (ULONG)pa.PP_Code;
    if (Run68K(&pa) != PPERR_SUCCESS)
    {
        return 0;
    }
    return pa.PP_Regs[PPREG_D0];
}

static ULONG micros(void)
{
    struct timeval t;

    GetSysTimePPC(&t);
    return t.tv_secs * 1000000UL + t.tv_micro;
}

static UBYTE stateOf(struct TaskPPC* task)
{
    return *((volatile UBYTE*)&task->tp_Task.tc_State);
}

void sleeper(void)
{
    struct PPCArgs pa;

    delayCall(&pa, 1, 0);               /* synchronous: gives this task its 68k mirror */
    Run68K(&pa);
    delayCall(&pa, 3, PPF_ASYNC);       /* asynchronous: the reply, 60 ms on, is a frame for this task */
    Run68K(&pa);
    g_up = 1;
    for (;;)
    {
        WaitPPC(1UL << SIGBIT_NOBODY);
    }
}

void notifier(void)
{
    g_up = 1;
    while (!g_release)
    {
        WaitTime(0, 10000);
    }
}

void cycler(void)
{
    g_exited++;
}

static struct TaskPPC* makeTask(APTR code, STRPTR name, struct Message* notice)
{
    struct TaskPPC* me = FindTaskPPC(NULL);
    struct TagItem  ti[8];
    LONG            n = 0;

    ti[n].ti_Tag  = TASKATTR_CODE;
    ti[n++].ti_Data = (ULONG)code;
    ti[n].ti_Tag  = TASKATTR_NAME;
    ti[n++].ti_Data = (ULONG)name;
    ti[n].ti_Tag  = TASKATTR_PRI;
    ti[n++].ti_Data = (ULONG)(LONG)me->tp_Task.tc_Node.ln_Pri;
    ti[n].ti_Tag  = TASKATTR_STACKSIZE;
    ti[n++].ti_Data = 16384;
    ti[n].ti_Tag  = TASKATTR_R2;
    ti[n++].ti_Data = getR2();
    if (notice)
    {
        ti[n].ti_Tag  = TASKATTR_NOTIFYMSG;
        ti[n++].ti_Data = (ULONG)notice;
    }
    ti[n].ti_Tag  = TAG_END;
    ti[n].ti_Data = 0;
    return CreateTaskPPC(ti);
}

int main(void)
{
    struct TaskPPC*   task;
    struct MsgPortPPC* port;
    struct Message*   msg;
    struct Message*   got;
    ULONG             states[SLEEPERS];
    ULONG             i, t, revived = 0, notAsleep = 0, t0, took, before, after, loss;

    printf("taskdelete -- a frame cannot revive a removed task (T3); the notice and the blocks (W4)\n\n");
    fflush(stdout);

    /* 1: T3 */
    for (i = 0; i < SLEEPERS; i++)
    {
        g_up = 0;
        if (!(task = makeTask((APTR)sleeper, SLEEPER, NULL)))
        {
            printf("  CreateTaskPPC failed\n\nFAIL\n");
            return 20;
        }
        for (t = 0; (!g_up) && (t < 500); t++)
        {
            WaitTime(0, 10000);
        }
        for (t = 0; (stateOf(task) != TS_WAIT) && (t < 1000); t++)
        {
            WaitTime(0, 1000);
        }
        if (stateOf(task) != TS_WAIT)
        {
            notAsleep++;
        }

        *((volatile UBYTE*)&task->tp_Task.tc_State) = TS_REMOVED;   /* by hand, on a sleeping task */
        WaitTime(0, 200000);                                       /* the 60 ms Delay is over, its reply handled */
        states[i] = stateOf(task);
        if (states[i] != TS_REMOVED)
        {
            revived++;
        }
        DeleteTaskPPC(task);
    }
    printf("  (states after the frames, 6 is TS_REMOVED:");
    for (i = 0; i < SLEEPERS; i++)
    {
        printf(" %lu", states[i]);
    }
    printf(")\n");
    if (notAsleep)
    {
        printf("  %lu sleeper(s) were not asleep when marked: that run says nothing\n", notAsleep);
        fails++;
    }
    check("1 a frame for a TS_REMOVED task leaves it TS_REMOVED", revived, 0);

    /* 2-4: the notice */
    port = CreateMsgPortPPC();
    msg  = (struct Message*)AllocVecPPC(sizeof(struct Message), MEMF_PUBLIC | MEMF_CLEAR, 0);
    if ((!port) || (!msg))
    {
        printf("  no port or message\n\nFAIL\n");
        return 20;
    }
    msg->mn_ReplyPort = (struct MsgPort*)port;
    msg->mn_Length    = sizeof(struct Message);

    g_up      = 0;
    g_release = 0;
    if (!(task = makeTask((APTR)notifier, NOTIFIER, msg)))
    {
        printf("  CreateTaskPPC failed\n\nFAIL\n");
        return 20;
    }
    for (t = 0; (!g_up) && (t < 500); t++)
    {
        WaitTime(0, 10000);
    }
    WaitTime(0, 1500000);
    got = GetMsgPPC(port);
    check("2 no notice while the task lives (1.5 s)", (ULONG)got, 0);

    g_release = 1;
    printf("  (the task ends; up to 12 s for Kryten ...)\n");
    fflush(stdout);
    t0  = micros();
    got = NULL;
    for (t = 0; (t < NOTICE_WAIT_MS) && (!got); t += 50)
    {
        got = GetMsgPPC(port);
        if (!got)
        {
            WaitTime(0, 50000);
        }
    }
    took = micros() - t0;
    printf("  (waited %lu ms)\n", took / 1000);
    check("3 the message supplied arrives at its reply port", (ULONG)got, (ULONG)msg);
    check("4 and the task is off the task list by then", (ULONG)FindTaskPPC((STRPTR)NOTIFIER), 0);

    FreeVecPPC((APTR)msg);
    DeleteMsgPortPPC(port);
    WaitTime(0, 1000000);               /* Kryten's pass is over */

    /* 5: the blocks */
    printf("  (%d tasks that start and end at once, then 9 s for Kryten ...)\n", CYCLES);
    fflush(stdout);
    before   = availMem();
    g_exited = 0;
    for (i = 0; i < CYCLES; i++)
    {
        if (!makeTask((APTR)cycler, CYCLER, NULL))
        {
            printf("  CreateTaskPPC failed at %lu\n", i);
            fails++;
            break;
        }
        for (t = 0; (g_exited <= i) && (t < 1000); t++)
        {
            WaitTime(0, 1000);
        }
    }
    WaitTime(0, 9000000);
    after = availMem();
    loss  = (before > after) ? (before - after) : 0;
    printf("  (free memory %lu before, %lu after: %lu bytes gone for %lu tasks)\n",
           before, after, loss, g_exited);
    check("5 free memory is within 40 KB after the tasks are gone", (loss < LEAK_LIMIT), 1);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
