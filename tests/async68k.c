/*
 * async68k.c -- Run68K with PPF_ASYNC and WaitFor68K, and Run68K with a NULL PP_Code.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <dos/dos.h>
#include <devices/timer.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define _LVODelay       -198

#ifndef PPERR_MISCERR
#define PPERR_MISCERR   3
#endif

/* this library's Run68KLowLevel, by its jump table entry (see above) */
#define Run68KLowLevel(c, o, a0, a1, d0, d1) \
        PPCLP7(PowerPCBase, -318, ULONG, struct Library*, 3, PowerPCBase, ULONG, 4, (c), \
               LONG, 5, (o), ULONG, 6, (a0), ULONG, 7, (a1), ULONG, 8, (d0), ULONG, 9, (d1))

static int fails;

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-56s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
}

static ULONG msNow(void)
{
    struct timeval t;

    GetSysTimePPC(&t);
    return t.tv_secs * 1000UL + t.tv_micro / 1000UL;
}

static void setDelay(struct PPCArgs* pa, struct Library* dosBase, ULONG ticks, ULONG flags)
{
    LONG i;

    for (i = 0; i < (LONG)(sizeof(*pa) / 4); i++)
    {
        ((ULONG*)pa)[i] = 0;
    }
    pa->PP_Code           = (APTR)dosBase;
    pa->PP_Offset         = _LVODelay;
    pa->PP_Flags          = flags;
    pa->PP_Regs[PPREG_A6] = (ULONG)dosBase;
    pa->PP_Regs[PPREG_D1] = ticks;
}

int main(void)
{
    struct Library* dosBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_DosLib;
    struct PPCArgs  pa, pb, pc;
    ULONG           t0, t1, t2;
    LONG            r;

    /* the output waits in a buffer: while an async call is out, the Run68K of a
     * write to the console returns PPERR_ASYNCERR and the line is lost */
    static char out[8192];

    setvbuf(stdout, out, _IOFBF, sizeof(out));
    printf("async68k -- Run68K with PPF_ASYNC, WaitFor68K, a NULL PP_Code (Q1)\n\n");
    printf("  (a library without Q1 kills this test at check 1)\n");
    fflush(stdout);

    /* 1-6: one async call */
    setDelay(&pa, dosBase, 50, PPF_ASYNC);
    t0 = msNow();
    r  = Run68K(&pa);
    t1 = msNow();
    check("1 Run68K, PPF_ASYNC, Delay(50): PPERR_SUCCESS", (ULONG)r, PPERR_SUCCESS);
    printf("  (it returned after %lu ms)\n", t1 - t0);
    check("2 ... at once, in under 0.5 s", ((t1 - t0) < 500), 1);

    setDelay(&pb, dosBase, 1, 0);
    check("3 a second Run68K while it is out: PPERR_ASYNCERR", (ULONG)Run68K(&pb), PPERR_ASYNCERR);

    r  = WaitFor68K(&pa);
    t2 = msNow();
    check("4 WaitFor68K: PPERR_SUCCESS", (ULONG)r, PPERR_SUCCESS);
    printf("  (it returned %lu ms after the start)\n", t2 - t0);
    check("5 ... once the Delay is over, 0.9 s or more", ((t2 - t0) >= 900), 1);

    check("6 WaitFor68K again, none out: PPERR_WAITERR", (ULONG)WaitFor68K(&pa), PPERR_WAITERR);

    /* 7-9: the library's own wait during an async call */
    setDelay(&pa, dosBase, 5, PPF_ASYNC);
    check("7 Run68K, PPF_ASYNC, Delay(5): PPERR_SUCCESS", (ULONG)Run68K(&pa), PPERR_SUCCESS);

    t0 = msNow();
    Run68KLowLevel((ULONG)dosBase, _LVODelay, 0, 0, 0, 25);
    t1 = msNow();
    printf("  (Run68KLowLevel into Delay(25) took %lu ms)\n", t1 - t0);
    check("8 Run68KLowLevel, Delay(25), returned after 0.4 s or more", ((t1 - t0) >= 400), 1);

    check("9 WaitFor68K: PPERR_SUCCESS, the reply kept for it", (ULONG)WaitFor68K(&pa), PPERR_SUCCESS);

    /* 10: a NULL PP_Code */
    setDelay(&pc, dosBase, 1, 0);
    pc.PP_Code = NULL;
    check("10 Run68K with a NULL PP_Code: PPERR_MISCERR", (ULONG)Run68K(&pc), PPERR_MISCERR);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
