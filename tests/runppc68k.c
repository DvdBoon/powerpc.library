/*
 * runppc68k.c -- a 68k program: RunPPC and WaitForPPC from the host side.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/libraries.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <powerpc/powerpc.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#ifndef PPERR_MISCERR
#define PPERR_MISCERR       3
#endif

#define CODE_BYTES          32
#define REFUSED_CALLS       4200
#define FLAGS_RESERVED      (1UL << 8)      /* a bit powerpc.h does not use */
#define CHILD_WAIT_TICKS    500             /* Delay(1) is 20 ms: 10 s */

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
    printf("  %-58s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
}

static void checkPri(const char* what, LONG got, LONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-58s got %10ld want %10ld  %s\n",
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

/* the function with r3 = 41; flags 0 is a call that waits, PPF_ASYNC one that does not */
static LONG runFn(ULONG* fn, ULONG flags, struct PPCArgs* pa)
{
    clearArgs(pa);
    pa->PP_Code    = (APTR)fn;
    pa->PP_Flags   = flags;
    pa->PP_Regs[0] = 41;
    return RunPPC(pa);
}

/* M6.0: a process of its own. It never called RunPPC, so the library has no entry for it. */
static volatile LONG g_childRes;
static volatile LONG g_childDone;

static void childProc(void)
{
    struct PPCArgs pb;

    clearArgs(&pb);
    g_childRes  = (LONG)WaitForPPC(&pb);
    g_childDone = 1;
}

/* M6.2-M6.6 for one value of PP_Flags that has PPF_ASYNC in it; `tag` is "a" or "b" */
static void bitmaskRound(ULONG* fn, ULONG flags, const char* tag, ULONG* args)
{
    struct PPCArgs pa, pb;
    char           name[96];
    LONG           r;

    r = runFn(fn, flags, &pa);
    sprintf(name, "M6.2%s RunPPC with flags 0x%lx returns PPERR_SUCCESS", tag, flags);
    check(name, (ULONG)r, PPERR_SUCCESS);

    r = runFn(fn, flags, &pb);
    sprintf(name, "M6.3%s a second RunPPC while it is out: PPERR_ASYNCERR", tag);
    check(name, (ULONG)r, PPERR_ASYNCERR);

    r = WaitForPPC(&pa);
    sprintf(name, "M6.4%s WaitForPPC returns PPERR_SUCCESS", tag);
    check(name, (ULONG)r, PPERR_SUCCESS);
    sprintf(name, "M6.4%s ... and r3 = 42", tag);
    check(name, pa.PP_Regs[0], 42);

    r = WaitForPPC(&pa);
    sprintf(name, "M6.5%s WaitForPPC again: PPERR_WAITERR", tag);
    check(name, (ULONG)r, PPERR_WAITERR);

    clearArgs(&pb);
    pb.PP_Code      = (APTR)fn;
    pb.PP_Flags     = flags;
    pb.PP_Stack     = (APTR)args;
    pb.PP_StackSize = 8;
    r = RunPPC(&pb);
    sprintf(name, "M6.6%s PP_Stack with those flags: PPERR_MISCERR", tag);
    check(name, (ULONG)r, PPERR_MISCERR);
}

int main(void)
{
    struct PPCArgs   pa;
    struct Task*     me = FindTask(NULL);
    ULONG*           fn;
    ULONG            args[2] = { 0x41524731UL, 0x41524732UL };
    ULONG            bad, i, mask, pending;
    LONG             r, bit;
    BYTE             oldPri = me->tc_Node.ln_Pri;

    printf("runppc68k -- priority, pending signals, refused calls and flags (P3, M4, W6, M6)\n\n");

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

    /* P3: the priority this process set is the priority it keeps */
    SetTaskPri(me, 4);
    runFn(fn, 0, &pa);
    check("P3.0 RunPPC into the function: r3 = 42", pa.PP_Regs[0], 42);
    checkPri("P3.1 a priority of +4 is still +4 after a RunPPC", me->tc_Node.ln_Pri, 4);

    SetTaskPri(me, -3);
    runFn(fn, 0, &pa);
    checkPri("P3.2 a priority of -3 is still -3 after a RunPPC", me->tc_Node.ln_Pri, -3);
    SetTaskPri(me, oldPri);

    /* M4: a signal pending when the call is sent goes to the PPC once, so it is gone from here */
    bit = AllocSignal(-1);
    if ((bit < 12) || (bit > 31))
    {
        printf("  AllocSignal gave bit %ld: M4 needs one from 12 to 31\n", bit);
        fails++;
    }
    else
    {
        mask = 1UL << (ULONG)bit;
        SetSignal(0L, mask);                    /* clean */
        Signal(me, mask);
        pending = SetSignal(0L, 0L) & mask;
        check("M4.0 the signal is pending before the call", pending != 0, 1);

        r = runFn(fn, PPF_ASYNC, &pa);
        check("M4.1 RunPPC with PPF_ASYNC returns PPERR_SUCCESS", (ULONG)r, PPERR_SUCCESS);
        pending = SetSignal(0L, 0L) & mask;
        check("M4.2 the signal is no longer pending once sent", pending != 0, 0);

        r = WaitForPPC(&pa);
        check("M4.3 WaitForPPC returns PPERR_SUCCESS", (ULONG)r, PPERR_SUCCESS);
        check("M4.3 ... and r3 = 42", pa.PP_Regs[0], 42);

        SetSignal(0L, mask);
        FreeSignal(bit);
    }

    /* W6: refused calls give no frame back to leak; a library that kept one each stops at about the 4097th */
    printf("  (W6: %d refused calls; a library that keeps a frame for each hangs here)\n", REFUSED_CALLS);
    fflush(stdout);
    bad = 0;
    for (i = 0; i < REFUSED_CALLS; i++)
    {
        clearArgs(&pa);
        pa.PP_Code      = (APTR)fn;
        pa.PP_Flags     = PPF_ASYNC;
        pa.PP_Stack     = (APTR)args;
        pa.PP_StackSize = sizeof(args);
        if (RunPPC(&pa) != PPERR_MISCERR)
        {
            bad++;
        }
    }
    check("W6.1 every refused RunPPC returned PPERR_MISCERR", bad, 0);

    runFn(fn, 0, &pa);
    check("W6.2 a normal RunPPC afterwards runs: r3 = 42", pa.PP_Regs[0], 42);

    /* M6: the flags are a bitmask, and WaitForPPC with nothing out is PPERR_WAITERR */
    {
        struct TagItem tags[4];

        tags[0].ti_Tag  = NP_Entry;
        tags[0].ti_Data = (ULONG)childProc;
        tags[1].ti_Tag  = NP_Name;
        tags[1].ti_Data = (ULONG)"runppc68k M6 child";
        tags[2].ti_Tag  = NP_StackSize;
        tags[2].ti_Data = 8192;
        tags[3].ti_Tag  = TAG_DONE;
        tags[3].ti_Data = 0;

        g_childDone = 0;
        if (!CreateNewProc(tags))
        {
            printf("  CreateNewProc failed: M6.0 not run\n");
            fails++;
        }
        else
        {
            for (i = 0; (i < CHILD_WAIT_TICKS) && (!g_childDone); i++)
            {
                Delay(1);
            }
            if (!g_childDone)
            {
                printf("  the child process did not finish in 10 s: M6.0 not run\n");
                fails++;
            }
            else
            {
                check("M6.0 WaitForPPC from a process that never called RunPPC", (ULONG)g_childRes, PPERR_WAITERR);
            }
        }
    }
    r = WaitForPPC(&pa);
    check("M6.1 WaitForPPC with nothing out: PPERR_WAITERR", (ULONG)r, PPERR_WAITERR);

    bitmaskRound(fn, PPF_ASYNC | PPF_LINEAR, "a", args);
    bitmaskRound(fn, PPF_ASYNC | FLAGS_RESERVED, "b", args);

    runFn(fn, 0, &pa);
    check("M6.7 a normal RunPPC afterwards runs: r3 = 42", pa.PP_Regs[0], 42);

    FreeVec32(fn);
    CloseLibrary((struct Library*)PowerPCBase);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
