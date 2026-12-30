/*
 * excnobit.c -- SetExcHandler with an exception ID that names no kind the library handles, and RemExcHandler on the handle it returns.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <devices/timer.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#ifndef EXCF_ALTIVECUNAV
#define EXCF_ALTIVECUNAV    (1L<<10)
#endif

#define R3_IN       0x45584301UL     /* 'EXC',1, as tests/exccalls    */
#define R4_IN       0x45584302UL
#define R3_OUT      0x4F555432UL     /* 'OUT2': the handler's answer  */

/* this task's own sc: r3 and r4 in, r3 back as the handler left xco_R3 */
ASMFUNC2(ULONG, doSc, ULONG, ULONG, "\tsc")

/*
 * A SMALLCONTEXT handler is entered with r2 = EXCATTR_DATA and r3 = the
 * XContext. Passing our own TOC as EXCATTR_DATA lets an ordinary C function
 * be the handler and still reach its globals.
 */
ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static volatile ULONG g_hits;

ULONG handler(struct XContext* xc)
{
    g_hits++;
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
    printf("  %-56s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
}

static ULONG msNow(void)
{
    struct timeval t;

    GetSysTimePPC(&t);
    return t.tv_secs * 1000UL + t.tv_micro / 1000UL;
}

static void fillTags(struct TagItem* ti, APTR task, ULONG excId)
{
    ti[0].ti_Tag  = EXCATTR_CODE;
    ti[0].ti_Data = (ULONG)&handler;
    ti[1].ti_Tag  = EXCATTR_DATA;
    ti[1].ti_Data = getR2();
    ti[2].ti_Tag  = EXCATTR_TASK;
    ti[2].ti_Data = (ULONG)task;
    ti[3].ti_Tag  = EXCATTR_EXCID;
    ti[3].ti_Data = excId;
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
    APTR           me = (APTR)FindTaskPPC(NULL);
    APTR           xlock;
    ULONG          t0, t1;
    ULONG          ret = 0;

    printf("excnobit -- SetExcHandler with no exception kind it handles (E2)\n\n");
    printf("  (a library without E2 kills this test at check 1)\n\n");

    /* 1-3: EXCF_ALTIVECUNAV alone */
    fillTags(ti, me, EXCF_ALTIVECUNAV);
    printf("  SetExcHandler, EXCF_ALTIVECUNAV alone\n");
    fflush(stdout);
    t0    = msNow();
    xlock = SetExcHandler(ti);
    t1    = msNow();
    check("1 EXCF_ALTIVECUNAV alone: a handle", (xlock != NULL), 1);
    printf("  (it returned after %lu ms)\n", t1 - t0);
    check("2 ... in under 0.5 s", ((t1 - t0) < 500), 1);
    if (xlock)
    {
        printf("  RemExcHandler on it\n");
        fflush(stdout);
        RemExcHandler(xlock);
    }
    check("3 RemExcHandler on it returned", (xlock != NULL), 1);

    /* 4-6: an EXCB_ number used as a mask: 3 is bits 0 and 1, neither handled */
    fillTags(ti, me, EXCB_DACCESS);
    printf("\n  SetExcHandler, EXCB_DACCESS (3) used as a mask\n");
    fflush(stdout);
    t0    = msNow();
    xlock = SetExcHandler(ti);
    t1    = msNow();
    check("4 EXCB_DACCESS (3) as a mask: a handle", (xlock != NULL), 1);
    printf("  (it returned after %lu ms)\n", t1 - t0);
    check("5 ... in under 0.5 s", ((t1 - t0) < 500), 1);
    if (xlock)
    {
        printf("  RemExcHandler on it\n");
        fflush(stdout);
        RemExcHandler(xlock);
    }
    check("6 RemExcHandler on it returned", (xlock != NULL), 1);

    /* 7-10: a normal handler still installs, works and is removed */
    fillTags(ti, me, EXCF_SC);
    printf("\n  SetExcHandler, EXCF_SC\n");
    fflush(stdout);
    xlock = SetExcHandler(ti);
    check("7 a normal handler, EXCF_SC: a handle", (xlock != NULL), 1);
    if (xlock)
    {
        printf("  sc into the handler, then RemExcHandler\n");
        fflush(stdout);
        ret = doSc(R3_IN, R4_IN);
        RemExcHandler(xlock);
    }
    check("8 this task's sc reached it, exactly once", g_hits, 1);
    check("9 ... and returned the handler's r3", ret, R3_OUT);
    check("10 RemExcHandler on it returned", (xlock != NULL), 1);

    /* 11: an ID of 0 is still refused */
    fillTags(ti, me, 0);
    xlock = SetExcHandler(ti);
    check("11 an ID of 0: NULL, as before", (ULONG)xlock, 0);
    if (xlock)
    {
        RemExcHandler(xlock);
    }

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
