/*
 * cacheflush.c -- SetCache's range operations on a card with no L2, Run68K's stack flush, and the whole-cache flush with the caches turned off and on.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define _LVOAllocMem    -198        /* exec.library: d0 byteSize, d1 requirements */
#define _LVOFreeMem     -210        /* a1 memoryBlock, d0 byteSize */
#define _LVOCacheClearU -636

#ifndef GETINFO_L2SIZE
#define GETINFO_L2SIZE  0x8010200CUL
#endif

#ifndef CACHE_TOGGLEDFLUSH
#define CACHE_TOGGLEDFLUSH 16
#endif
#ifndef CACHE_L2CACHEON
#define CACHE_L2CACHEON  12
#endif
#ifndef CACHE_L2CACHEOFF
#define CACHE_L2CACHEOFF 13
#endif

#define OFFS_DISL2FLUSH 0x3EE

#define REGION1_SIZE    0x10000UL   /* check 4: 64 KB, twice the L1 */
#define REGION2_SIZE    0x80000UL   /* check 5: 512 KB, half of a 1 MB L2 */

#define LINE_OLD        0x4F4C4421UL        /* "OLD!" */
#define LINE_NEW        0x4E455721UL        /* "NEW!" */
#define LINE_A          0x41414141UL
#define LINE_B          0x42424242UL

/*
 * The 68k routines, two in one block. +0: move.l (a0),d0 / rts. +4: the sum
 * of the eight longs at 4(a7)..32(a7) -- the stack arguments Run68K copies
 * under the return address -- into d0, then rts and a nop for the pad.
 * move.l 4(a7),d0 = 202F 0004; add.l N(a7),d0 = D0AF 00NN; rts = 4E75.
 */
static const ULONG code68k[] =
{
    0x20104E75UL,
    0x202F0004UL, 0xD0AF0008UL, 0xD0AF000CUL, 0xD0AF0010UL,
    0xD0AF0014UL, 0xD0AF0018UL, 0xD0AF001CUL, 0xD0AF0020UL,
    0x4E754E71UL
};
#define CODE_LONGS      10
#define CODE_BLOCK      64
#define ROUTINE_READ    0
#define ROUTINE_SUM     4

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

static void clearArgs(struct PPCArgs* pa)
{
    LONG i;

    for (i = 0; i < (LONG)(sizeof(*pa) / 4); i++)
    {
        ((ULONG*)pa)[i] = 0;
    }
}

/* one 68k library call: PP_Code the base, a6 the base as well (README, the second rule) */
static ULONG libcall(APTR base, LONG lvo, ULONG d0, ULONG d1, ULONG a1)
{
    struct PPCArgs pa;

    clearArgs(&pa);
    pa.PP_Code           = base;
    pa.PP_Offset         = lvo;
    pa.PP_Regs[PPREG_A6] = (ULONG)base;
    pa.PP_Regs[PPREG_D0] = d0;
    pa.PP_Regs[PPREG_D1] = d1;
    pa.PP_Regs[PPREG_A1] = a1;
    Run68K(&pa);
    return pa.PP_Regs[PPREG_D0];
}

