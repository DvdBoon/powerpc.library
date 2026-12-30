/*
 * exccalls.c -- library calls from inside an exception handler that a task makes with an "sc": SetCache, and the two message frames of Signal68K (CreateMsgFramePPC, SendMsgFramePPC).
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

/*
 * NON-ZERO and NOT 4-BYTE ALIGNED, so kernel.c's syscall gate hands it to the
 * registered handlers instead of reading it as a struct SysCall*.
 */
#define R3_IN       0x45584301UL     /* 'EXC',1                       */
#define R4_IN       0x45584302UL
#define R3_OUT      0x4F555432UL     /* 'OUT2': the handler's answer  */

#define _LVOFindTask    -294

/* this task's own sc: r3 and r4 in, r3 back as the handler left xco_R3 */
ASMFUNC2(ULONG, doSc, ULONG, ULONG, "\tsc")

/*
 * A SMALLCONTEXT handler is entered with r2 = EXCATTR_DATA and r3 = the
 * XContext. Passing our own TOC as EXCATTR_DATA lets an ordinary C function
 * be the handler and still reach its globals and PowerPCBase.
 */
ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static volatile ULONG g_hits;
static volatile ULONG g_mode[3];
static volatile ULONG g_bit;
static struct Task* volatile g_half68k;
static ULONG g_buf[8];

/*
 * THE HANDLER. It makes exactly the calls this test is about and nothing
 * else: no printf, no allocation.
 */
ULONG handler(struct XContext* xc)
{
    g_hits++;
    g_mode[0] = IsExceptionMode() ? 1 : 0;

    SetCache(CACHE_DCACHEFLUSH, (APTR)g_buf, sizeof(g_buf));
    g_mode[1] = IsExceptionMode() ? 1 : 0;

    Signal68K(g_half68k, g_bit);
    g_mode[2] = IsExceptionMode() ? 1 : 0;

    xc->xco_R3 = R3_OUT;
    return EXCRETURN_ABORT;
}

static int fails;

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-48s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
}

static struct Task* my68kHalf(void)
{
    struct PPCArgs pa;
    LONG           i;

    for (i = 0; i < (LONG)(sizeof(pa) / 4); i++)
    {
        ((ULONG*)&pa)[i] = 0;
    }
    pa.PP_Code           = (APTR)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    pa.PP_Offset         = _LVOFindTask;
    pa.PP_Regs[PPREG_A6] = (ULONG)pa.PP_Code;
    if (Run68K(&pa) != PPERR_SUCCESS)
    {
        return NULL;
    }
    return (struct Task*)pa.PP_Regs[PPREG_D0];
}

static void fillTags(struct TagItem* ti, APTR code, APTR task)
{
    ti[0].ti_Tag  = EXCATTR_CODE;
    ti[0].ti_Data = (ULONG)code;
    ti[1].ti_Tag  = EXCATTR_DATA;
    ti[1].ti_Data = getR2();
    ti[2].ti_Tag  = EXCATTR_TASK;
    ti[2].ti_Data = (ULONG)task;
    ti[3].ti_Tag  = EXCATTR_EXCID;
    ti[3].ti_Data = EXCF_SC;
    ti[4].ti_Tag  = EXCATTR_FLAGS;
    ti[4].ti_Data = EXCF_LOCAL | EXCF_SMALLCONTEXT;
    ti[5].ti_Tag  = EXCATTR_PRI;
    ti[5].ti_Data = 0;
    ti[6].ti_Tag  = TAG_END;
    ti[6].ti_Data = 0;
}

int main(void)
{
    struct TagItem ti[7];
    APTR           me;
    APTR           xlock;
    struct Task*   half68k;
    LONG           bitNum;
    ULONG          ret;
    ULONG          got;

    printf("exccalls -- library calls from inside an exception handler (K1)\n\n");

    /* the bit first: the Run68K below carries this task's allocation to the
     * 68k half, whose Wait must include the bit to forward it back */
    if ((bitNum = AllocSignalPPC(-1)) == -1)
    {
        printf("  AllocSignalPPC failed\n\nFAIL\n");
        return 20;
    }
    g_bit     = 1UL << bitNum;
    half68k   = my68kHalf();
    g_half68k = half68k;
    printf("  this task's 68k half 0x%08lx, signal bit %ld\n\n", (ULONG)half68k, bitNum);

    check("0a outside a handler, IsExceptionMode()", IsExceptionMode() ? 1 : 0, 0);
    check("0b this task's 68k half (Run68K FindTask(NULL))", (half68k != NULL), 1);
    if (!half68k)
    {
        FreeSignalPPC(bitNum);
        printf("\nFAIL\n");
        return 20;
    }

    me = (APTR)FindTaskPPC(NULL);
    fillTags(ti, (APTR)&handler, me);
    if (!(xlock = SetExcHandler(ti)))
    {
        FreeSignalPPC(bitNum);
        printf("\n  SetExcHandler failed -- the library refused LOCAL|SMALLCONTEXT "
               "on EXCF_SC\n\nFAIL\n");
        return 20;
    }

    SetSignalPPC(0, g_bit);
    printf("\n  sc into the handler -- a library without the fix hangs here\n\n");
    fflush(stdout);

    ret = doSc(R3_IN, R4_IN);

    RemExcHandler(xlock);
    got = WaitTime(g_bit, 2000000) & g_bit;

    check("1  the handler was entered exactly once", g_hits, 1);
    check("2  exception mode on the handler's entry", g_mode[0], 1);
    check("3  still in exception mode after SetCache", g_mode[1], 1);
    check("4  still in exception mode after Signal68K", g_mode[2], 1);
    check("5  this task's sc returned the handler's r3", ret, R3_OUT);
    check("6  the signal the handler sent came back", got, g_bit);
    check("7  outside again, IsExceptionMode()", IsExceptionMode() ? 1 : 0, 0);

    FreeSignalPPC(bitNum);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
