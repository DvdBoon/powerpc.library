/*
 * run68kregs.c -- Run68K hands back the a6 the 68k routine ended with.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define _LVOAllocMem    -198        /* exec.library: d0 byteSize, d1 requirements */
#define _LVOFreeMem     -210        /* a1 memoryBlock, d0 byteSize */
#define _LVOCacheClearU -636

#define A6_VALUE        0xA6A6A6A6UL
#define A6_INPUT        0x11111111UL
#define FP2_MARKER_HI   0x40450000UL        /* 42.0 */
#define AFB_FPU40_BIT   6

static const ULONG code68k[] =
{
    0x2C7CA6A6UL, 0xA6A64E75UL,             /* movea.l #$A6A6A6A6,a6 / rts */
    0x302E0128UL, 0x4E754E71UL              /* move.w $128(a6),d0 / rts / nop */
};
#define CODE_LONGS      4
#define CODE_BLOCK      16
#define ROUTINE_A6      0
#define ROUTINE_ATTN    8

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

int main(void)
{
    struct Library* sysBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    struct PPCArgs  pa;
    ULONG           codeBlock, i, attn, hi, lo;

    printf("run68kregs -- the a6 a 68k routine ends with comes back in PP_Regs[14] (M5)\n\n");

    codeBlock = libcall(sysBase, _LVOAllocMem, CODE_BLOCK, MEMF_PUBLIC | MEMF_CLEAR, 0);
    if (!codeBlock)
    {
        printf("  AllocMem for the 68k routines failed\n\nFAIL\n");
        return 20;
    }
    for (i = 0; i < CODE_LONGS; i++)
    {
        ((volatile ULONG*)codeBlock)[i] = code68k[i];
    }
    libcall(sysBase, _LVOCacheClearU, 0, 0, 0);

    /* which host: AttnFlags, by the second routine */
    clearArgs(&pa);
    pa.PP_Code           = (APTR)(codeBlock + ROUTINE_ATTN);
    pa.PP_Regs[PPREG_A6] = (ULONG)sysBase;
    Run68K(&pa);
    attn = pa.PP_Regs[PPREG_D0] & 0xFFFF;
    printf("  (AttnFlags 0x%04lx: the host %s an FPU40, which stores fp2 over a stray word)\n\n",
           attn, ((attn >> AFB_FPU40_BIT) & 1) ? "has" : "has not");

    /* the routine that ends with a6 = 0xA6A6A6A6 */
    clearArgs(&pa);
    pa.PP_Code           = (APTR)(codeBlock + ROUTINE_A6);
    pa.PP_Offset         = 0;
    pa.PP_Regs[PPREG_A6] = A6_INPUT;
    ((volatile ULONG*)&pa.PP_FRegs[2])[0] = FP2_MARKER_HI;
    ((volatile ULONG*)&pa.PP_FRegs[2])[1] = 0;
    Run68K(&pa);

    hi = ((volatile ULONG*)&pa.PP_FRegs[2])[0];
    lo = ((volatile ULONG*)&pa.PP_FRegs[2])[1];
    check("1  PP_Regs[14] is the a6 the routine ended with", pa.PP_Regs[PPREG_A6], A6_VALUE);
    check("2  PP_FRegs[2]'s high word is not that a6", hi != A6_VALUE, 1);
    printf("  (PP_FRegs[2] came back as 0x%08lx%08lx)\n", hi, lo);

    libcall(sysBase, _LVOFreeMem, CODE_BLOCK, 0, codeBlock);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
