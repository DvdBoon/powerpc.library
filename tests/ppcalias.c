/*
 * ppcalias.c -- a 68k program: does any part of the PPC memory the library maps repeat another part?
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/libraries.h>
#include <exec/execbase.h>
#include <exec/memory.h>
#include <powerpc/powerpc.h>
#include <proto/exec.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define MEMF_PPC        (1L<<13)
#define MEM_GAP         0x410000UL
#define MBYTE           (1024UL * 1024UL)
#define KEY             0xABADBEEFUL
#define MAXBLOCK        (256UL * MBYTE + 0x10000UL)

struct PPCBase* PowerPCBase = NULL;

static int fails;

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-62s got 0x%08lx want 0x%08lx  %s\n", what, got, want, ok ? "ok" : "FAIL");
}

int main(void)
{
    struct MemHeader* mh;
    volatile UBYTE*   blk = NULL;
    ULONG             lower = 0, upper = 0, freeBytes = 0, largest, size, base, span;
    ULONG             key, first, tag, b, mirror = 0, reach = 0;
    int               unexpected = 0;

    printf("ppcalias -- does any part of the PPC memory repeat another? (L5)\n\n");

    if (!(PowerPCBase = (struct PPCBase*)OpenLibrary("powerpc.library", 15)))
    {
        printf("  powerpc.library would not open\n\nINCONCLUSIVE\n");
        return 5;
    }

    Forbid();
    mh = (struct MemHeader*)FindName(&SysBase->MemList, (STRPTR)"ppc memory");
    if (mh)
    {
        lower     = (ULONG)mh->mh_Lower;
        upper     = (ULONG)mh->mh_Upper;
        freeBytes = mh->mh_Free;
    }
    Permit();

    if (!mh)
    {
        printf("  no memory list entry named \"ppc memory\"\n\nINCONCLUSIVE\n");
        CloseLibrary((struct Library*)PowerPCBase);
        return 5;
    }

    base    = (ULONG)mh - MEM_GAP;
    span    = upper - base;
    largest = AvailMem(MEMF_PPC | MEMF_LARGEST);

    printf("  PPC memory: header 0x%08lx, base 0x%08lx, pool from 0x%08lx to 0x%08lx\n", (ULONG)mh, base, lower, upper);
    printf("  the library maps %lu MB (the pool's upper limit above the base: the PCI memory less the page table)\n",
           (span + MBYTE / 2) / MBYTE);
    printf("  free %lu MB, largest block %lu MB\n\n", freeBytes / MBYTE, largest / MBYTE);

    if (span <= 64UL * MBYTE)
    {
        printf("  the PPC memory is no more than 64 MB: nothing in it can repeat 64 MB further up\n\n");
        CloseLibrary((struct Library*)PowerPCBase);
        printf("PASS\n");
        return 0;
    }

    /* the largest block that can be had, taken as one block */
    size = largest & ~0xFFFUL;
    if (size > MAXBLOCK)
    {
        size = MAXBLOCK;
    }
    while ((size > (64UL * MBYTE)) && (!(blk = (volatile UBYTE*)AllocMem(size, MEMF_PPC))))
    {
        size -= MBYTE;
    }

    if (!blk)
    {
        printf("  no block of more than 64 MB could be had, so a repeat at 64 MB cannot be looked for\n\nINCONCLUSIVE\n");
        CloseLibrary((struct Library*)PowerPCBase);
        return 5;
    }

    key = KEY ^ size;
    *(volatile ULONG*)blk = ~key;
    for (b = 64UL * MBYTE; b < size; b <<= 1)
    {
        *(volatile ULONG*)(blk + b) = key ^ (b >> 20);
    }

    CacheClearU();

    first = *(volatile ULONG*)blk;
    tag   = first ^ key;

    for (b = 64UL * MBYTE; b < size; b <<= 1)
    {
        reach = b;
    }

    if (first != ~key)
    {
        if ((tag != 0x40) && (tag != 0x80) && (tag != 0x100))
        {
            unexpected = 1;
        }
        else
        {
            for (b = 64UL * MBYTE; b < size; b <<= 1)
            {
                if (*(volatile ULONG*)(blk + b) == first)
                {
                    mirror = b;
                    break;
                }
            }
        }
    }

    FreeMem((APTR)blk, size);

    printf("  the block: %lu MB; the first word reads 0x%08lx (written 0x%08lx), the farthest probe is %lu MB up\n\n",
           size / MBYTE, first, ~key, reach / MBYTE);

    if (unexpected)
    {
        printf("  the first word reads as something that was not written: nothing can be concluded\n\nINCONCLUSIVE\n");
        CloseLibrary((struct Library*)PowerPCBase);
        return 5;
    }

    check("1  no part of the PPC memory repeats another (offset of a repeat, MB)", mirror / MBYTE, 0);
    if (mirror)
    {
        printf("  the RAM answers again every %lu MB: the library maps %lu MB of it\n", mirror / MBYTE, (span + MBYTE / 2) / MBYTE);
    }

    CloseLibrary((struct Library*)PowerPCBase);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
