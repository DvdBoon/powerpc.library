/*
 * ramcheck.c -- the free PPC memory, written and read back with four patterns.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

/* offsets in the library base, from lib/libstructs.h (as tests/l2find.c reads them) */
#define OFFS_PPCMEMBASE     0x60            /* pp_PPCMemBase: the PPC's memory is mapped at this + its physical address */
#define OFFSET_SYSMEM       0x400000UL      /* lib/constants.h: system memory starts at this physical address */

#define BIG_BLOCK           0x800000UL      /* 8 MB */
#define SMALL_BLOCK         0x100000UL      /* 1 MB */
#define MAX_BLOCKS          1024            /* 1 GB in 1 MB blocks */
#define MIN_TOTAL           0x800000UL      /* 8 MB: four times a 2 MB L2 */
#define SHOW_BAD            16              /* wrong longwords printed per pass */
#define REGIONS             64              /* 16 MB each: 1 GB of physical memory */

static ULONG blockAddr[MAX_BLOCKS];
static ULONG blockSize[MAX_BLOCKS];
static ULONG regionBad[REGIONS];
static ULONG shown;
static ULONG memBase;

static const char* const passName[4] =
{
    "each longword holds its own address",
    "each longword holds its address inverted",
    "0x55555555 and 0xAAAAAAAA alternating",
    "0xAAAAAAAA and 0x55555555 alternating"
};

static ULONG baseWord(ULONG off)
{
    return *(volatile ULONG*)((ULONG)PowerPCBase + off);
}

static void report(ULONG addr, ULONG want, ULONG got)
{
    ULONG phys   = addr - memBase;
    ULONG region = phys >> 24;
    ULONG diff   = want ^ got;

    if (region < REGIONS)
    {
        regionBad[region]++;
    }
    if (shown < SHOW_BAD)
    {
        shown++;
        printf("    effective 0x%08lx physical 0x%08lx: wrote 0x%08lx read 0x%08lx, bits 0x%08lx\n",
               addr, phys, want, got, diff);
    }
}

static void writeBlock(ULONG pass, ULONG start, ULONG bytes)
{
    volatile ULONG* p   = (volatile ULONG*)start;
    volatile ULONG* end = (volatile ULONG*)(start + bytes);
    ULONG a, b;

    if (pass == 1)
    {
        while (p < end)
        {
            *p = (ULONG)p;
            p++;
        }
    }
    else if (pass == 2)
    {
        while (p < end)
        {
            *p = ~(ULONG)p;
            p++;
        }
    }
    else
    {
        /* the blocks are 32-byte aligned, so p[0] is a longword with address bit 2 clear */
        if (pass == 3)
        {
            a = 0x55555555UL;
        }
        else
        {
            a = 0xAAAAAAAAUL;
        }
        b = ~a;
        while (p < end)
        {
            p[0] = a;
            p[1] = b;
            p += 2;
        }
    }
}

static ULONG checkBlock(ULONG pass, ULONG start, ULONG bytes)
{
    volatile ULONG* p   = (volatile ULONG*)start;
    volatile ULONG* end = (volatile ULONG*)(start + bytes);
    ULONG bad = 0;
    ULONG got, want, a, b;

    if (pass == 1)
    {
        while (p < end)
        {
            got  = *p;
            want = (ULONG)p;
            if (got != want)
            {
                bad++;
                report((ULONG)p, want, got);
            }
            p++;
        }
    }
    else if (pass == 2)
    {
        while (p < end)
        {
            got  = *p;
            want = ~(ULONG)p;
            if (got != want)
            {
                bad++;
                report((ULONG)p, want, got);
            }
            p++;
        }
    }
    else
    {
        if (pass == 3)
        {
            a = 0x55555555UL;
        }
        else
        {
            a = 0xAAAAAAAAUL;
        }
        b = ~a;
        while (p < end)
        {
            got = p[0];
            if (got != a)
            {
                bad++;
                report((ULONG)p, a, got);
            }
            got = p[1];
            if (got != b)
            {
                bad++;
                report((ULONG)(p + 1), b, got);
            }
            p += 2;
        }
    }
    return bad;
}

