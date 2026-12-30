/*
 * initfail.c -- a 68k program: a refused start of powerpc.library closes only what it opened.
 *
 * Usage: initfail [library file]    default LIBS:powerpc.library
 * Needs a stack of 8 KB or more (STACK 16384).
 * Build: .\build.ps1 -Test initfail     A 68k program, built as sigdump is.
 *
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/libraries.h>
#include <exec/resident.h>
#include <exec/tasks.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#pragma pack(pop)

#include <stdio.h>

#define FILL_LONGS      512                 /* 2 KB of stack below main's frame */

/*
 * THE FAKE LIBRARY: a four-entry jump table, then the base. LIB_CLOSE is
 * -12 from the base, so the third entry; the others return 0.
 */
struct FakeLib {
    UWORD           fl_Jump[4][3];          /* "jmp abs.l" each: 0x4EF9, address */
    struct Library  fl_Lib;
};

static struct FakeLib fake;
static volatile ULONG closes;

/* not static: its address goes into the jump table */
ULONG fakeClose(struct Library* base __asm("a6"))
{
    closes++;
    return 0;
}

/* not static: its address goes into the jump table */
ULONG fakeNothing(void)
{
    return 0;
}

static void setJump(int n, ULONG target)
{
    fake.fl_Jump[n][0] = 0x4EF9;
    fake.fl_Jump[n][1] = (UWORD)(target >> 16);
    fake.fl_Jump[n][2] = (UWORD)target;
}

/* the stack below main's frame, where InitResident and LibInit will run; inside main it
 * would fill main's own frame, so it must stay a function */
static __attribute__((noinline)) void fillStack(ULONG value)
{
    volatile ULONG pad[FILL_LONGS];
    LONG i;

    for (i = 0; i < FILL_LONGS; i++)
    {
        pad[i] = value;
    }
}

/* a RomTag in the loaded copy: RTC_MATCHWORD, and rt_MatchTag pointing at itself */
static struct Resident* findRomTag(BPTR seglist)
{
    BPTR seg;

    for (seg = seglist; seg; seg = *((BPTR*)BADDR(seg)))
    {
        ULONG* hunk  = (ULONG*)BADDR(seg);
        ULONG  bytes = hunk[-1] - 8;        /* the size longword counts itself and the link */
        UWORD* p     = (UWORD*)(hunk + 1);
        UWORD* end   = (UWORD*)((UBYTE*)p + bytes - sizeof(struct Resident));

        for (; p <= end; p++)
        {
            if ((*p == RTC_MATCHWORD) && (((struct Resident*)p)->rt_MatchTag == (struct Resident*)p))
            {
                return (struct Resident*)p;
            }
        }
    }
    return NULL;
}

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

int main(int argc, char** argv)
{
    struct Task*     me      = FindTask(NULL);
    struct Library*  running;
    struct Resident* romTag;
    const char*      file    = (argc > 1) ? argv[1] : "LIBS:powerpc.library";
    BPTR             seglist;
    APTR             result;

    printf("initfail -- a refused start closes only what it opened (L1)\n\n");

    if (((ULONG)me->tc_SPUpper - (ULONG)me->tc_SPLower) < 8192)
    {
        printf("  the stack is under 8 KB: run it with STACK 16384\n\nFAIL\n");
        return 20;
    }

    /* the library must be running, so that the second copy refuses */
    if (!(running = OpenLibrary("powerpc.library", 0)))
    {
        printf("  powerpc.library would not open\n\nFAIL\n");
        return 20;
    }

    if (!(seglist = LoadSeg((STRPTR)file)))
    {
        printf("  LoadSeg(\"%s\") failed\n\nFAIL\n", file);
        CloseLibrary(running);
        return 20;
    }
    if (!(romTag = findRomTag(seglist)))
    {
        printf("  no RomTag in \"%s\"\n\nFAIL\n", file);
        UnLoadSeg(seglist);
        CloseLibrary(running);
        return 20;
    }
    printf("  second copy of %s: RomTag at 0x%08lx\n", file, (ULONG)romTag);
    printf("  starting it: click \"Continue\" on its requester\n\n");

    setJump(0, (ULONG)fakeNothing);         /* -24 */
    setJump(1, (ULONG)fakeNothing);         /* -18 LIB_EXPUNGE */
    setJump(2, (ULONG)fakeClose);           /* -12 LIB_CLOSE */
    setJump(3, (ULONG)fakeNothing);         /* -6  LIB_OPEN */
    CacheClearU();
    closes = 0;

    Forbid();
    fillStack((ULONG)&fake.fl_Lib);
    result = InitResident(romTag, seglist);
    Permit();

    check("1  the second copy refuses to start", (ULONG)result, 0);
    check("2  it closed nothing it had not opened", closes, 0);

    if (!(result))
    {
        UnLoadSeg(seglist);
    }
    CloseLibrary(running);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
