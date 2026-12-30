/*
 * cacherange.c -- SetCache's ranged operations on an address the PPC cannot map return, instead of killing the caller inside the trap.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define ROM_ADDR        0x00F80000UL        /* the Kickstart ROM: Amiga memory */
#define ROM_LEN         4096
#define LINE_A          0x41414141UL
#define LINE_B          0x42424242UL

static int fails;

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-50s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
}

int main(void)
{
    volatile ULONG* line;
    ULONG           got;

    printf("cacherange -- SetCache on an address the PPC cannot map returns (C2)\n\n");

    if (!(line = (volatile ULONG*)AllocVecPPC(32, MEMF_PUBLIC | MEMF_CLEAR, 32)))
    {
        printf("  AllocVecPPC failed\n\nFAIL\n");
        return 20;
    }

    /* 1, THE CONTROL: dcbi discards an unwritten line of PPC memory */
    line[0] = LINE_A;
    SetCache(CACHE_DCACHEFLUSH, (APTR)line, 32);
    line[0] = LINE_B;
    SetCache(CACHE_DCACHEINV, (APTR)line, 32);
    got = line[0];
    check("1  the control: B discarded, A read back", got, LINE_A);

    printf("\n  each operation on %ld bytes of the Kickstart ROM at 0x%08lx:\n",
           (LONG)ROM_LEN, ROM_ADDR);

    printf("  ICACHEINV ...\n");
    SetCache(CACHE_ICACHEINV, (APTR)ROM_ADDR, ROM_LEN);
    check("2  ICACHEINV on the ROM returns", 1, 1);

    printf("  DCACHEFLUSH ...\n");
    SetCache(CACHE_DCACHEFLUSH, (APTR)ROM_ADDR, ROM_LEN);
    check("3  DCACHEFLUSH on the ROM returns", 1, 1);

    printf("  DCACHEINV ...\n");
    SetCache(CACHE_DCACHEINV, (APTR)ROM_ADDR, ROM_LEN);
    check("4  DCACHEINV on the ROM returns", 1, 1);

    printf("  DCACHELOCK ...\n");
    SetCache(CACHE_DCACHELOCK, (APTR)ROM_ADDR, ROM_LEN);
    SetCache(CACHE_DCACHEUNLOCK, NULL, 0);
    check("5  DCACHELOCK on the ROM returns", 1, 1);

    FreeVecPPC((APTR)line);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
