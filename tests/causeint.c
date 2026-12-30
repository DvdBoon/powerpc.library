/*
 * causeint.c -- CauseInterrupt runs the EXCF_INTERRUPT handlers, once per call, before it returns.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <devices/timer.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define CALLS       20

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static volatile ULONG g_hits;
static volatile ULONG g_excId;

SMALLHANDLER(handler);
extern ULONG handler(struct XContext* xc);
ULONG handler_c(struct XContext* xc)
{
    g_hits++;
    g_excId = xc->xco_ExcID;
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

static ULONG msNow(void)
{
    struct timeval t;

    GetSysTimePPC(&t);
    return t.tv_secs * 1000UL + t.tv_micro / 1000UL;
}

int main(void)
{
    struct TagItem ti[7];
    APTR           me = (APTR)FindTaskPPC(NULL);
    APTR           xlock;
    ULONG          before, differ = 0, t0, t1;
    LONG           i;

    printf("causeint -- CauseInterrupt runs the EXCF_INTERRUPT handlers (E5)\n\n");
    printf("  (a library without E5 fails checks 2-5: the handler is never run)\n\n");
    fflush(stdout);

    ti[0].ti_Tag  = EXCATTR_CODE;
    ti[0].ti_Data = (ULONG)&handler;
    ti[1].ti_Tag  = EXCATTR_DATA;
    ti[1].ti_Data = getR2();
    ti[2].ti_Tag  = EXCATTR_TASK;
    ti[2].ti_Data = (ULONG)me;
    ti[3].ti_Tag  = EXCATTR_EXCID;
    ti[3].ti_Data = EXCF_INTERRUPT;
    ti[4].ti_Tag  = EXCATTR_FLAGS;
    ti[4].ti_Data = EXCF_LOCAL | EXCF_SMALLCONTEXT;
    ti[5].ti_Tag  = EXCATTR_PRI;
    ti[5].ti_Data = 0;
    ti[6].ti_Tag  = TAG_END;
    ti[6].ti_Data = 0;

    xlock = SetExcHandler(ti);
    check("1 SetExcHandler, EXCF_INTERRUPT: a handle", (xlock != NULL), 1);
    if (!xlock)
    {
        printf("\nFAIL\n");
        return 20;
    }

    CauseInterrupt();
    check("2 the first CauseInterrupt ran the handler once", g_hits, 1);
    check("3 ... with the exception ID EXCF_INTERRUPT", g_excId, EXCF_INTERRUPT);

    t0 = msNow();
    for (i = 0; i < CALLS; i++)
    {
        before = g_hits;
        CauseInterrupt();
        if (g_hits != (before + 1))
        {
            differ++;
        }
    }
    t1 = msNow();
    printf("  (%d calls took %lu ms)\n", CALLS, t1 - t0);
    check("4 each of 20 more calls ran it once: how many differ", differ, 0);
    check("5 the handler ran 21 times in all", g_hits, 1 + CALLS);

    RemExcHandler(xlock);
    before = g_hits;
    CauseInterrupt();
    check("6 after RemExcHandler one more call runs it no more", g_hits, before);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
