/*
 * chown.c -- CreateTaskPPC and TASKPPCF_CHOWN on its caller.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define ROUNDS      250         /* 20 ms waits: about five seconds */

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static int            fails;
static volatile ULONG g_ran;

void child(void)
{
    g_ran = 1;
}

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-52s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
}

int main(void)
{
    struct TaskPPC* me = FindTaskPPC(NULL);
    struct TaskPPC* t;
    struct TagItem  ti[4];
    ULONG           rounds;

    printf("chown -- CreateTaskPPC and TASKPPCF_CHOWN on its caller (R4)\n\n");

    check("0 clear to start with", me->tp_Flags & TASKPPCF_CHOWN, 0);

    /* 1. A CreateTaskPPC that fails: no TASKATTR_CODE. */
    ti[0].ti_Tag  = TASKATTR_NAME;
    ti[0].ti_Data = (ULONG)"chown-nocode";
    ti[1].ti_Tag  = TAG_END;
    ti[1].ti_Data = 0;
    t = CreateTaskPPC(ti);
    check("1a the call failed, as meant", (ULONG)t, 0);
    check("1b TASKPPCF_CHOWN is clear on this task again",
          me->tp_Flags & TASKPPCF_CHOWN, 0);

    /* 2. The control: one that works. */
    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)&child;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)"chown-child";
    ti[2].ti_Tag  = TASKATTR_R2;
    ti[2].ti_Data = getR2();
    ti[3].ti_Tag  = TAG_END;
    ti[3].ti_Data = 0;
    t = CreateTaskPPC(ti);
    check("2a the call worked", (t != NULL), 1);
    check("2b TASKPPCF_CHOWN is clear on this task",
          me->tp_Flags & TASKPPCF_CHOWN, 0);
    for (rounds = 0; (t) && (!g_ran) && (rounds < ROUNDS); rounds++)
    {
        WaitTime(0, 20000);
    }
    check("2c the new task ran", g_ran, 1);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
