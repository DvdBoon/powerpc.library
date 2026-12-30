/*
 * poolnull.c -- AllocPooledPPC and FreePooledPPC with a NULL pool, and AllocPooledPPC with a size of 0.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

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

int main(void)
{
    APTR pool;
    APTR kept;
    APTR small;
    APTR large;
    APTR vec;

    printf("poolnull -- AllocPooledPPC and FreePooledPPC with a NULL pool, size 0 (F5)\n\n");
    printf("  (a library without F5 kills this test at check 1, holding the memory\n"
           "   semaphore: reboot after that run)\n\n");

    pool = CreatePoolPPC(MEMF_PUBLIC, 4096, 1024);
    check("0a CreatePoolPPC(MEMF_PUBLIC, 4096, 1024): a pool", (pool != NULL), 1);
    if (!pool)
    {
        printf("\nFAIL\n");
        return 20;
    }
    kept = AllocPooledPPC(pool, 64);
    check("0b AllocPooledPPC(pool, 64): a block, for check 2", (kept != NULL), 1);
    if (!kept)
    {
        DeletePoolPPC(pool);
        printf("\nFAIL\n");
        return 20;
    }

    /* 1-3: no pool, or no size */
    printf("\n  AllocPooledPPC with a NULL pool\n");
    fflush(stdout);
    check("1 AllocPooledPPC(NULL, 64): NULL", (ULONG)AllocPooledPPC(NULL, 64), 0);

    printf("  FreePooledPPC with a NULL pool\n");
    fflush(stdout);
    FreePooledPPC(NULL, kept, 64);
    check("2 FreePooledPPC(NULL, that block, 64) returned", 1, 1);

    check("3 AllocPooledPPC(pool, 0): NULL", (ULONG)AllocPooledPPC(pool, 0), 0);

    /* 4-8: the pool and the allocator still work */
    printf("\n  the pool still works\n");
    fflush(stdout);
    small = AllocPooledPPC(pool, 64);
    check("4 AllocPooledPPC(pool, 64): a block", (small != NULL), 1);
    large = AllocPooledPPC(pool, 2048);
    check("5 AllocPooledPPC(pool, 2048), above the threshold: a block", (large != NULL), 1);
    if (small)
    {
        FreePooledPPC(pool, small, 64);
    }
    if (large)
    {
        FreePooledPPC(pool, large, 2048);
    }
    check("6 FreePooledPPC(pool, ...) of both returned", ((small != NULL) && (large != NULL)), 1);

    vec = AllocVecPPC(64, MEMF_PUBLIC, 0);
    check("7 AllocVecPPC(64): a block", (vec != NULL), 1);
    if (vec)
    {
        FreeVecPPC(vec);
    }

    DeletePoolPPC(pool);
    check("8 DeletePoolPPC(pool) returned, with the block from 0b", 1, 1);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
