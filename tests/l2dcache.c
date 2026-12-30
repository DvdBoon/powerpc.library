/*
 * l2dcache.c -- SetCache(DCACHEOFF) switches an enabled L2 off together with the data cache, and DCACHEON switches it on again.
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

#define UNSET               0xDEADBEEFUL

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

int main(void)
{
    ULONG d0, st0, sz0;
    ULONG d1a, d1b, d1c, d2a, d2b, d2c, d3, d4, d5a, d5b;
    ULONG pvr, pvrHi, isC10, want1b, want1c, want5a;
    const char* rule;

    printf("l2dcache -- DCACHEOFF switches an enabled L2 off, DCACHEON switches it on again (C10)\n\n");

    pvr   = getInfo1(GETINFO_PVR);
    pvrHi = pvr >> 16;
    isC10 = ((pvrHi == 0x000CUL) || (pvrHi == 0x800CUL));
    if (isC10)
    {
        rule   = "a 7400 or a 7410: C10 and C12 apply";
        want1b = 0;
        want5a = 0;
    }
    else
    {
        rule   = "not a 7400 or a 7410: the L2 is left as it is, as 17.13b (C14)";
        want1b = 1;
        want5a = 1;
    }
    printf("  PVR 0x%08lx, %s\n", pvr, rule);

    d0  = getInfo1(GETINFO_DCACHE);
    st0 = getInfo1(GETINFO_L2STATE);
    sz0 = getInfo1(GETINFO_L2SIZE);
    printf("  at the start: data cache 0x%lx (1 on, 2 on and locked, 4 off, 8 off and locked), L2 state 0x%lx, L2 size 0x%lx\n",
           d0, st0, sz0);
    if ((d0 != CACHEF_ON_UNLOCKED) || (st0 != 1) || (sz0 == 0))
    {
        printf("  harness: this program starts from the data cache on and unlocked and an L2 that is on, and %s\n\n"
               "INCONCLUSIVE\n",
               (sz0 == 0) ? "this card has no L2" :
               (st0 != 1) ? "the L2 is off" : "the data cache is not on and unlocked");
        return 5;
    }
    want1c = 0;
    if (!(isC10))
    {
        want1c = sz0;
    }

    /* D1 and D2: the data cache off and on; the answers are kept, and printed after the cache is on again */
    printf("\n  D1, D2: DCACHEOFF, GetInfo (data cache, L2 state, L2 size), DCACHEON, GetInfo (the same three) ...\n");
    fflush(stdout);

    SetCache(CACHE_DCACHEOFF, NULL, 0);
    d1a = getInfo1(GETINFO_DCACHE);
    d1b = getInfo1(GETINFO_L2STATE);
    d1c = getInfo1(GETINFO_L2SIZE);
    SetCache(CACHE_DCACHEON, NULL, 0);
    d2a = getInfo1(GETINFO_DCACHE);
    d2b = getInfo1(GETINFO_L2STATE);
    d2c = getInfo1(GETINFO_L2SIZE);

    check("D1a data cache tag with the data cache off", d1a, CACHEF_OFF_UNLOCKED);
    check("D1b L2 state tag with the data cache off", d1b, want1b);
    check("D1c L2 size tag with the data cache off", d1c, want1c);
    check("D2a data cache tag with the data cache on again", d2a, CACHEF_ON_UNLOCKED);
    check("D2b L2 state tag with the data cache on again", d2b, 1);
    check("D2c L2 size tag with the data cache on again", d2c, sz0);

    /* D3: an L2 that was off stays off */
    printf("\n  D3: L2CACHEOFF, DCACHEOFF, DCACHEON: the L2 must stay off ...\n");
    fflush(stdout);
    SetCache(CACHE_L2CACHEOFF, NULL, 0);
    SetCache(CACHE_DCACHEOFF, NULL, 0);
    SetCache(CACHE_DCACHEON, NULL, 0);
    d3 = getInfo1(GETINFO_L2STATE);
    check("D3 L2 state tag after L2CACHEOFF, DCACHEOFF, DCACHEON", d3, 0);

    /* D4: an explicit L2CACHEOFF while the data cache is off cancels the switch-on at DCACHEON */
    printf("\n  D4: L2CACHEON, then DCACHEOFF, L2CACHEOFF, DCACHEON: the L2 must stay off ...\n");
    fflush(stdout);
    SetCache(CACHE_L2CACHEON, NULL, 0);
    SetCache(CACHE_DCACHEOFF, NULL, 0);
    SetCache(CACHE_L2CACHEOFF, NULL, 0);
    SetCache(CACHE_DCACHEON, NULL, 0);
    d4 = getInfo1(GETINFO_L2STATE);
    check("D4 L2 state tag after DCACHEOFF, L2CACHEOFF, DCACHEON", d4, 0);

    /* D5: an L2CACHEON while the data cache is off must leave the L2 off; DCACHEON then switches it on (C12) */
    printf("\n  D5: L2CACHEOFF, DCACHEOFF, L2CACHEON, GetInfo, DCACHEON, GetInfo: the L2 stays off until the data cache is on ...\n");
    fflush(stdout);
    SetCache(CACHE_L2CACHEOFF, NULL, 0);
    SetCache(CACHE_DCACHEOFF, NULL, 0);
    SetCache(CACHE_L2CACHEON, NULL, 0);
    d5a = getInfo1(GETINFO_L2STATE);
    SetCache(CACHE_DCACHEON, NULL, 0);
    d5b = getInfo1(GETINFO_L2STATE);
    check("D5a L2 state tag after L2CACHEON with the data cache off", d5a, want5a);
    check("D5b L2 state tag after DCACHEON", d5b, 1);

    /* as found: the L2 on, the data cache on */
    SetCache(CACHE_L2CACHEON, NULL, 0);
    printf("\n  the L2 is switched on again: state 0x%lx, size 0x%lx; data cache 0x%lx\n",
           getInfo1(GETINFO_L2STATE), getInfo1(GETINFO_L2SIZE), getInfo1(GETINFO_DCACHE));

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