static void freeBlocks(ULONG n)
{
    ULONG i;

    for (i = 0; i < n; i++)
    {
        FreeVecPPC((APTR)blockAddr[i]);
    }
}

int main(void)
{
    ULONG nBlocks  = 0;
    ULONG total    = 0;
    ULONG size     = BIG_BLOCK;
    ULONG lowPhys  = 0xFFFFFFFFUL;
    ULONG highPhys = 0;
    ULONG outside  = 0;
    ULONG totalBad = 0;
    ULONG pass, i, bad, phys, last, totalMB, lo, hi, n;
    const char* verdict;
    APTR  mem;

    printf("ramcheck -- the free PPC memory, written and read back with four patterns\n\n");

    memBase = baseWord(OFFS_PPCMEMBASE);

    while (nBlocks < MAX_BLOCKS)
    {
        mem = AllocVecPPC(size, MEMF_PUBLIC, 32);
        if (!mem)
        {
            if (size == BIG_BLOCK)
            {
                size = SMALL_BLOCK;
                continue;
            }
            break;
        }
        blockAddr[nBlocks] = (ULONG)mem;
        blockSize[nBlocks] = size;
        nBlocks++;
        total += size;
    }

    for (i = 0; i < nBlocks; i++)
    {
        phys = blockAddr[i] - memBase;
        last = phys + blockSize[i] - 1;
        if ((blockAddr[i] < (memBase + OFFSET_SYSMEM)) || (phys < OFFSET_SYSMEM))
        {
            outside++;
        }
        if (phys < lowPhys)
        {
            lowPhys = phys;
        }
        if (last > highPhys)
        {
            highPhys = last;
        }
    }

    totalMB = total >> 20;
    printf("  memory base 0x%08lx; taken %lu blocks, %lu MB, physical 0x%08lx to 0x%08lx\n",
           memBase, nBlocks, totalMB, lowPhys, highPhys);

    if (total < MIN_TOTAL)
    {
        printf("  harness: less than 8 MB of free PPC memory could be taken, so the reads could come from the caches\n\n"
               "INCONCLUSIVE\n");
        freeBlocks(nBlocks);
        return 5;
    }
    if (outside)
    {
        printf("  harness: %lu blocks are not in the system memory that is mapped at the memory base plus the physical address\n\n"
               "INCONCLUSIVE\n", outside);
        freeBlocks(nBlocks);
        return 5;
    }

    for (pass = 1; pass <= 4; pass++)
    {
        printf("\n  pass %lu, %s:\n", pass, passName[pass - 1]);
        fflush(stdout);

        for (i = 0; i < nBlocks; i++)
        {
            writeBlock(pass, blockAddr[i], blockSize[i]);
        }

        SetCache(CACHE_DCACHEFLUSH, NULL, 0);

        shown = 0;
        bad   = 0;
        for (i = 0; i < nBlocks; i++)
        {
            bad += checkBlock(pass, blockAddr[i], blockSize[i]);
        }
        totalBad += bad;

        printf("    %lu longwords read back wrong\n", bad);
        fflush(stdout);
    }

    freeBlocks(nBlocks);

    if (totalBad)
    {
        printf("\n  wrong reads per 16 MB of physical memory, the four passes together:\n");
        for (i = 0; i < REGIONS; i++)
        {
            if (regionBad[i])
            {
                lo = i << 24;
                hi = lo + 0xFFFFFFUL;
                n  = regionBad[i];
                printf("    0x%08lx-0x%08lx: %lu\n", lo, hi, n);
            }
        }
        verdict = "FAIL";
    }
    else
    {
        verdict = "PASS";
    }

    printf("\n%s\n", verdict);

    if (totalBad)
    {
        return 20;
    }
    return 0;
}
