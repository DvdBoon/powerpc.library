/*
 * excgate.c -- the kernel runs a task's exception handler by its tc_ExceptCode, not by its tc_ExceptData.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/tasks.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define TEST_BIT        24          /* asked for by number, as tests/firstcall.c */

static volatile ULONG g_count;

static int fails;

ULONG handlerCount(ULONG mask)
{
    g_count++;
    return mask;
}

ULONG handlerNoData(ULONG mask)
{
    return 0;
}

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-62s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
}

static int sameWord(const char* a, const char* b)
{
    while ((*a) && (*a == *b))
    {
        a++;
        b++;
    }
    return (*a == *b);
}

int main(int argc, char** argv)
{
    struct TaskPPC* me = FindTaskPPC(NULL);
    LONG            bit;
    ULONG           sig, pending, armed;
    int             e61ok, force = 0;

    printf("excgate -- the handler is run by tc_ExceptCode, not by tc_ExceptData (E6)\n\n");

    if ((argc > 1) && (sameWord(argv[1], "crash")))
    {
        force = 1;
    }

    if ((bit = AllocSignalPPC(TEST_BIT)) != TEST_BIT)
    {
        printf("  AllocSignalPPC(%d) failed\n\nFAIL\n", TEST_BIT);
        return 20;
    }
    sig = 1UL << bit;
    SetSignalPPC(0, sig);       /* nothing pending, so arming runs no handler */

    /* E6.0: the harness. Flag 1 stores our r2; a handler that counts through it. */
    me->tp_Task.tc_ExceptCode = (APTR)handlerCount;
    SetExceptPPC(sig, sig, 1);
    SignalPPC(me, sig);
    pending = SetSignalPPC(0, 0) & sig;
    armed   = SetExceptPPC(0, 0, 0) & sig;
    check("E6.0  flag 1, code set: the handler ran once", g_count, 1);
    check("E6.0b ... the signal is not pending", pending, 0);
    check("E6.0b ... and is armed again (the handler returned it)", armed, sig);
    SetExceptPPC(0, sig, 0);
    SetSignalPPC(0, sig);
    if (fails)
    {
        printf("\n  the harness does not hold: what follows says nothing\n\nINCONCLUSIVE\n");
        me->tp_Task.tc_ExceptCode = NULL;
        me->tp_Task.tc_ExceptData = NULL;
        FreeSignalPPC(bit);
        return 5;
    }

    /* E6.1: tc_ExceptData NULL, flag 0, a handler that needs no r2 and returns 0. */
    me->tp_Task.tc_ExceptData = NULL;
    me->tp_Task.tc_ExceptCode = (APTR)handlerNoData;
    SetExceptPPC(sig, sig, 0);
    SignalPPC(me, sig);
    pending = SetSignalPPC(0, 0) & sig;
    armed   = SetExceptPPC(0, 0, 0) & sig;
    check("E6.1  data NULL, flag 0: the signal is not pending", pending, 0);
    check("E6.1b ... and is not armed (the handler returned 0)", armed, 0);
    e61ok = ((pending == 0) && (armed == 0));
    SetExceptPPC(0, sig, 0);
    SetSignalPPC(0, sig);

    /* E6.2: tc_ExceptCode NULL, tc_ExceptData set (flag 1). Halts a library with the data gate. */
    if ((!e61ok) && (!force))
    {
        printf("  E6.2  skipped: E6.1 showed the data gate, so the signal would make the kernel\n"
               "        call address 0 and halt the machine; run \"excgate crash\" to do it\n");
    }
    else
    {
        printf("\n  E6.2 next: a machine that stops here is a library that called address 0\n");
        fflush(stdout);
        me->tp_Task.tc_ExceptCode = NULL;
        SetExceptPPC(sig, sig, 1);
        SignalPPC(me, sig);
        pending = SetSignalPPC(0, 0) & sig;
        armed   = SetExceptPPC(0, 0, 0) & sig;
        check("E6.2  code NULL, data set: the signal is pending", pending, sig);
        check("E6.2b ... and still armed, and this task still runs", armed, sig);
        SetExceptPPC(0, sig, 0);
        SetSignalPPC(0, sig);
    }

    me->tp_Task.tc_ExceptCode = NULL;
    me->tp_Task.tc_ExceptData = NULL;
    FreeSignalPPC(bit);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
