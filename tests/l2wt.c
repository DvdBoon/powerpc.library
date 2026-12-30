/*
 * l2wt.c -- SetCache(L2WTON) on an enabled L2 sets the write-through bit in the manual's order: the flush with the L2, L2E clear, L2WT set, the invalidate, L2E set.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#ifndef GETINFO_L2STATE
#define GETINFO_L2STATE     0x8010200AUL
#endif
#ifndef GETINFO_L2WT
#define GETINFO_L2WT        0x8010200BUL
#endif
#ifndef GETINFO_L2SIZE
#define GETINFO_L2SIZE      0x8010200CUL
#endif

/* SetCache flags, lib/constants.h */
#ifndef CACHE_L2WTON
#define CACHE_L2WTON        14
#endif
#ifndef CACHE_L2WTOFF
#define CACHE_L2WTOFF       15
#endif

#define UNSET               0xDEADBEEFUL
#define MAXBYTES            (768UL * 1024UL)

ASMFUNC0(ULONG, getTBL, "\tmftbl\tr3")

static int fails;

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-62s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
}

static ULONG getInfo1(ULONG tag)
{
    struct TagItem ti[2];

    ti[0].ti_Tag  = tag;
    ti[0].ti_Data = UNSET;
    ti[1].ti_Tag  = TAG_END;
    ti[1].ti_Data = 0;
    GetInfo(ti);
    return ti[0].ti_Data;
}

static ULONG pattern(ULONG i, ULONG seed)
{
    return (i * 2654435761UL) ^ seed;
}

static void fill(volatile ULONG* buf, ULONG words, ULONG seed)
{
    ULONG i;

    for (i = 0; i < words; i++)
    {
        buf[i] = pattern(i, seed);
    }
}

/* one read of every 32-byte line, in timebase ticks; the sum is returned through *sink so that nothing is dropped */
static ULONG readPass(volatile ULONG* buf, ULONG words, ULONG* sink)
{
    ULONG i, sum = 0, t0, t1;

    t0 = getTBL();
    for (i = 0; i < words; i += 8)
    {
        sum += buf[i];
    }
    t1 = getTBL();
    *sink += sum;
    return t1 - t0;
}

static ULONG wrong(volatile ULONG* buf, ULONG words, ULONG seed)
{
    ULONG i, n = 0;

    for (i = 0; i < words; i++)
    {
        if (buf[i] != pattern(i, seed))
        {
            n++;
        }
    }
    return n;
}

int main(void)
{
    ULONG d0, st0, wt0, sz0, bytes, words, i, sink = 0, pvrHi;
    ULONG warm, t, cold, wtOn, stOn, bad, wtOff;
    volatile ULONG* buf;

    printf("l2wt -- SetCache(L2WTON) on an enabled L2: the flush, L2E clear, L2WT, the invalidate, L2E (C11)\n\n");

    d0  = getInfo1(GETINFO_DCACHE);
    st0 = getInfo1(GETINFO_L2STATE);
    wt0 = getInfo1(GETINFO_L2WT);
    sz0 = getInfo1(GETINFO_L2SIZE);
    printf("  at the start: data cache 0x%lx, L2 state 0x%lx, write-through 0x%lx, L2 size 0x%lx\n", d0, st0, wt0, sz0);
    pvrHi = getInfo1(GETINFO_PVR) >> 16;
    if ((pvrHi >= 0x8000) && (pvrHi <= 0x8004))
    {
        printf("  a 745x (PVR upper half 0x%04lx) has no write-through bit in L2CR (C12 c), so L2WTON leaves the\n"
               "  L2 alone there; tests/cpu745x checks that\n\nINCONCLUSIVE\n", pvrHi);
        return 5;
    }
    if ((d0 != CACHEF_ON_UNLOCKED) || (st0 != 1) || (wt0 != 0) || (sz0 == 0))
    {
        printf("  harness: this program starts from the data cache on and unlocked and an L2 that is on, in copy-back mode, and "
               "%s\n\nINCONCLUSIVE\n",
               (sz0 == 0) ? "this card has no L2" :
               (st0 != 1) ? "the L2 is off" :
               (wt0 != 0) ? "the L2 is already in write-through mode (or the tag is not answered)" :
                            "the data cache is not on and unlocked");
        return 5;
    }

    bytes = sz0 - (sz0 >> 2);
    if (bytes > MAXBYTES)
    {
        bytes = MAXBYTES;
    }
    words = bytes / 4;
    buf   = (volatile ULONG*)AllocVecPPC(bytes, MEMF_PUBLIC | MEMF_CLEAR, 32);
    if (!buf)
    {
        printf("  harness: AllocVecPPC(0x%lx) failed\n\nINCONCLUSIVE\n", bytes);
        return 5;
    }
    printf("  a buffer of %lu KB (3/4 of the L2, at most 768 KB)\n", bytes / 1024);

    /* the warm time: the buffer written, then read three times; the fastest pass */
    fill(buf, words, 0x1111);
    warm = 0xFFFFFFFFUL;
    for (i = 0; i < 3; i++)
    {
        t = readPass(buf, words, &sink);
        if (t < warm)
        {
            warm = t;
        }
    }

    /* the lines modified, the call, the first pass after it */
    fill(buf, words, 0x2222);
    SetCache(CACHE_L2WTON, NULL, 0);
    cold  = readPass(buf, words, &sink);
    wtOn  = getInfo1(GETINFO_L2WT);
    stOn  = getInfo1(GETINFO_L2STATE);
    bad   = wrong(buf, words, 0x2222);

    SetCache(CACHE_L2WTOFF, NULL, 0);
    wtOff = getInfo1(GETINFO_L2WT);
    FreeVecPPC((APTR)buf);

    printf("\n  timebase ticks for one read pass: warm (the buffer in the L2) %lu, the first pass after L2WTON %lu,"
           " ratio %lu.%02lu   (checksum 0x%lx)\n",
           warm, cold, (warm == 0) ? 0UL : cold / warm, (warm == 0) ? 0UL : ((cold % warm) * 100UL) / warm, sink);

    check("W1 write-through tag after L2WTON", wtOn, 1);
    check("W2 L2 state tag after L2WTON: the L2 is on", stOn, 1);
    check("W3 words that are not the pattern written last", bad, 0);
    check("W4 the cold time is at least 1.3 times the warm time (1 yes, 0 no)", (ULONG)((cold * 10UL) >= (warm * 13UL)), 1);
    check("W5 write-through tag after L2WTOFF", wtOff, 0);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
