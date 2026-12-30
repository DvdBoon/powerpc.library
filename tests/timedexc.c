/*
 * timedexc.c -- EXCATTR_TIMEDREMOVAL.
 */

#include <stdio.h>

#pragma pack(push,2)
#include <exec/types.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#define T_EXCF_DEC      (1UL << 9)
#define T_EXCATTR_TIME  (EXCATTR_TAGS + 7)

/*
 * SPAN is in timebase ticks. The timebase runs at the bus clock over 4 -- tens
 * of MHz on any WarpOS board -- so this is a few tens of milliseconds: long
 * enough for many decrementer exceptions, short enough that the test is quick.
 * HEADROOM keeps deadline_lo from wrapping past deadline_hi.
 */
#define SPAN        2000000UL
#define HEADROOM    (SPAN * 8)

ASMFUNC0(ULONG, getTBU, "\tmftbu\tr3")
ASMFUNC0(ULONG, getTBL, "\tmftbl\tr3")
ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

/* The deadline the library reads. Two words, [high, low]. */
static volatile ULONG deadline[2];

static volatile ULONG g_calls;
static volatile ULONG g_firstTBL;

ULONG handler(struct EXCContext* ctx)
{
    if (!g_calls)
    {
        g_firstTBL = getTBL();
    }
    g_calls++;
    return EXCRETURN_NORMAL;
}

static void readTB(ULONG* hi, ULONG* lo)
{
    ULONG h1, l, h2;

    do
    {
        h1 = getTBU();
        l  = getTBL();
        h2 = getTBU();
    } while (h1 != h2);

    *hi = h1;
    *lo = l;
}

/* Spin until the timebase low word has advanced `ticks` past `from`. */
static void spinTo(ULONG from, ULONG ticks)
{
    while ((getTBL() - from) < ticks)
    {
        ;
    }
}

static int fails;

static void check(const char* what, ULONG got, ULONG want, const char* rel)
{
    int ok;

    if (rel[0] == '=')
    {
        ok = (got == want);
    }
    else if (rel[0] == '>')
    {
        ok = (got >= want);
    }
    else
    {
        ok = (got < want);
    }

    if (!ok)
    {
        fails++;
    }
    printf("  %-46s got %-10lu %s %-10lu  %s\n",
           what, got, rel, want, ok ? "ok" : "FAIL");
}

/*
 * Park the deadline inside the current high-word period, with room for the
 * whole test, so the original's high-word quirk is never exercised.
 */
static ULONG armAt(ULONG offset)
{
    ULONG hi, lo;

    for (;;)
    {
        readTB(&hi, &lo);
        if (lo < (0xFFFFFFFFUL - HEADROOM))
        {
            break;
        }
    }

    deadline[0] = hi;
    deadline[1] = lo + offset;
    return lo;
}

int main(void)
{
    struct TagItem ti[7];
    APTR  xlock;
    ULONG start;

    printf("timedexc -- powerpc.library EXCATTR_TIMEDREMOVAL\n\n");

    start = armAt(SPAN);
    printf("  timebase now %lu, deadline %lu (+%lu ticks)\n\n",
           start, deadline[1], SPAN);

    ti[0].ti_Tag  = EXCATTR_CODE;
    ti[0].ti_Data = (ULONG)&handler;
    ti[1].ti_Tag  = EXCATTR_DATA;
    ti[1].ti_Data = getR2();
    ti[2].ti_Tag  = EXCATTR_EXCID;
    ti[2].ti_Data = T_EXCF_DEC;
    ti[3].ti_Tag  = EXCATTR_FLAGS;
    ti[3].ti_Data = EXCF_GLOBAL | EXCF_LARGECONTEXT;
    ti[4].ti_Tag  = T_EXCATTR_TIME;
    ti[4].ti_Data = (ULONG)&deadline[0];
    ti[5].ti_Tag  = EXCATTR_PRI;
    ti[5].ti_Data = 0;
    ti[6].ti_Tag  = TAG_END;
    ti[6].ti_Data = 0;

    xlock = SetExcHandler(ti);
    if (!xlock)
    {
        printf("  SetExcHandler failed -- the library refused a GLOBAL|"
               "LARGECONTEXT decrementer handler with EXCATTR_TIMEDREMOVAL\n"
               "\nFAIL\n");
        return 20;
    }

    /*
     * 1. Half way to the deadline, nothing should have been called. This is
     *    the check that fails on an unfixed library: with ed_TimeBasePtr
     *    never read, the handler is called on every tick from registration,
     *    so g_calls here is in the dozens.
     */
    spinTo(start, SPAN / 2);
    check("1  not called before the deadline", g_calls, 1, "<");

    /* 2. Past the deadline, it should have been called. */
    spinTo(start, SPAN * 2);
    check("2  called after the deadline", g_calls, 1, ">");

    /* 3. The first call cannot have been before the deadline. */
    check("3  first call at or after the deadline",
          g_firstTBL - start, SPAN, ">");

    printf("    fired %lu tick(s) after the deadline\n",
           (g_firstTBL - start) - SPAN);
    check("3b late by less than a tenth of a slice",
          (g_firstTBL - start) - SPAN, 50000UL, "<");

    /*
     * 4. Re-arming defers it again. This separates "the deadline works" from
     *    "the handler happened to be called once": the cache now equals the
     *    old deadline, so writing a new one must silence it afresh.
     */
    g_calls = 0;
    start = armAt(SPAN);
    spinTo(start, SPAN / 2);
    check("4  re-arming defers it again", g_calls, 1, "<");

    /* 5. And it does fire on the new deadline too. */
    spinTo(start, SPAN * 2);
    check("5  called after the new deadline", g_calls, 1, ">");

    /* 6. Removed means removed. */
    RemExcHandler(xlock);
    g_calls = 0;
    start = armAt(SPAN);
    spinTo(start, SPAN * 2);
    check("6  silent after RemExcHandler", g_calls, 1, "<");

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
