/*
 * poolfit.c -- pooled requests near the puddle size, and a freed block joining the free space below it.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define _LVOAvailMem    -216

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

/* exec AvailMem(MEMF_ANY) on the 68k side; a6 is passed, as Run68K needs */
static ULONG availMem(void)
{
    struct PPCArgs pa;
    LONG           i;

    for (i = 0; i < (LONG)(sizeof(pa) / 4); i++)
    {
        ((ULONG*)&pa)[i] = 0;
    }
    pa.PP_Code           = (APTR)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    pa.PP_Offset         = _LVOAvailMem;
    pa.PP_Regs[PPREG_D1] = MEMF_ANY;
    pa.PP_Regs[PPREG_A6] = (ULONG)pa.PP_Code;
    if (Run68K(&pa) != PPERR_SUCCESS)
    {
        return 0;
    }
    return pa.PP_Regs[PPREG_D0];
}

int main(void)
{
    APTR   pool;
    UBYTE* blk;
    UBYTE* b[4];
    UBYTE* both;
    ULONG  before, after, i, good;

    printf("poolfit -- requests near the puddle size, and a freed block joining the one below (F4, F7)\n\n");

    /* 1-3: F4 */
    if (!(pool = CreatePoolPPC(MEMF_PUBLIC, 4000, 4000)))
    {
        printf("  CreatePoolPPC(4000, 4000) failed\n\nFAIL\n");
        return 20;
    }
    blk = (UBYTE*)AllocPooledPPC(pool, 4000);
    check("1 a 4000/4000 pool: AllocPooledPPC(pool, 4000) a block", (blk != NULL), 1);
    good = 0;
    if (blk)
    {
        for (i = 0; i < 4000; i++)
        {
            blk[i] = (UBYTE)(i * 7);
        }
        good = 1;
        for (i = 0; i < 4000; i++)
        {
            if (blk[i] != (UBYTE)(i * 7))
            {
                good = 0;
            }
        }
        FreePooledPPC(pool, blk, 4000);
        check("2 ... all 4000 bytes written and read back", good, 1);
    }
    else
    {
        printf("  (2 skipped: no block)\n");
    }

    before = availMem();
    for (i = 0; i < 20; i++)
    {
        if (blk = (UBYTE*)AllocPooledPPC(pool, 4000))
        {
            FreePooledPPC(pool, blk, 4000);
        }
    }
    after = availMem();
    printf("  (free memory %lu before, %lu after twenty requests)\n", before, after);
    check("3 ... twenty more, each freed: no puddles left behind", ((before) && (after + 16384 >= before)), 1);
    DeletePoolPPC(pool);

    /* 4-5: F7 */
    if (!(pool = CreatePoolPPC(MEMF_PUBLIC, 4096, 4096)))
    {
        printf("  CreatePoolPPC(4096, 4096) failed\n\nFAIL\n");
        return 20;
    }
    for (i = 0; i < 4; i++)
    {
        b[i] = (UBYTE*)AllocPooledPPC(pool, 992);
    }
    check("4 four 992-byte blocks fill one puddle, 1 KB apart",
          ((b[0]) && (b[1] == b[0] + 1024) && (b[2] == b[1] + 1024) && (b[3] == b[2] + 1024)), 1);

    FreePooledPPC(pool, b[1], 992);
    FreePooledPPC(pool, b[2], 992);
    both = (UBYTE*)AllocPooledPPC(pool, 2016);
    printf("  (the 2nd block was at 0x%08lx; the 2016-byte one is at 0x%08lx)\n", (ULONG)b[1], (ULONG)both);
    check("5 with the 2nd and 3rd freed, 2016 bytes at the 2nd's address", (both == b[1]), 1);

    DeletePoolPPC(pool);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
