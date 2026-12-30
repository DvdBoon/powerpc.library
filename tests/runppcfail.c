/*
 * runppcfail.c -- a 68k program: a first RunPPC that fails leaves nothing behind, and the next one runs.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/libraries.h>
#include <exec/memory.h>
#include <powerpc/powerpc.h>
#include <proto/exec.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#ifndef PPERR_MISCERR
#define PPERR_MISCERR       3
#endif

#define _LVOSetCachePPC     -510

#define CODE_BYTES          32

/* "addi r3,r3,1", "blr" */
static const ULONG code[2] = { 0x38630001UL, 0x4E800020UL };

struct PPCBase* PowerPCBase = NULL;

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

static void clearArgs(struct PPCArgs* pa)
{
    LONG i;

    for (i = 0; i < (LONG)(sizeof(*pa) / 4); i++)
    {
        ((ULONG*)pa)[i] = 0;
    }
}

/* SetCache on the PPC side, by its LVO: r3 the base, r4 the flags, r5 the start, r6 the length */
static LONG ppcSetCache(ULONG flags, APTR start, ULONG length)
{
    struct PPCArgs pa;

    clearArgs(&pa);
    pa.PP_Code    = (APTR)PowerPCBase;
    pa.PP_Offset  = _LVOSetCachePPC;
    pa.PP_Regs[0] = (ULONG)PowerPCBase;
    pa.PP_Regs[1] = flags;
    pa.PP_Regs[8] = (ULONG)start;
    pa.PP_Regs[9] = length;
    return RunPPC(&pa);
}

int main(void)
{
    struct PPCArgs pa;
    ULONG*         fn;
    ULONG          args[2] = { 0x41524731UL, 0x41524732UL };
    LONG           r;

    printf("runppcfail -- a first RunPPC that fails leaves nothing behind (M3)\n\n");

    if (!(PowerPCBase = (struct PPCBase*)OpenLibrary("powerpc.library", 15)))
    {
        printf("  powerpc.library would not open\n\nFAIL\n");
        return 20;
    }
    if (!(fn = (ULONG*)AllocVec32(CODE_BYTES, MEMF_PUBLIC | MEMF_CLEAR)))
    {
        printf("  AllocVec32 failed\n\nFAIL\n");
        CloseLibrary((struct Library*)PowerPCBase);
        return 20;
    }

    fn[0] = code[0];
    fn[1] = code[1];
    CacheClearU();

    /* 1. the first RunPPC from this process: stack arguments with PPF_ASYNC */
    clearArgs(&pa);
    pa.PP_Code      = (APTR)fn;
    pa.PP_Flags     = PPF_ASYNC;
    pa.PP_Stack     = (APTR)args;
    pa.PP_StackSize = sizeof(args);
    r = RunPPC(&pa);
    check("1 the first RunPPC, stack and PPF_ASYNC: refused", (ULONG)r, PPERR_MISCERR);

    /* 2. the next one */
    printf("  (the next RunPPC: a library with M3 sends an unset task address -- reset if it stops here)\n");
    fflush(stdout);
    r = ppcSetCache(CACHE_DCACHEINV, (APTR)fn, CODE_BYTES);
    check("2 the next RunPPC returned PPERR_SUCCESS", (ULONG)r, PPERR_SUCCESS);
    ppcSetCache(CACHE_ICACHEINV, (APTR)fn, CODE_BYTES);

    /* 3. the function itself */
    clearArgs(&pa);
    pa.PP_Code    = (APTR)fn;
    pa.PP_Regs[0] = 41;
    RunPPC(&pa);
    check("3 the function ran: r3 came back as 42", pa.PP_Regs[0], 42);

    FreeVec32(fn);
    CloseLibrary((struct Library*)PowerPCBase);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
