/*
 * longname.c -- a PPC task with a long name gets its 68k mirror.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/tasks.h>
#include <dos/dos.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define _LVODelay       -198
#define ROUNDS          250         /* 20 ms polls: about five seconds */
#define TASKS           3

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static const ULONG       g_len[TASKS] = { 10, 253, 300 };
static char              g_name[TASKS][304];
static volatile ULONG    g_which;
static volatile ULONG    g_done[TASKS];
static volatile LONG     g_result[TASKS];

static int fails;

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
    ULONG           which = g_which;

    g_result[which] = call68kDelay(dosBase, 1);
    g_done[which]   = 1;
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

static struct TaskPPC* makeTask(APTR code, STRPTR name)
{
    struct TaskPPC* me = FindTaskPPC(NULL);
    struct TagItem  ti[6];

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

/* "longname <i> " then 'x' up to len characters, then the terminator */
static void makeName(char* buf, ULONG i, ULONG len)
{
    ULONG n;

    sprintf(buf, "longname %lu ", i + 1);
    for (n = 0; buf[n]; n++)
    {
    }
    while (n < len)
    {
        buf[n++] = 'x';
    }
    buf[len] = 0;
}

int main(void)
{
    static const char* what[TASKS] =
    {
        "1 the 10-character task's Run68K returned",
        "2 the 253-character task's Run68K returned",
        "3 the 300-character task's Run68K returned"
    };
    ULONG i;

    printf("longname -- a PPC task with a long name gets its 68k mirror (P5)\n\n");

    for (i = 0; i < TASKS; i++)
    {
        makeName(g_name[i], i, g_len[i]);

        if (i == TASKS - 1)
        {
            printf("  (a library with P5 freezes the machine at the next check -- then reset)\n");
            fflush(stdout);
        }

        g_which = i;
        if (!(makeTask((APTR)sub, (STRPTR)g_name[i])))
        {
            printf("  CreateTaskPPC failed for task %lu\n\nFAIL\n", i + 1);
            return 20;
        }

        check(what[i], waitFlag(&g_done[i]), 1);
        if (g_done[i])
        {
            printf("  (its Run68K gave %ld)\n", g_result[i]);
        }
        else
        {
            /* it may still run: do not reuse g_which */
            printf("\nFAIL\n");
            return 20;
        }
    }

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
