/*
 * runppcargs.c -- a 68k program: RunPPC hands the caller's PPCArgs back as it went in, apart from the registers.
 */

#include <exec/types.h>
#include <exec/libraries.h>
#include <powerpc/powerpc.h>
#include <proto/exec.h>
#include <proto/powerpc.h>

#include <stdio.h>

/* the PPC side's FindTaskPPC: "lwz r0,-346(r3)" in ppc-warpos's
 * inline/powerpc_protos.h, the jump table entry's address word at LVO+2 */
#define _LVOFindTaskPPC     -348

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

int main(void)
{
    struct PPCArgs pa;
    ULONG          stackArgs[4] = { 0x41524731UL, 0x41524732UL, 0x41524733UL, 0x41524734UL };
    ULONG          task1;
    ULONG          status;
    LONG           i;

    printf("runppcargs -- RunPPC hands the caller's PPCArgs back (M2)\n\n");

    if (!(PowerPCBase = (struct PPCBase*)OpenLibrary("powerpc.library", 15)))
    {
        printf("  powerpc.library would not open\n\nFAIL\n");
        return 20;
    }

    for (i = 0; i < (LONG)(sizeof(pa) / 4); i++)
    {
        ((ULONG*)&pa)[i] = 0;
    }
    pa.PP_Code      = (APTR)PowerPCBase;
    pa.PP_Offset    = _LVOFindTaskPPC;
    pa.PP_Stack     = (APTR)stackArgs;
    pa.PP_StackSize = sizeof(stackArgs);
    pa.PP_Regs[0]   = (ULONG)PowerPCBase;     /* r3: the base */
    pa.PP_Regs[1]   = 0;                      /* r4: name NULL, this task */

    status = RunPPC(&pa);
    task1  = pa.PP_Regs[0];

    check("1  the first call succeeds", status, PPERR_SUCCESS);
    check("2  it ran: r3 came back as a PPC task", (task1 != 0), 1);
    check("3  PP_Code came back unchanged", (ULONG)pa.PP_Code, (ULONG)PowerPCBase);
    check("4  PP_Offset came back unchanged", (ULONG)pa.PP_Offset, (ULONG)_LVOFindTaskPPC);
    check("5  PP_Stack came back unchanged", (ULONG)pa.PP_Stack, (ULONG)stackArgs);
    check("6  PP_StackSize came back unchanged", pa.PP_StackSize, sizeof(stackArgs));

    if ((pa.PP_Code == (APTR)PowerPCBase) && (pa.PP_Offset == _LVOFindTaskPPC))
    {
        pa.PP_Regs[0] = (ULONG)PowerPCBase;   /* r3 came back as the result */
        pa.PP_Regs[1] = 0;

        status = RunPPC(&pa);

        check("7  the same struct again succeeds", status, PPERR_SUCCESS);
        check("8  and finds the same PPC task", pa.PP_Regs[0], task1);
    }
    else
    {
        printf("  7, 8 skipped: a second call through this header would jump the PPC to 0x%08lx\n",
               (ULONG)pa.PP_Code + (ULONG)pa.PP_Offset);
        fails++;
    }

    CloseLibrary((struct Library*)PowerPCBase);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