/* one of the routines above, with a0 and a stack block */
static ULONG call68k(ULONG routine, ULONG a0, APTR stack, ULONG stackSize)
{
    struct PPCArgs pa;

    clearArgs(&pa);
    pa.PP_Code           = (APTR)routine;
    pa.PP_Offset         = 0;
    pa.PP_Regs[PPREG_A0] = a0;
    pa.PP_Stack          = stack;
    pa.PP_StackSize      = stackSize;
    Run68K(&pa);
    return pa.PP_Regs[PPREG_D0];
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

static ULONG pat1(ULONG i)
{
    return (i + 1) * 0x9E3779B9UL;
}

static ULONG pat2(ULONG i)
{
    return ~((i + 1) * 0x9E3779B9UL) ^ 0x5A5A5A5AUL;
}

int main(void)
{
    struct Library* sysBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    volatile ULONG* line;
    volatile ULONG* args;
    volatile ULONG* r1;
    volatile ULONG* r2;
    ULONG           codeBlock;
    ULONG           l2size, got, want, i, bad, bad2;
    volatile UBYTE* disFlag;
    UBYTE           disWas;
    int             toggled = 0;

    printf("cacheflush -- range flush and invalidate, Run68K's stack, caches off and on (C5, Q7, C3, C4)\n\n");

    l2size  = getInfo1(GETINFO_L2SIZE);
    disFlag = (volatile UBYTE*)((UBYTE*)PowerPCBase + OFFS_DISL2FLUSH);
    disWas  = *disFlag;
    printf("  (GetInfo: L2 size 0x%08lx; the DisL2Flush byte reads %lu)\n", l2size, (ULONG)disWas);

    line   = (volatile ULONG*)AllocVecPPC(32, MEMF_PUBLIC | MEMF_CLEAR, 32);
    args   = (volatile ULONG*)AllocVecPPC(128, MEMF_PUBLIC | MEMF_CLEAR, 32);
    r1     = (volatile ULONG*)AllocVecPPC(REGION1_SIZE, MEMF_PUBLIC | MEMF_CLEAR, 32);
    r2     = (volatile ULONG*)AllocVecPPC(REGION2_SIZE, MEMF_PUBLIC | MEMF_CLEAR, 32);
    codeBlock = libcall(sysBase, _LVOAllocMem, CODE_BLOCK, MEMF_PUBLIC | MEMF_CLEAR, 0);

    if (!line || !args || !r1 || !r2 || !codeBlock)
    {
        printf("  an allocation failed (line %lx, args %lx, r1 %lx, r2 %lx, 68k block %lx)\n\nFAIL\n",
               (ULONG)line, (ULONG)args, (ULONG)r1, (ULONG)r2, codeBlock);
        return 20;
    }

    for (i = 0; i < CODE_LONGS; i++)
    {
        ((volatile ULONG*)codeBlock)[i] = code68k[i];
    }
    libcall(sysBase, _LVOCacheClearU, 0, 0, 0);

    /* 1: the control, as tests/cacherange's: an invalidate discards an unwritten line */
    line[0] = LINE_A;
    SetCache(CACHE_DCACHEFLUSH, (APTR)line, 32);
    line[0] = LINE_B;
    SetCache(CACHE_DCACHEINV, (APTR)line, 32);
    got = line[0];
    check("1  DCACHEINV discards B, A read back", got, LINE_A);

    /* 2: a range flush writes the line to memory, where the 68k reads it */
    line[0] = LINE_OLD;
    SetCache(CACHE_DCACHEFLUSH, NULL, 0);
    line[0] = LINE_NEW;
    SetCache(CACHE_DCACHEFLUSH, (APTR)line, 32);
    got = call68k(codeBlock + ROUTINE_READ, (ULONG)line, NULL, 0);
    check("2  DCACHEFLUSH on the line: the 68k reads NEW", got, LINE_NEW);

    /* 3: Run68K's stack flush covers all the 68k copies: bytes 24..55 of the block */
    for (i = 0; i < 32; i++)
    {
        args[i] = 0;
    }
    SetCache(CACHE_DCACHEFLUSH, NULL, 0);
    want = 0;
    for (i = 0; i < 8; i++)
    {
        args[6 + i] = 0x11111111UL * (i + 1);
        want += 0x11111111UL * (i + 1);
    }
    got = call68k(codeBlock + ROUTINE_SUM, 0, (APTR)args, 32);
    check("3  Run68K, 32 stack bytes: the 68k adds what the PPC wrote", got, want);

    /* 4: DCACHEOFF writes everything out; DCACHEON shows memory again */
    for (i = 0; i < REGION1_SIZE / 4; i++)
    {
        r1[i] = pat1(i);
    }
    printf("\n  DCACHEOFF, 64 KB written before it ...\n");
    fflush(stdout);

    SetCache(CACHE_DCACHEOFF, NULL, 0);
    bad = 0;
    for (i = 0; i < REGION1_SIZE / 4; i++)
    {
        if (r1[i] != pat1(i))
        {
            bad++;
        }
    }
    for (i = 0; i < REGION1_SIZE / 4; i++)
    {
        r1[i] = pat2(i);
    }
    SetCache(CACHE_DCACHEON, NULL, 0);
    bad2 = 0;
    for (i = 0; i < REGION1_SIZE / 4; i++)
    {
        if (r1[i] != pat2(i))
        {
            bad2++;
        }
    }
    check("4a with the cache off, wrong longs read from memory", bad, 0);
    if (l2size)
    {
        printf("  %-58s got 0x%08lx (informational: this card has an L2)\n",
               "4b DCACHEON, wrong longs read of the second pattern", bad2);
    }
    else
    {
        check("4b DCACHEON, wrong longs read of the second pattern", bad2, 0);
    }

    /* 5: the L2, with DisL2Flush set */
    if (!l2size)
    {
        printf("\n  5  skipped: this card has no L2\n");
    }
    else
    {
        if (disWas == 0)
        {
            SetCache(CACHE_TOGGLEDFLUSH, NULL, 0);
            toggled = 1;
        }
        printf("\n  L2CACHEOFF with DisL2Flush set (flag was %lu, now %lu), 512 KB written before it ...\n",
               (ULONG)disWas, (ULONG)*disFlag);
        fflush(stdout);

        for (i = 0; i < REGION2_SIZE / 4; i++)
        {
            r2[i] = pat1(i);
        }
        SetCache(CACHE_L2CACHEOFF, NULL, 0);
        bad = 0;
        for (i = 0; i < REGION2_SIZE / 4; i++)
        {
            if (r2[i] != pat1(i))
            {
                bad++;
            }
        }
        SetCache(CACHE_L2CACHEON, NULL, 0);
        bad2 = 0;
        for (i = 0; i < REGION2_SIZE / 4; i++)
        {
            if (r2[i] != pat1(i))
            {
                bad2++;
            }
        }
        if (toggled)
        {
            SetCache(CACHE_TOGGLEDFLUSH, NULL, 0);
        }
        check("5a with the L2 off, wrong longs read back", bad, 0);
        check("5b after L2CACHEON, wrong longs read back", bad2, 0);
    }

    FreeVecPPC((APTR)line);
    FreeVecPPC((APTR)args);
    FreeVecPPC((APTR)r1);
    FreeVecPPC((APTR)r2);
    libcall(sysBase, _LVOFreeMem, CODE_BLOCK, 0, codeBlock);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
