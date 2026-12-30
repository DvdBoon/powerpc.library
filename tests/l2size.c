/*
 * l2size.c -- the L2 size the library reports is a real one, and a whole data-cache flush returns.
 */

#pragma pack(push,2)
#include <exec/types.h>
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

static ULONG getInfo1(ULONG tag)
{
    struct TagItem ti[2];

    ti[0].ti_Tag  = tag;
    ti[0].ti_Data = 0;
    ti[1].ti_Tag  = TAG_END;
    ti[1].ti_Data = 0;
    GetInfo(ti);
    return ti[0].ti_Data;
}

int main(void)
{
    ULONG size, state, valid;
    volatile ULONG flushed = 0;

    printf("l2size -- the L2 size reported is a real one (S2)\n\n");

    size  = getInfo1(GETINFO_L2SIZE);
    state = getInfo1(GETINFO_L2STATE);
    printf("  (GetInfo: L2 size 0x%08lx, L2 enabled bit 0x%08lx)\n", size, state);

    valid = ((size == 0) || (size == 0x40000) || (size == 0x80000) || (size == 0x100000) || (size == 0x200000));
    check("1 the L2 size is 0, 256 KB, 512 KB, 1 MB or 2 MB", valid, 1);

    printf("  (a whole data-cache flush: a library with S2 and a failed measurement kills the task here)\n");
    fflush(stdout);
    SetCache(CACHE_DCACHEFLUSH, NULL, 0);
    flushed = 1;
    check("2 a whole data-cache flush returned", flushed, 1);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
