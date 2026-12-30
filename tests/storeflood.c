/*
 * storeflood.c -- a flood of proxied stores loses none: the PPC waits for a free message frame instead of reusing one still in flight.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <devices/timer.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define _LVOAllocMem    -198        /* :74, d0 byteSize, d1 requirements */
#define _LVOFreeMem     -210        /* :80, a1 memoryBlock, d0 byteSize */

#define CTRL_N          256
#define BURST_N         2000        /* well inside the ring's 4095 slots */
#define BACKLOG_MIN     500         /* a quarter of BURST_N */
#define FLOOD_N         32768       /* eight times the ring */
#define BLOCK_BYTES     (FLOOD_N * 4)

#define VALUE(pass, i)  (0xA5000000UL | ((ULONG)(pass) << 20) | (ULONG)(i))

ASMFUNC2(void, store32, volatile ULONG*, ULONG, "\tstw\tr4,0(r3)")
ASMFUNC1(ULONG, load32, volatile ULONG*, "\tlwz\tr3,0(r3)")

static volatile ULONG sink;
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

static ULONG execCall(LONG lvo, ULONG d0, ULONG d1, ULONG a1)
{
    struct PPCArgs pa;
    LONG           i;

    for (i = 0; i < (LONG)(sizeof(pa) / 4); i++)
    {
        ((ULONG*)&pa)[i] = 0;
    }
    pa.PP_Code           = (APTR)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    pa.PP_Offset         = lvo;
    pa.PP_Regs[PPREG_D0] = d0;
    pa.PP_Regs[PPREG_D1] = d1;
    pa.PP_Regs[PPREG_A1] = a1;
    pa.PP_Regs[PPREG_A6] = (ULONG)pa.PP_Code;
    Run68K(&pa);
    return pa.PP_Regs[PPREG_D0];
}

static ULONG micros(void)
{
    struct timeval t;

    GetSysTimePPC(&t);
    return t.tv_secs * 1000000UL + t.tv_micro;
}

int main(void)
{
    volatile ULONG* block;
    ULONG           i, bad, t0, t1, perLoad, waited, backlog;

    printf("storeflood -- a flood of proxied stores loses none (Q4)\n\n");

    if (!(block = (volatile ULONG*)execCall(_LVOAllocMem, BLOCK_BYTES,
                                            MEMF_PUBLIC | MEMF_CHIP | MEMF_CLEAR, 0)))
    {
        printf("  AllocMem(%ld, MEMF_CHIP) through Run68K failed\n\nFAIL\n", (LONG)BLOCK_BYTES);
        return 20;
    }
    printf("  %ld bytes of chip RAM at 0x%08lx\n\n", (LONG)BLOCK_BYTES, (ULONG)block);

    /* 1, THE CONTROL: the stores, then a load to drain them, then timed loads */
    for (i = 0; i < CTRL_N; i++)
    {
        store32(&block[i], VALUE(1, i));
    }
    sink = load32(&block[0]);
    bad  = 0;
    t0   = micros();
    for (i = 0; i < CTRL_N; i++)
    {
        if (load32(&block[i]) != VALUE(1, i))
        {
            bad++;
        }
    }
    t1      = micros();
    perLoad = (t1 - t0) / CTRL_N;
    if (!perLoad)
    {
        perLoad = 1;
    }
    printf("  one proxied load takes %lu us\n", perLoad);
    check("1  the control's values read back right (wrong ones)", bad, 0);

    /* 2, THE HARNESS: how far a burst outruns the 68k */
    for (i = 0; i < BURST_N; i++)
    {
        store32(&block[i], VALUE(2, i));
    }
    t0      = micros();
    sink    = load32(&block[0]);
    t1      = micros();
    waited  = t1 - t0;
    backlog = (waited > perLoad) ? ((waited - perLoad) / perLoad) : 0;
    printf("\n  after %ld stores the next load waited %lu us: a backlog of %lu or more\n",
           (LONG)BURST_N, waited, backlog);
    check("2  the burst left a backlog of 500 stores or more", (backlog >= BACKLOG_MIN), 1);

    /* 3, THE FLOOD */
    for (i = 0; i < FLOOD_N; i++)
    {
        store32(&block[i], VALUE(3, i));
    }
    bad = 0;
    for (i = 0; i < FLOOD_N; i++)
    {
        if (load32(&block[i]) != VALUE(3, i))
        {
            bad++;
        }
    }
    printf("\n  %ld stores back to back, then read back\n", (LONG)FLOOD_N);
    check("3  the flood's values read back right (wrong ones)", bad, 0);

    execCall(_LVOFreeMem, BLOCK_BYTES, 0, (ULONG)block);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
