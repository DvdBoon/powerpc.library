/*
 * smallexc.c -- the SMALLCONTEXT exception path.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define R3_IN       0x54455301UL     /* 'TES',1 -- what sc is given          */
#define R4_IN       0x54455302UL
#define R3_MID      0x4D494431UL     /* 'MID1' -- the first handler's write  */
#define R3_OUT      0x4F555431UL     /* 'OUT1' -- the second handler's write */

extern ULONG do_sc(ULONG r3, ULONG r4);
extern void  do_sc_end(void);

/*
 * A SMALLCONTEXT handler is entered with r2 = EXCATTR_DATA and r3 = the
 * XContext, by "lwz r2,18(r3) / lwz r0,14(r3) / mtlr r0 / blrl" in
 * _SmallExcHandler. Passing our own TOC as EXCATTR_DATA is what lets an
 * ordinary C function be the handler and still reach its globals.
 */
ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static volatile ULONG g_seq;          /* how many handlers have run          */
static volatile ULONG g_hits[2];      /* calls to each, by position in chain */
static volatile ULONG g_excid[2];
static volatile ULONG g_r3[2];

static ULONG body(struct XContext* xc)
{
    ULONG slot = g_seq;

    if (slot > 1)
    {
        return EXCRETURN_ABORT;       /* should not happen; do not run on */
    }

    g_seq = slot + 1;
    g_hits[slot]++;
    g_excid[slot] = xc->xco_ExcID;
    g_r3[slot]    = xc->xco_R3;

    if (slot == 0)
    {
        xc->xco_R3 = R3_MID;
        return EXCRETURN_NORMAL;
    }

    xc->xco_R3 = R3_OUT;
    return EXCRETURN_ABORT;
}

ULONG handlerA(struct XContext* xc)
{
    return body(xc);
}

ULONG handlerB(struct XContext* xc)
{
    return body(xc);
}

#define MAX_GUARD 32

static ULONG snapshot[MAX_GUARD];

static int fails;

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-46s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
}

#define _LVOFindTask    -294

static APTR my68kHalf(void)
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
    return (APTR)pa.PP_Regs[PPREG_D0];
}

static ULONG forwarded(APTR half68k, ULONG bit)
{
    SetSignalPPC(0, bit);
    Signal68K(half68k, bit);
    return WaitTime(bit, 2000000) & bit;
}

static void fillTags(struct TagItem* ti, APTR code, LONG pri, APTR task)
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
    ti[5].ti_Data = (ULONG)pri;
    ti[6].ti_Tag  = TAG_END;
    ti[6].ti_Data = 0;
}

int main(void)
{
    struct TagItem tiA[7];
    struct TagItem tiB[7];
    APTR   me;
    APTR   xlockA;
    APTR   xlockB;
    APTR   half68k;
    LONG   fwdNum;
    ULONG  fwdBit;
    ULONG  ret;
    ULONG* code  = (ULONG*)(APTR)do_sc;
    ULONG  words = ((ULONG)(APTR)do_sc_end - (ULONG)(APTR)do_sc) / 4;
    ULONG  i;

    printf("smallexc -- powerpc.library SMALLCONTEXT exception path\n\n");

    if (words > MAX_GUARD)
    {
        words = MAX_GUARD;
    }
    for (i = 0; i < words; i++)
    {
        snapshot[i] = code[i];
    }
    printf("  snapshotted %lu words of do_sc at 0x%08lx\n",
           words, (ULONG)(APTR)do_sc);

    /* the bit first: the Run68K below carries this task's allocation to the
     * 68k half, whose Wait must include the bit to forward it */
    if ((fwdNum = AllocSignalPPC(-1)) == -1)
    {
        printf("\n  AllocSignalPPC failed\n\nFAIL\n");
        return 20;
    }
    fwdBit  = 1UL << fwdNum;
    half68k = my68kHalf();
    printf("  this task's 68k half 0x%08lx, forward bit %ld\n\n", (ULONG)half68k, fwdNum);
    check("0a this task's 68k half (Run68K FindTask(NULL))", (half68k != NULL), 1);
    check("0b a signal to it comes back, before any handler",
          half68k ? forwarded(half68k, fwdBit) : 0, fwdBit);
    printf("\n");

    me = (APTR)FindTaskPPC(NULL);
    fillTags(tiA, (APTR)&handlerA, 10, me);
    fillTags(tiB, (APTR)&handlerB, 0, me);

    if (!(xlockA = SetExcHandler(tiA)))
    {
        printf("\n  SetExcHandler failed for the first handler -- the library "
               "refused LOCAL|SMALLCONTEXT on EXCF_SC\n\nFAIL\n");
        return 20;
    }
    if (!(xlockB = SetExcHandler(tiB)))
    {
        RemExcHandler(xlockA);
        printf("\n  SetExcHandler failed for the second handler\n\nFAIL\n");
        return 20;
    }
    printf("  two LOCAL|SMALLCONTEXT handlers on EXCF_SC, pri 10 and 0\n\n");

    ret = do_sc(R3_IN, R4_IN);

    RemExcHandler(xlockB);
    RemExcHandler(xlockA);

    check("1  first handler entered exactly once", g_hits[0], 1);
    check("2  second handler entered exactly once", g_hits[1], 1);
    check("3  xco_ExcID (XCONTEXT +0)", g_excid[0], EXCF_SC);
    check("4  first sees the sc's r3 (XCONTEXT +4)", g_r3[0], R3_IN);
    check("5  second sees the first's write", g_r3[1], R3_MID);
    check("6  second's write reaches GPR[3]", ret, R3_OUT);

    {
        ULONG bad = 0;
        for (i = 0; i < words; i++)
        {
            if (code[i] != snapshot[i])
            {
                printf("     do_sc+%-3lu changed:                        "
                       "got 0x%08lx want 0x%08lx\n",
                       i * 4, code[i], snapshot[i]);
                bad++;
            }
        }
        fails += bad;
        printf("  %-46s %2lu of %lu words differ      %s\n",
               "7  do_sc's instructions unchanged", bad, words,
               bad ? "FAIL" : "ok");
    }

    check("8  after the handlers, a signal to it comes back",
          half68k ? forwarded(half68k, fwdBit) : 0, fwdBit);
    FreeSignalPPC(fwdNum);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
