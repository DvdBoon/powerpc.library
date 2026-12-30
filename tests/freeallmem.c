/*
 * freeallmem.c -- FreeAllMem frees all memory of the task that calls it, and WaitTime gives the count register back.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#ifndef MEMF_PPC
#define MEMF_PPC        0x2000UL        /* lib/constants.h; the public headers stop short of it */
#endif

#define _LVOAvailMem    -216
#define MB              0x100000UL
#define SLACK           0x10000UL       /* 64 KB */
#define SLACK_POOL      0x90000UL       /* a puddle of AllocVecPPC's pool, 0x80200, and some */
#define CTR_VALUE       0x00012345UL

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

/* WaitTime(signals, us) with a value in CTR; what CTR holds when it returns */
ASMFUNC4(ULONG, __ctrWaitTime, void*, ULONG, ULONG, ULONG,
    "\tmtctr\tr6\n\tstwu\tr1,-64(r1)\n\tlwz\tr0,-550(r3)\n\tmtlr\tr0\n\tblrl\n"
    "\taddi\tr1,r1,64\n\tmfctr\tr3")

static volatile ULONG g_before, g_between, g_after, g_afterNew, g_again, g_done, g_stage;

static int fails;

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-58s got 0x%08lx want 0x%08lx  %s\n", what, got, want, ok ? "ok" : "FAIL");
}

static ULONG freePPC(void)
{
    struct PPCArgs pa;
    LONG           i;

    for (i = 0; i < (LONG)(sizeof(pa) / 4); i++)
    {
        ((ULONG*)&pa)[i] = 0;
    }
    pa.PP_Code           = (APTR)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    pa.PP_Offset         = _LVOAvailMem;
    pa.PP_Regs[PPREG_A6] = (ULONG)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    pa.PP_Regs[PPREG_D1] = MEMF_PPC;
    Run68K(&pa);
    return pa.PP_Regs[PPREG_D0];
}

void worker(void)
{
    APTR  pool, a, b, c;
    ULONG n;

    freePPC();                              /* the first Run68K makes this task's 68k half */
    g_before = freePPC();
    a = AllocVecPPC(MB, MEMF_PUBLIC, 0);
    b = AllocVecPPC(MB, MEMF_PUBLIC | MEMF_CLEAR, 0);
    c = NULL;
    if (pool = CreatePoolPPC(MEMF_PUBLIC, 0x10000, 0x8000))
    {
        c = AllocPooledPPC(pool, MB / 2);
        AllocPooledPPC(pool, MB / 2);
        for (n = 0; n < 100; n++)
        {
            AllocPooledPPC(pool, 1000);
        }
    }
    g_between = freePPC();
    g_stage   = ((a) && (b) && (c)) ? 1 : 0;

    FreeAllMem();
    g_after = freePPC();

    FreeAllMem();
    g_stage += 2;

    if (a = AllocVecPPC(MB, MEMF_PUBLIC | MEMF_CLEAR, 0))
    {
        ((ULONG*)a)[0]          = 1;
        ((ULONG*)a)[MB / 4 - 1] = 2;
        g_again = ((ULONG*)a)[0] + ((ULONG*)a)[MB / 4 - 1] + ((ULONG*)a)[1000];
        FreeVecPPC(a);
    }
    g_afterNew = freePPC();
    g_done = 1;
}

int main(void)
{
    struct TagItem  ti[5];
    struct TaskPPC* me = FindTaskPPC(NULL);
    ULONG*          mine;
    ULONG           i, bad = 0, ctr1, ctr2;

    printf("freeallmem -- FreeAllMem, and WaitTime's count register\n\n");

    if (!(mine = (ULONG*)AllocVecPPC(4096, MEMF_PUBLIC, 0)))
    {
        printf("  AllocVecPPC failed\n\nINCONCLUSIVE\n");
        return 5;
    }
    for (i = 0; i < 1024; i++)
    {
        mine[i] = i ^ 0xA5A5A5A5UL;
    }

    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)&worker;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)"freeallmem worker";
    ti[2].ti_Tag  = TASKATTR_PRI;
    ti[2].ti_Data = (ULONG)(LONG)me->tp_Task.tc_Node.ln_Pri;
    ti[3].ti_Tag  = TASKATTR_R2;
    ti[3].ti_Data = getR2();
    ti[4].ti_Tag  = TAG_END;
    ti[4].ti_Data = 0;
    if (!CreateTaskPPC(ti))
    {
        printf("  CreateTaskPPC failed\n\nINCONCLUSIVE\n");
        FreeVecPPC(mine);
        return 5;
    }
    for (i = 0; (!g_done) && (i < 500); i++)
    {
        WaitTime(0, 20000);
    }
    if (!g_done)
    {
        printf("  the worker did not end within 10 s\n\nFAIL\n");
        return 20;
    }

    printf("  free PPC memory: %lu, %lu with 3 MB in use, %lu after FreeAllMem\n",
           g_before, g_between, g_after);
    check("1  the allocations took 3 MB or more", ((g_stage & 1) && ((g_before - g_between) >= (3 * MB))) ? 1 : 0, 1);
    check("2  after FreeAllMem the memory is back", ((g_after + SLACK) >= g_before) ? 1 : 0, 1);
    check("3  a second FreeAllMem returns", g_stage & 2, 2);
    check("4  AllocVecPPC after it: usable and cleared", g_again, 3);
    check("4  and FreeVecPPC gives it back", ((g_afterNew + SLACK_POOL) >= g_after) ? 1 : 0, 1);
    for (i = 0; i < 1024; i++)
    {
        if (mine[i] != (i ^ 0xA5A5A5A5UL))
        {
            bad++;
        }
    }
    check("5  this task's own memory: words that changed", bad, 0);
    FreeVecPPC(mine);

    ctr1 = __ctrWaitTime(PowerPCBase, 0, 1000, CTR_VALUE);
    ctr2 = __ctrWaitTime(PowerPCBase, 0, 150000, CTR_VALUE + 1);
    check("6  CTR after WaitTime(0, 1000)", ctr1, CTR_VALUE);
    check("7  CTR after WaitTime(0, 150000)", ctr2, CTR_VALUE + 1);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
