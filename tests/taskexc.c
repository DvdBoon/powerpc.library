/*
 * taskexc.c -- a task exception handler runs once for every signal that hits it.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/tasks.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define ROUNDS          20000
#define TEST_BIT        24          /* asked for by number, as tests/firstcall.c */

static volatile ULONG g_count;

static int fails;

ULONG handler(ULONG mask)
{
    g_count++;
    return mask;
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

int main(void)
{
    struct TaskPPC* me = FindTaskPPC(NULL);
    LONG            bit;
    ULONG           sig, old, i, before;

    printf("taskexc -- a task exception handler runs once per signal (T5)\n\n");

    if ((bit = AllocSignalPPC(TEST_BIT)) != TEST_BIT)
    {
        printf("  AllocSignalPPC(%d) failed\n\nFAIL\n", TEST_BIT);
        return 20;
    }
    sig = 1UL << bit;
    SetSignalPPC(0, sig);       /* nothing pending, so arming runs no handler */

    me->tp_Task.tc_ExceptCode = (APTR)handler;
    old = SetExceptPPC(sig, sig, 1);
    check("1 the signal was no exception signal before", old & sig, 0);

    for (i = 0; i < ROUNDS; i++)
    {
        SignalPPC(me, sig);
    }
    check("2 20,000 signals ran the handler 20,000 times", g_count, ROUNDS);

    SetExceptPPC(0, sig, 0);
    before = g_count;
    SignalPPC(me, sig);
    check("3 disarmed: a signal runs no handler", g_count - before, 0);
    check("4 ... and it is pending instead", SetSignalPPC(0, 0) & sig, sig);

    SetSignalPPC(0, sig);
    me->tp_Task.tc_ExceptCode = NULL;
    FreeSignalPPC(bit);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
