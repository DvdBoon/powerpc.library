/*
 * proxyfp.c -- the DSI proxy refuses the accesses it cannot emulate: the indexed FP loads and stores, and lmw/stmw, on Amiga memory.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define _LVOAllocMem    -198
#define _LVOFreeMem     -210        /* :80, a1 memoryBlock, d0 byteSize */

#define BLOCK_SIZE      16
#define CTRL0           0x13572468UL
#define CTRL1           0x2468ACE0UL

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

/*
 * THE PROBES. Each runs one instruction on the block at r3, with the index
 * register r4 = 0. r12 and f12 are scratch; r31 is the caller's and is kept
 * in r12 around the multiple-word probes.
 */
ASMFUNC1(ULONG, probeLfsx, APTR, "\tli\tr12,0\n\tli\tr4,0\n\tlfsx\tf12,r3,r4\n\tmr\tr3,r12")
ASMFUNC1(ULONG, probeLfdx, APTR, "\tli\tr12,0\n\tli\tr4,0\n\tlfdx\tf12,r3,r4\n\tmr\tr3,r12")
ASMFUNC1(void, probeStfsx, APTR, "\tlis\tr12,0x5A5A\n\tori\tr12,r12,0x5A5A\n\tli\tr4,0\n\tstfsx\tf12,r3,r4")
ASMFUNC1(void, probeStfdx, APTR, "\tlis\tr12,0x5A5A\n\tori\tr12,r12,0x5A5A\n\tli\tr4,0\n\tstfdx\tf12,r3,r4")
ASMFUNC1(void, probeLmw, APTR,
    "\tmr\tr12,r31\n\tlis\tr31,0x5A5A\n\tori\tr31,r31,0x5A5A\n\tlmw\tr31,0(r3)\n\tmr\tr31,r12")
ASMFUNC1(void, probeStmw, APTR,
    "\tmr\tr12,r31\n\tlis\tr31,0x5A5A\n\tori\tr31,r31,0x5A5A\n\tstmw\tr31,0(r3)\n\tmr\tr31,r12")

static volatile ULONG hits;
static volatile ULONG lastSRR0;
static volatile ULONG lastDAR;

/*
 * The handler, as tests/excframe's: r2 is EXCATTR_DATA, this program's TOC.
 * Exception context: it touches nothing but its own globals.
 */
ULONG handler(struct EXCContext* ctx)
{
    hits++;
    lastSRR0 = ctx->ec_UPC.ec_SRR0;
    lastDAR  = ctx->ec_DAR;
    ctx->ec_UPC.ec_SRR0 += 4;                     /* resume past the probe */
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
    printf("  %-46s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
}

static ULONG run68k(struct PPCArgs* pa, ULONG lvo)
{
    pa->PP_Code           = (APTR)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    pa->PP_Offset         = lvo;
    pa->PP_Regs[PPREG_A6] = (ULONG)pa->PP_Code;
    return Run68K(pa);
}

static void clearArgs(struct PPCArgs* pa)
{
    LONG i;

    for (i = 0; i < (LONG)(sizeof(*pa) / 4); i++)
    {
        ((ULONG*)pa)[i] = 0;
    }
}

/* put the control words back, through the proxy */
static void reset(volatile ULONG* b)
{
    b[0] = CTRL0;
    b[1] = CTRL1;
}

int main(void)
{
    struct PPCArgs pa;
    struct TagItem ti[7];
    volatile ULONG* block;
    APTR   xlock;
    ULONG  h0;
    ULONG  v0;
    ULONG  v1;
    ULONG  r;

    printf("proxyfp -- the DSI proxy refuses what it cannot emulate (K4)\n\n");

    clearArgs(&pa);
    pa.PP_Regs[PPREG_D0] = BLOCK_SIZE;
    pa.PP_Regs[PPREG_D1] = MEMF_PUBLIC | MEMF_CHIP | MEMF_CLEAR;
    if ((run68k(&pa, _LVOAllocMem) != PPERR_SUCCESS) || !(pa.PP_Regs[PPREG_D0]))
    {
        printf("  AllocMem(MEMF_CHIP) through Run68K failed\n\nFAIL\n");
        return 20;
    }
    block = (volatile ULONG*)pa.PP_Regs[PPREG_D0];
    printf("  chip RAM block at 0x%08lx\n\n", (ULONG)block);

    ti[0].ti_Tag  = EXCATTR_CODE;   ti[0].ti_Data = (ULONG)handler;
    ti[1].ti_Tag  = EXCATTR_DATA;   ti[1].ti_Data = getR2();
    ti[2].ti_Tag  = EXCATTR_TASK;   ti[2].ti_Data = (ULONG)FindTaskPPC(NULL);
    ti[3].ti_Tag  = EXCATTR_EXCID;  ti[3].ti_Data = EXCF_DACCESS;
    ti[4].ti_Tag  = EXCATTR_FLAGS;  ti[4].ti_Data = EXCF_LOCAL | EXCF_LARGECONTEXT;
    ti[5].ti_Tag  = EXCATTR_NAME;   ti[5].ti_Data = (ULONG)"proxyfp DACCESS";
    ti[6].ti_Tag  = TAG_DONE;       ti[6].ti_Data = 0;

    if (!(xlock = SetExcHandler(ti)))
    {
        printf("  SetExcHandler failed\n\nFAIL\n");
        fails++;
        goto freeBlock;
    }
    WaitTime(0, 200000);            /* as tests/excframe: handlers go live at a decrementer */

    /* the control: the integer path through the proxy */
    h0 = hits;
    reset(block);
    v0 = block[0];
    v1 = block[1];
    check("0a a store and a load through the proxy agree", (v0 == CTRL0) && (v1 == CTRL1), 1);
    check("0b the proxy served them: no handler call", hits - h0, 0);
    if (hits != h0)
    {
        printf("\n  the handler saw the control's integer accesses: ENV:sonnet/EnMemExc\n"
               "  is set, and every DSI goes to the handlers first. Unset it and run again.\n");
        goto removeHandler;
    }
    printf("\n");

    h0 = hits;
    r  = probeLfsx((APTR)block);
    check("1  lfsx f12 reaches the handler", hits - h0, 1);
    check("   and leaves r12 alone", r, 0);

    h0 = hits;
    r  = probeLfdx((APTR)block);
    check("2  lfdx f12 reaches the handler", hits - h0, 1);
    check("   and leaves r12 alone", r, 0);

    reset(block);
    h0 = hits;
    probeStfsx((APTR)block);
    check("3  stfsx f12 reaches the handler", hits - h0, 1);
    check("   and leaves the block alone", block[0], CTRL0);

    reset(block);
    h0 = hits;
    probeStfdx((APTR)block);
    check("4  stfdx f12 reaches the handler", hits - h0, 1);
    check("   and leaves the block alone", (block[0] == CTRL0) && (block[1] == CTRL1), 1);

    reset(block);
    h0 = hits;
    probeLmw((APTR)block);
    check("5  lmw r31 reaches the handler", hits - h0, 1);
    check("   and leaves the block alone", block[0], CTRL0);

    reset(block);
    h0 = hits;
    probeStmw((APTR)block);
    check("6  stmw r31 reaches the handler", hits - h0, 1);
    check("   and leaves the block alone", block[0], CTRL0);

removeHandler:
    RemExcHandler(xlock);

freeBlock:
    clearArgs(&pa);
    pa.PP_Regs[PPREG_A1] = (ULONG)block;
    pa.PP_Regs[PPREG_D0] = BLOCK_SIZE;
    run68k(&pa, _LVOFreeMem);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
