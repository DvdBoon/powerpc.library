/*
 * poolclear.c -- pool memory is cleared when the pool asks for it, and only then.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <devices/timer.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define PUDDLE  0x100000
#define LIMIT   0x80000
#define ROUNDS  500

static const ULONG sizes[] = { 1, 31, 32, 33, 100, 1000, 4096, 100000 };
#define SIZES   (sizeof(sizes) / sizeof(sizes[0]))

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

static void fill(UBYTE* p, ULONG size)
{
    ULONG i;

    for (i = 0; i < size; i++)
    {
        p[i] = 0xAA;
    }
}

/* how many bytes are not the given value */
static ULONG others(const UBYTE* p, ULONG size, UBYTE value)
{
    ULONG i, n = 0;

    for (i = 0; i < size; i++)
    {
        if (p[i] != value)
        {
            n++;
        }
    }
    return n;
}

static void pool3(ULONG flags, ULONG* moved, ULONG* middle, ULONG* outside)
{
    APTR   pool;
    UBYTE* b[3];
    UBYTE* again;
    ULONG  s, i;

    *moved = *middle = *outside = 0;
    for (s = 0; s < SIZES; s++)
    {
        if (!(pool = CreatePoolPPC(flags, PUDDLE, LIMIT)))
        {
            printf("  no pool\n");
            fails++;
            return;
        }
        for (i = 0; i < 3; i++)
        {
            if (!(b[i] = (UBYTE*)AllocPooledPPC(pool, sizes[s])))
            {
                printf("  no block of %lu bytes\n", sizes[s]);
                fails++;
                DeletePoolPPC(pool);
                return;
            }
            fill(b[i], sizes[s]);
        }
        FreePooledPPC(pool, b[1], sizes[s]);
        again = (UBYTE*)AllocPooledPPC(pool, sizes[s]);
        if (again != b[1])
        {
            (*moved)++;
        }
        if (again)
        {
            *middle += others(again, sizes[s], (flags & MEMF_CLEAR) ? 0 : 0xAA);
        }
        *outside += others(b[0], sizes[s], 0xAA) + others(b[2], sizes[s], 0xAA);
        DeletePoolPPC(pool);
    }
}

static ULONG usEach(ULONG flags)
{
    struct timeval a, b;
    APTR   pool, keep, p;
    ULONG  i;

    if (!(pool = CreatePoolPPC(flags, PUDDLE, LIMIT)))
    {
        return 0;
    }
    keep = AllocPooledPPC(pool, 32);            /* so the puddle is never empty and stays */
    GetSysTimePPC(&a);
    for (i = 0; i < ROUNDS; i++)
    {
        if (p = AllocPooledPPC(pool, 100000))
        {
            FreePooledPPC(pool, p, 100000);
        }
    }
    GetSysTimePPC(&b);
    FreePooledPPC(pool, keep, 32);
    DeletePoolPPC(pool);
    return ((b.tv_secs - a.tv_secs) * 1000000UL + b.tv_micro - a.tv_micro) / ROUNDS;
}

int main(void)
{
    struct Library* lib = (struct Library*)PowerPCBase;
    UBYTE* v;
    UBYTE* keep;
    ULONG  moved, middle, outside, s, bad = 0;

    printf("poolclear -- pool memory is cleared when the pool asks for it, and only then\n");
    printf("  %s\n", lib->lib_IdString ? (const char*)lib->lib_IdString : "");

    pool3(MEMF_PUBLIC | MEMF_CLEAR, &moved, &middle, &outside);
    check("1 MEMF_CLEAR: blocks that came back at another address", moved, 0);
    check("2 MEMF_CLEAR: bytes of a used block that are not 0", middle, 0);
    check("3 MEMF_CLEAR: bytes changed in the blocks next to it", outside, 0);
    pool3(MEMF_PUBLIC, &moved, &middle, &outside);
    check("1 no MEMF_CLEAR: blocks that came back at another address", moved, 0);
    check("4 no MEMF_CLEAR: bytes of a used block that changed", middle, 0);
    check("3 no MEMF_CLEAR: bytes changed in the blocks next to it", outside, 0);

    keep = (UBYTE*)AllocVecPPC(32, MEMF_PUBLIC | MEMF_CLEAR, 32);
    for (s = 0; s < SIZES; s++)
    {
        if (v = (UBYTE*)AllocVecPPC(sizes[s], MEMF_PUBLIC | MEMF_CLEAR, 32))
        {
            fill(v, sizes[s]);
            FreeVecPPC(v);
        }
        if (v = (UBYTE*)AllocVecPPC(sizes[s], MEMF_PUBLIC | MEMF_CLEAR, 32))
        {
            bad += others(v, sizes[s], 0);
            FreeVecPPC(v);
        }
        else
        {
            bad++;
        }
    }
    FreeVecPPC(keep);
    check("5 AllocVecPPC with MEMF_CLEAR: bytes that are not 0", bad, 0);

    printf("  (100000 bytes asked for and freed: %lu us with MEMF_CLEAR, %lu us without)\n",
           usEach(MEMF_PUBLIC | MEMF_CLEAR), usEach(MEMF_PUBLIC));

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
