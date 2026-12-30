/*
 * cpu745x.c -- the 745x set-up on the Harrier and on the MPC107 cards, and SetCache's write-through calls on a 745x.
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

/* this library's own GetInfo tags and SetCache flags: lib/constants.h */
#ifndef GETINFO_L2WT
#define GETINFO_L2WT        0x8010200BUL
#endif
#ifndef GETINFO_L2SIZE
#define GETINFO_L2SIZE      0x8010200CUL
#endif
#ifndef CACHE_L2WTON
#define CACHE_L2WTON        14
#endif
#ifndef CACHE_L2WTOFF
#define CACHE_L2WTOFF       15
#endif

#define UNSET               0xDEADBEEFUL
#define LOOPS               4000000UL

/* the special registers, read in supervisor mode: HID0 1008, HID1 1009, L2CR 1017 */
ASMFUNC0(ULONG, getHID0, "\tmfspr\tr3,1008")
ASMFUNC0(ULONG, getHID1, "\tmfspr\tr3,1009")
ASMFUNC0(ULONG, getL2CR, "\tmfspr\tr3,1017")
ASMFUNC0(ULONG, getTBL, "\tmftbl\tr3")

static int fails;

static void check(const char* what, ULONG got, ULONG want)
{
    const char* s = "FAIL";

    if (got == want)
    {
        s = "ok";
    }
    else
    {
        fails++;
    }
    printf("  %-62s got 0x%08lx want 0x%08lx  %s\n", what, got, want, s);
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

static ULONG readL2CR(void)
{
    ULONG key, v;

    key = Super();
    v   = getL2CR();
    User(key);
    return v;
}

int main(void)
{
    ULONG pvr, pvrHi, key, hid0, hid1, l2cr, tb0, tb1, i, moved, want, size, cpuClk, busClk;
    ULONG tben, l2e, afterOn, wt, afterOff;
    volatile ULONG sink = 0;
    const char* s;

    printf("cpu745x -- the 745x set-up on the Harrier and the MPC107 cards (S12, S6), and L2WTON there (C12 c)\n\n");

    pvr   = getInfo1(GETINFO_PVR);
    pvrHi = pvr >> 16;
    printf("  GetInfo(GETINFO_PVR) 0x%08lx (upper half 0x%04lx)\n", pvr, pvrHi);
    if ((pvrHi < 0x8000) || (pvrHi > 0x8004))
    {
        printf("  not a 745x or 744x (upper half 0x8000 to 0x8004): the 745x set-up does not apply here\n\n"
               "INCONCLUSIVE\n");
        return 5;
    }

    key  = Super();
    hid0 = getHID0();
    hid1 = getHID1();
    l2cr = getL2CR();
    User(key);

    tb0 = getTBL();
    for (i = 0; i < LOOPS; i++)
    {
        sink += i;
    }
    tb1 = getTBL();

    size   = getInfo1(GETINFO_L2SIZE);
    cpuClk = getInfo1(GETINFO_CPUCLOCK);
    busClk = getInfo1(GETINFO_BUSCLOCK);
    printf("  HID0 0x%08lx, HID1 0x%08lx, L2CR 0x%08lx\n", hid0, hid1, l2cr);
    printf("  time base 0x%08lx before a loop of %lu counts, 0x%08lx after\n", tb0, LOOPS, tb1);
    printf("  GetInfo: L2 size 0x%08lx, CPU clock %lu, bus clock %lu\n\n", size, cpuClk, busClk);

    want = 0x40000UL;
    if (pvrHi == 0x8004)
    {
        want = 0x100000UL;
    }
    else if (pvrHi >= 0x8002)
    {
        want = 0x80000UL;
    }
    tben  = (hid0 >> 26) & 1;
    l2e   = (l2cr >> 31) & 1;
    moved = 0;
    if (tb1 != tb0)
    {
        moved = 1;
    }

    check("T1 HID0[TBEN] set (1 yes, 0 no)", tben, 1);
    check("T2 the time base moved during the loop (1 yes, 0 no)", moved, 1);
    check("T3 L2CR[L2E] set (1 yes, 0 no)", l2e, 1);
    check("T4 GetInfo's L2 size against the part's", size, want);

    SetCache(CACHE_L2WTON, NULL, 0);
    afterOn = readL2CR();
    wt      = getInfo1(GETINFO_L2WT);
    SetCache(CACHE_L2WTOFF, NULL, 0);
    afterOff = readL2CR();

    check("W1 L2CR after SetCache(L2WTON) against L2CR before", afterOn, l2cr);
    check("W2 GetInfo's write-through tag after it", wt, 0);
    check("W3 L2CR after SetCache(L2WTOFF) against L2CR before L2WTON", afterOff, l2cr);

    s = "PASS";
    if (fails)
    {
        s = "FAIL";
    }
    printf("\n%s\n", s);
    if (fails)
    {
        return 20;
    }
    return 0;
}
