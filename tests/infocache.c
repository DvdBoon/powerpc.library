/*
 * infocache.c -- GetInfo answers the state of the caches and of the L2 that it finds at the call, and answers the three L2 tags as 17.13b does.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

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
#ifndef CACHE_L2CACHEON
#define CACHE_L2CACHEON     12
#endif
#ifndef CACHE_L2CACHEOFF
#define CACHE_L2CACHEOFF    13
#endif
#ifndef CACHE_L2WTON
#define CACHE_L2WTON        14
#endif
#ifndef CACHE_L2WTOFF
#define CACHE_L2WTOFF       15
#endif

#define ROUNDS              10
#define UNSET               0xDEADBEEFUL

static int fails;

static ULONG ra[ROUNDS], rb[ROUNDS];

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

/* how many of the ROUNDS answers in v are not want */
static ULONG notEqual(const ULONG* v, ULONG want)
{
    ULONG r, n = 0;

    for (r = 0; r < ROUNDS; r++)
    {
        if (v[r] != want)
        {
            n++;
        }
    }
    return n;
}

int main(void)
{
    ULONG d0, i0, st0, wt0, sz0, r;
    ULONG offState, offSize, wtOn = UNSET, wtOff = UNSET, onState, onSize, pvrHi;
    int   doWT, is745x;
    volatile ULONG* line;

    printf("infocache -- GetInfo reads the state at the call, and answers the L2 tags as 17.13b (C7)\n\n");

    d0 = getInfo1(GETINFO_DCACHE);
    i0 = getInfo1(GETINFO_ICACHE);
    printf("  at the start: data cache 0x%lx, instruction cache 0x%lx"
           " (1 on, 2 on and locked, 4 off, 8 off and locked)\n", d0, i0);
    if ((d0 != CACHEF_ON_UNLOCKED) || (i0 != CACHEF_ON_UNLOCKED))
    {
        printf("  harness: this program starts from both L1 caches on and unlocked, and they are not\n\n"
               "INCONCLUSIVE\n");
        return 5;
    }

    /* C1: the data cache, locked on a range and unlocked */
    line = (volatile ULONG*)AllocVecPPC(32, MEMF_PUBLIC | MEMF_CLEAR, 32);
    if (!line)
    {
        printf("  harness: AllocVecPPC(32) failed\n\nINCONCLUSIVE\n");
        return 5;
    }
    printf("\n  C1: the data cache, %d rounds of DCACHELOCK, GetInfo, DCACHEUNLOCK, GetInfo\n", ROUNDS);
    fflush(stdout);
    for (r = 0; r < ROUNDS; r++)
    {
        SetCache(CACHE_DCACHELOCK, (APTR)line, 32);
        ra[r] = getInfo1(GETINFO_DCACHE);
        SetCache(CACHE_DCACHEUNLOCK, NULL, 0);
        rb[r] = getInfo1(GETINFO_DCACHE);
    }
    FreeVecPPC((APTR)line);
    printf("  (round 1: 0x%lx after the lock, 0x%lx after the unlock)\n", ra[0], rb[0]);
    check("C1a rounds in which GetInfo missed the lock", notEqual(ra, CACHEF_ON_LOCKED), 0);
    check("C1b rounds in which GetInfo missed the unlock", notEqual(rb, CACHEF_ON_UNLOCKED), 0);

    /* C2: the instruction cache, locked and unlocked */
    printf("\n  C2: the instruction cache, %d rounds of ICACHELOCK, GetInfo, ICACHEUNLOCK, GetInfo\n", ROUNDS);
    fflush(stdout);
    for (r = 0; r < ROUNDS; r++)
    {
        SetCache(CACHE_ICACHELOCK, NULL, 0);
        ra[r] = getInfo1(GETINFO_ICACHE);
        SetCache(CACHE_ICACHEUNLOCK, NULL, 0);
        rb[r] = getInfo1(GETINFO_ICACHE);
    }
    printf("  (round 1: 0x%lx after the lock, 0x%lx after the unlock)\n", ra[0], rb[0]);
    check("C2a rounds in which GetInfo missed the lock", notEqual(ra, CACHEF_ON_LOCKED), 0);
    check("C2b rounds in which GetInfo missed the unlock", notEqual(rb, CACHEF_ON_UNLOCKED), 0);

    /* C3: the L2 tags, as they stand */
    st0 = getInfo1(GETINFO_L2STATE);
    wt0 = getInfo1(GETINFO_L2WT);
    sz0 = getInfo1(GETINFO_L2SIZE);
    printf("\n  C3: the L2 tags at the start: state 0x%lx, write-through 0x%lx, size 0x%lx\n", st0, wt0, sz0);
    check("C3a the state tag answers 0 or 1 (1 when the L2 is on)", (ULONG)((st0 == 0) || (st0 == 1)), 1);
    check("C3b the write-through tag is answered: 0 or 1", (ULONG)((wt0 == 0) || (wt0 == 1)), 1);

    /* C4 and C5: the L2 off and on */
    if ((sz0 == 0) || (st0 == 0))
    {
        printf("\n  C4, C5 skipped: %s\n",
               (sz0 == 0) ? "this card has no L2" : "the L2 is off at the start");
    }
    else
    {
        pvrHi = getInfo1(GETINFO_PVR) >> 16;
        is745x = ((pvrHi >= 0x8000) && (pvrHi <= 0x8004)) ? 1 : 0;
        doWT = ((wt0 == 0) && !is745x) ? 1 : 0;
        printf("\n  C4: L2CACHEOFF%s, L2CACHEON (the L2 is flushed before it goes off) ...\n",
               doWT ? ", L2WTON, L2WTOFF" : "");
        if (is745x)
        {
            printf("  (C5 skipped: a 745x, PVR upper half 0x%04lx, has no write-through bit in L2CR; tests/cpu745x\n"
                   "  checks that L2WTON leaves it alone)\n", pvrHi);
        }
        else if (!doWT)
        {
            printf("  (C5 skipped: the write-through tag read 0x%lx at the start, and this program changes the\n"
                   "  write-through bit only of an L2 that it knows to be in copy-back mode)\n", wt0);
        }
        fflush(stdout);

        SetCache(CACHE_L2CACHEOFF, NULL, 0);
        offState = getInfo1(GETINFO_L2STATE);
        offSize  = getInfo1(GETINFO_L2SIZE);
        if (doWT)
        {
            SetCache(CACHE_L2WTON, NULL, 0);
            wtOn = getInfo1(GETINFO_L2WT);
            SetCache(CACHE_L2WTOFF, NULL, 0);
            wtOff = getInfo1(GETINFO_L2WT);
        }
        SetCache(CACHE_L2CACHEON, NULL, 0);
        onState = getInfo1(GETINFO_L2STATE);
        onSize  = getInfo1(GETINFO_L2SIZE);

        check("C4a the state tag with the L2 off", offState, 0);
        check("C4b the size tag with the L2 off", offSize, 0);
        check("C4c the state tag with the L2 on again", onState, 1);
        check("C4d the size tag with the L2 on again", onSize, sz0);
        if (doWT)
        {
            check("C5a the write-through tag after L2WTON (L2 off)", wtOn, 1);
            check("C5b the write-through tag after L2WTOFF (L2 off)", wtOff, 0);
        }
    }

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
