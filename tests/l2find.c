/*
 * l2find.c -- the size of the L2 that the library reports is the size the SRAM really is.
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

#define UNSET               0xDEADBEEFUL
#define SCRATCH_BYTES       0x210000UL

/* offsets in the library base, from lib/libstructs.h (as tests/l2ratio.c reads them) */
#define OFFS_PPCMEMBASE     0x60            /* pp_PPCMemBase: the PPC's memory is mapped at this + its physical address */
#define OFFSET_SYSMEM       0x400000UL      /* lib/constants.h: system memory starts at this physical address */

extern ULONG findL2(ULONG scratch, ULONG allow2M);

static int fails;

static ULONG baseWord(ULONG off)
{
    return *(volatile ULONG*)((ULONG)PowerPCBase + off);
}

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
    ULONG pvr, pvrHi, d0, st0, sz0, mask, found, key, ok2m, ok1m, ok512, ok256, consistent;
    ULONG scratch, memBase, physical;
    APTR  block;

    printf("l2find -- the L2's size found by function, and compared with the size the library reports (S8)\n\n");

    pvr = getInfo1(GETINFO_PVR);
    d0  = getInfo1(GETINFO_DCACHE);
    st0 = getInfo1(GETINFO_L2STATE);
    sz0 = getInfo1(GETINFO_L2SIZE);
    pvrHi = pvr >> 16;
    printf("  PVR 0x%08lx, data cache 0x%lx, L2 state 0x%lx, L2 size according to the library 0x%lx (%lu KB)\n",
           pvr, d0, st0, sz0, sz0 / 1024);
    if (((pvrHi != 0x000C) && (pvrHi != 0x800C)) || (d0 != CACHEF_ON_UNLOCKED) || (st0 != 1) || (sz0 == 0))
    {
        printf("  harness: this program runs on a 7400 or a 7410 with the data cache on and unlocked and an L2 that is on, and %s\n\n"
               "INCONCLUSIVE\n",
               ((pvrHi != 0x000C) && (pvrHi != 0x800C)) ? "this CPU is not one (an L2 on the chip, or an e300 card, is not probed)" :
               (sz0 == 0) ? "this card has no L2" :
               (st0 != 1) ? "the L2 is off" : "the data cache is not on and unlocked");
        return 5;
    }

    block = AllocVecPPC(SCRATCH_BYTES + 32, MEMF_PUBLIC | MEMF_CLEAR, 32);
    if (!block)
    {
        printf("  harness: AllocVecPPC(0x%lx) failed\n\nINCONCLUSIVE\n", SCRATCH_BYTES + 32);
        return 5;
    }
    scratch = ((ULONG)block + 31UL) & ~31UL;

    memBase  = baseWord(OFFS_PPCMEMBASE);
    physical = scratch - memBase;
    printf("  the block: effective address 0x%08lx, memory base 0x%08lx, physical address 0x%08lx\n", scratch, memBase, physical);
    if ((scratch < (memBase + OFFSET_SYSMEM)) || ((physical & 0xFFFFFFFFUL) < OFFSET_SYSMEM))
    {
        printf("  harness: the block is not in the system memory that is mapped at the memory base plus the physical address\n\n"
               "INCONCLUSIVE\n");
        FreeVecPPC(block);
        return 5;
    }

    printf("\n  the data check at 2 MB, 1 MB, 512 KB and 256 KB, in supervisor mode with interrupts off and address translation off ...\n");
    fflush(stdout);

    SetCache(CACHE_DCACHEFLUSH, NULL, 0);
    key  = Super();
    mask = findL2(physical, 1);
    User(key);
    FreeVecPPC(block);

    ok2m  = (mask >> 3) & 1;
    ok1m  = (mask >> 2) & 1;
    ok512 = (mask >> 1) & 1;
    ok256 = mask & 1;
    printf("  2 MB %s, 1 MB %s, 512 KB %s, 256 KB %s\n", ok2m ? "reads back clean" : "BAD",
           ok1m ? "reads back clean" : "BAD", ok512 ? "reads back clean" : "BAD", ok256 ? "reads back clean" : "BAD");

    found = ok2m ? 0x200000UL : ok1m ? 0x100000UL : ok512 ? 0x80000UL : ok256 ? 0x40000UL : 0;
    printf("  the largest size that reads back clean: %lu KB; the library reports %lu KB\n\n", found / 1024, sz0 / 1024);

    /* every size below the largest clean one is clean as well */
    consistent = ok2m ? (ok1m && ok512 && ok256) : ok1m ? (ok512 && ok256) : ok512 ? ok256 : 1;
    check("S1 the sizes that read back clean are consistent (1 yes, 0 no)", consistent, 1);
    check("S2 the size found against the size GetInfo reports", found, sz0);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
