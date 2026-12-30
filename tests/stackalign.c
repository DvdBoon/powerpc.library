/*
 * stackalign.c -- a 68k program: a RunPPC'd function starts with r1 32-aligned, its stack arguments at 24(r1).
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

#define _LVOSetCachePPC     -510

#define CODE_BYTES          32

/* "mr r4,r1", "lwz r3,24(r1)", "blr" */
static const ULONG code[3] = { 0x7C240B78UL, 0x80610018UL, 0x4E800020UL };

static const ULONG sizes[4] = { 4, 8, 12, 16 };

struct PPCBase* PowerPCBase = NULL;

static int fails;

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-46s got 0x%08lx want 0x%08lx  %s\n",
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
static void ppcSetCache(ULONG flags, APTR start, ULONG length)
{
    struct PPCArgs pa;

    clearArgs(&pa);
    pa.PP_Code    = (APTR)PowerPCBase;
    pa.PP_Offset  = _LVOSetCachePPC;
    pa.PP_Regs[0] = (ULONG)PowerPCBase;
    pa.PP_Regs[1] = flags;
    pa.PP_Regs[8] = (ULONG)start;
    pa.PP_Regs[9] = length;
    RunPPC(&pa);
}

/* one call of the probe: returns the r1 it was entered with, the first stack word in *first */
static ULONG probe(APTR fn, ULONG* args, ULONG size, ULONG* first)
{
    struct PPCArgs pa;

    clearArgs(&pa);
    pa.PP_Code      = fn;
    pa.PP_Stack     = size ? (APTR)args : NULL;
    pa.PP_StackSize = size;
    RunPPC(&pa);
    *first = pa.PP_Regs[0];
    return pa.PP_Regs[1];
}

int main(void)
{
    ULONG* fn;
    ULONG  args[4] = { 0x53544B31UL, 0x53544B32UL, 0x53544B33UL, 0x53544B34UL };
    ULONG  r1[5];
    ULONG  first[5];
    char   what[64];
    LONG   i;

    printf("stackalign -- a RunPPC'd function starts 32-aligned (Q6)\n\n");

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
    fn[2] = code[2];
    CacheClearU();
    ppcSetCache(CACHE_DCACHEINV, (APTR)fn, CODE_BYTES);
    ppcSetCache(CACHE_ICACHEINV, (APTR)fn, CODE_BYTES);

    r1[0] = probe((APTR)fn, args, 0, &first[0]);
    for (i = 0; i < 4; i++)
    {
        r1[1 + i] = probe((APTR)fn, args, sizes[i], &first[1 + i]);
    }

    printf("  the probe at 0x%08lx was entered with r1 =\n", (ULONG)fn);
    printf("    0x%08lx with no stack arguments\n", r1[0]);
    for (i = 0; i < 4; i++)
    {
        printf("    0x%08lx with %ld bytes of them\n", r1[1 + i], (LONG)sizes[i]);
    }
    printf("\n");

    check("1  no stack arguments: r1 & 31", r1[0] & 31, 0);
    for (i = 0; i < 4; i++)
    {
        sprintf(what, "%ld  %ld bytes of stack arguments: r1 & 31", (LONG)(2 + i), (LONG)sizes[i]);
        check(what, r1[1 + i] & 31, 0);
    }
    for (i = 0; i < 4; i++)
    {
        sprintf(what, "%ld  %ld bytes: the first at 24(r1)", (LONG)(6 + i), (LONG)sizes[i]);
        check(what, first[1 + i], args[0]);
    }

    FreeVec32(fn);
    CloseLibrary((struct Library*)PowerPCBase);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
