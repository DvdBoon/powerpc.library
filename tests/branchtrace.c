/*
 * branchtrace.c -- SetHardware's HW_BRANCHTRACEOFF clears the branch-trace bit.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define MSR_BE      0x200UL     /* lib/constants.h PSL_BE */
#define MSR_SE      0x400UL     /* lib/constants.h PSL_SE */

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")
ASMFUNC0(ULONG, getMSR, "\tmfmsr\tr3")
ASMFUNC1(void, setMSR, ULONG, "\tmtmsr\tr3\n\tisync")

static volatile ULONG g_traces;

SMALLHANDLER(traceHandler);
extern ULONG traceHandler(struct XContext* xc);
ULONG traceHandler_c(struct XContext* xc)
{
    g_traces++;
    return EXCRETURN_NORMAL;
}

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

/* the live MSR, read in supervisor mode */
static ULONG readMSR(void)
{
    ULONG key = Super();
    ULONG v   = getMSR();

    User(key);
    return v;
}

/* the same, and MSR[BE] cleared by hand: the cleanup for a library that left it on */
static void clearBE(void)
{
    ULONG key = Super();

    setMSR(getMSR() & ~MSR_BE);
    User(key);
}

/* a loop of taken branches the compiler cannot remove: one per iteration, at least */
static void branches(ULONG n)
{
    volatile ULONG i;

    for (i = 0; i < n; i++)
    {
    }
}

int main(void)
{
    struct TagItem ti[7];
    APTR           me = (APTR)FindTaskPPC(NULL);
    APTR           xlock;
    ULONG          msr0, msr1, msr2, ret1, ret2, a0, a1, b0, b1, stale;

    printf("branchtrace -- HW_BRANCHTRACEOFF clears the branch-trace bit (E3)\n\n");
    printf("  (a library without E3 fails checks 5 and 6)\n\n");
    fflush(stdout);

    ti[0].ti_Tag  = EXCATTR_CODE;
    ti[0].ti_Data = (ULONG)&traceHandler;
    ti[1].ti_Tag  = EXCATTR_DATA;
    ti[1].ti_Data = getR2();
    ti[2].ti_Tag  = EXCATTR_TASK;
    ti[2].ti_Data = (ULONG)me;
    ti[3].ti_Tag  = EXCATTR_EXCID;
    ti[3].ti_Data = EXCF_TRACE;
    ti[4].ti_Tag  = EXCATTR_FLAGS;
    ti[4].ti_Data = EXCF_LOCAL | EXCF_SMALLCONTEXT;
    ti[5].ti_Tag  = EXCATTR_PRI;
    ti[5].ti_Data = 0;
    ti[6].ti_Tag  = TAG_END;
    ti[6].ti_Data = 0;

    xlock = SetExcHandler(ti);
    check("1 SetExcHandler, EXCF_TRACE: a handle", (xlock != NULL), 1);
    if (!xlock)
    {
        printf("\nFAIL\n");
        return 20;
    }

    msr0 = readMSR();

    /* no printf, and no library call but Super, User and SetHardware, until BE is off again */
    ret1 = SetHardware(HW_BRANCHTRACEON, NULL);
    msr1 = readMSR();
    a0   = g_traces;
    branches(20);
    a1   = g_traces;

    ret2 = SetHardware(HW_BRANCHTRACEOFF, NULL);
    b0   = g_traces;
    branches(1000);
    b1   = g_traces;
    msr2 = readMSR();

    stale = msr2 & MSR_BE;
    if (stale)
    {
        clearBE();
    }

    check("2 MSR[BE] and MSR[SE] are clear before", msr0 & (MSR_BE | MSR_SE), 0);
    check("3a HW_BRANCHTRACEON returns HW_AVAILABLE", ret1, (ULONG)HW_AVAILABLE);
    check("3b ... and MSR[BE] is set", msr1 & MSR_BE, MSR_BE);
    printf("  (20 loop iterations with the branch trace on raised %lu trace exceptions)\n", a1 - a0);
    check("4 ... and the loop raised trace exceptions", (a1 - a0) > 0, 1);
    check("5a HW_BRANCHTRACEOFF returns HW_AVAILABLE", ret2, (ULONG)HW_AVAILABLE);
    check("5b ... and MSR[BE] is clear", msr2 & MSR_BE, 0);
    printf("  (1000 loop iterations after it raised %lu trace exceptions)\n", b1 - b0);
    check("6 ... and the loop raised no trace exception", b1 - b0, 0);
    check("7 MSR[SE] was never set by the pair", (msr1 | msr2) & MSR_SE, 0);

    RemExcHandler(xlock);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
