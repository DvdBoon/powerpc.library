/*
 * radeontime.c -- the same PPC code run from the M1's own memory and from the Radeon's memory (ENV:sonnet/AddRadeonMem), and the times.
 */

#include <exec/types.h>
#include <exec/memory.h>
#include <exec/execbase.h>
#include <exec/io.h>
#include <devices/timer.h>
#include <powerpc/powerpc.h>
#include <proto/exec.h>
#include <proto/timer.h>
#include <proto/powerpc.h>

#include <stdio.h>

struct PPCBase *PowerPCBase = NULL;
struct Device *TimerBase = NULL;

#define CODE_ADDS       256
#define CODE_BYTES      ((CODE_ADDS + 1) * 4)
#define CODE_ROOM       (CODE_BYTES + 32)
#define M1_PASSES       10000UL
#define RADEON_PASSES   1000UL

#define OP_ADDI_R5      0x38A50001UL        /* addi r5,r5,1 */
#define OP_ADDI2_R5     0x38A50002UL        /* addi r5,r5,2: the third run's rewritten code */
#define OP_BLR          0x4E800020UL
#define CODE_LINES      33                  /* the code's instruction cache lines */

static const ULONG harnessCode[] =
{
    0x7C0802A6UL, 0x7C6C1B78UL, 0x7C8A2378UL, 0x7EC8B379UL, 0x41820018UL, 0x7D0903A6UL,
    0x7C671B78UL, 0x7C003FACUL, 0x38E70020UL, 0x4200FFF8UL, 0x7C0004ACUL, 0x4C00012CUL,
    0x7D2C42E6UL, 0x7D8903A6UL, 0x4E800421UL, 0x354AFFFFUL, 0x4082FFF4UL, 0x7D6C42E6UL,
    0x7C0803A6UL, 0x7C695850UL, 0x90660000UL, 0x90A60004UL, 0x4E800020UL
};

struct Run
{
    ULONG ticks;        /* PPC time base */
    ULONG count;        /* r5 */
    ULONG eclocks;      /* the 68k's EClock around RunPPC */
    LONG  err;          /* RunPPC */
};

static ULONG eFreq;

static void putCode(ULONG* at, ULONG op)
{
    LONG i;

    for (i = 0; i < CODE_ADDS; i++)
    {
        at[i] = op;
    }
    at[CODE_ADDS] = OP_BLR;
}

/* lines: the code's instruction cache lines the harness invalidates first, 0 for none */
static void runOnce(ULONG* harness, volatile ULONG* result, ULONG code, ULONG passes, ULONG lines, struct Run* r)
{
    struct PPCArgs pa;
    struct EClockVal e0, e1;
    LONG i;

    for (i = 0; i < (LONG)(sizeof(pa) / 4); i++)
    {
        ((ULONG*)&pa)[i] = 0;
    }
    pa.PP_Code    = (APTR)harness;
    pa.PP_Regs[0] = code;               /* r3 */
    pa.PP_Regs[1] = passes;             /* r4 */
    pa.PP_Regs[2] = lines;
    pa.PP_Regs[8] = 0;                  /* r5 */
    pa.PP_Regs[9] = (ULONG)result;      /* r6 */

    result[0] = 0;
    result[1] = 0;
    CacheClearU();

    ReadEClock(&e0);
    r->err = RunPPC(&pa);
    ReadEClock(&e1);

    CacheClearU();
    r->ticks   = result[0];
    r->count   = result[1];
    r->eclocks = e1.ev_lo - e0.ev_lo;
}

/* EClocks to microseconds, without overflowing 32 bits */
static ULONG toMicros(ULONG e)
{
    ULONG kHz = eFreq / 1000;

    return (e / kHz) * 1000 + ((e % kHz) * 1000) / kHz;
}

/* step: what one instruction adds to r5 (1, or 2 for the rewritten code) */
static int report(const char* name, ULONG at, ULONG passes, ULONG step, struct Run* r)
{
    ULONG us = toMicros(r->eclocks);
    ULONG want = passes * CODE_ADDS * step;
    ULONG perPass100 = r->ticks / (passes / 100);      /* ticks per pass, times 100 */
    int ok = (r->err == PPERR_SUCCESS) && (r->count == want);
    const char* word = "ok";

    if (!ok)
    {
        word = "FAIL";
    }
    printf("  %-14s at 0x%08lx: %5lu passes, r5 = %lu (want %lu) %s\n", name, at, passes, r->count, want, word);
    printf("  %-14s %10lu ticks, %lu.%02lu ticks per pass; %lu.%03lu ms by the EClock; RunPPC %ld\n",
           "", r->ticks, perPass100 / 100, perPass100 % 100, us / 1000, us % 1000, r->err);
    return ok;
}

static int run(void)
{
    struct MemHeader* mh;
    ULONG lower = 0, upper = 0, radeonCode = 0, m1Code, ratio10, m1PerPass100, rdPerPass100;
    ULONG *harness = NULL, *m1Room = NULL;
    volatile ULONG* result;
    struct Run m1, rd, rw;
    struct EClockVal ev;
    LONG i;
    int ok = 1;

    Forbid();
    if ((mh = (struct MemHeader*)FindName(&SysBase->MemList, (STRPTR)"radeon memory")))
    {
        lower = (ULONG)mh->mh_Lower;
        upper = (ULONG)mh->mh_Upper;
        radeonCode = (ULONG)Allocate(mh, CODE_ROOM);
    }
    Permit();

    if (!mh)
    {
        printf("  no \"radeon memory\" in the memory list (see tests/radeonmem)\n\nINCONCLUSIVE\n");
        return 5;
    }
    if (!radeonCode)
    {
        printf("  \"radeon memory\" has no %ld bytes free\n\nINCONCLUSIVE\n", (LONG)CODE_ROOM);
        return 5;
    }

    harness = (ULONG*)AllocVec32(sizeof(harnessCode) + 32, MEMF_PUBLIC | MEMF_CLEAR);
    m1Room  = (ULONG*)AllocVec32(CODE_ROOM, MEMF_PUBLIC | MEMF_CLEAR);
    if (!harness || !m1Room ||
        (((ULONG)harness >= lower) && ((ULONG)harness < upper)) ||
        (((ULONG)m1Room >= lower) && ((ULONG)m1Room < upper)))
    {
        printf("  no room for the harness and the code in the M1's own memory\n\nINCONCLUSIVE\n");
        ok = -1;
    }
    else
    {
        for (i = 0; i < (LONG)(sizeof(harnessCode) / 4); i++)
        {
            harness[i] = harnessCode[i];
        }
        result = (volatile ULONG*)&harness[24];         /* 8 bytes after the harness, still in its block */
        m1Code = (ULONG)m1Room;
        putCode((ULONG*)m1Code, OP_ADDI_R5);
        putCode((ULONG*)radeonCode, OP_ADDI_R5);
        CacheClearU();

        eFreq = ReadEClock(&ev);
        printf("  the code: %ld x addi r5,r5,1 and blr, %ld bytes; EClock %lu Hz\n\n", (LONG)CODE_ADDS, (LONG)CODE_BYTES, eFreq);

        runOnce(harness, result, m1Code, M1_PASSES, CODE_LINES, &m1);
        ok &= report("M1 memory", m1Code, M1_PASSES, 1, &m1);
        printf("  the Radeon copy runs now; a crash here means the PPC cannot fetch from that memory\n");
        runOnce(harness, result, radeonCode, RADEON_PASSES, CODE_LINES, &rd);
        ok &= report("Radeon memory", radeonCode, RADEON_PASSES, 1, &rd);

        /* the third run: rewritten by the 68k, run with no invalidate by the harness */
        putCode((ULONG*)radeonCode, OP_ADDI2_R5);
        CacheClearU();
        printf("  the 68k rewrote the Radeon copy as addi r5,r5,2; run again, the harness invalidating nothing\n");
        runOnce(harness, result, radeonCode, RADEON_PASSES, 0, &rw);
        ok &= report("Radeon rewrite", radeonCode, RADEON_PASSES, 2, &rw);
        if (rw.count == RADEON_PASSES * CODE_ADDS)
        {
            printf("  that is the OLD code's count: the instruction cache ran stale code\n");
        }

        m1PerPass100 = m1.ticks / (M1_PASSES / 100);
        rdPerPass100 = rd.ticks / (RADEON_PASSES / 100);
        if (m1PerPass100)
        {
            ratio10 = (rdPerPass100 / m1PerPass100) * 10 + ((rdPerPass100 % m1PerPass100) * 10) / m1PerPass100;
            printf("\n  per pass, the Radeon copy takes %lu.%lu times as long as the M1 copy\n", ratio10 / 10, ratio10 % 10);
        }
        if (toMicros(m1.eclocks))
        {
            printf("  the time base ran about %lu ticks per microsecond (the M1 run against the EClock)\n",
                   m1.ticks / toMicros(m1.eclocks));
        }
    }

    Forbid();
    Deallocate(mh, (APTR)radeonCode, CODE_ROOM);
    Permit();
    if (m1Room)
    {
        FreeVec32(m1Room);
    }
    if (harness)
    {
        FreeVec32(harness);
    }

    if (ok < 0)
    {
        return 5;
    }
    if (!ok)
    {
        printf("\nFAIL\n");
        return 20;
    }
    printf("\nPASS\n");
    return 0;
}

int main(void)
{
    struct timerequest* tr;
    struct MsgPort* port;
    int rc = 5;

    printf("radeontime -- the same PPC code from the M1's memory and from the Radeon's, timed\n\n");
    if (!(PowerPCBase = (struct PPCBase*)OpenLibrary("powerpc.library", 17)))
    {
        printf("  powerpc.library 17 would not open\n\nINCONCLUSIVE\n");
        return 5;
    }
    if ((port = CreateMsgPort()))
    {
        if ((tr = (struct timerequest*)CreateIORequest(port, sizeof(struct timerequest))))
        {
            if (!OpenDevice((STRPTR)TIMERNAME, UNIT_ECLOCK, (struct IORequest*)tr, 0))
            {
                TimerBase = tr->tr_node.io_Device;
                rc = run();
                CloseDevice((struct IORequest*)tr);
            }
            else
            {
                printf("  timer.device would not open\n\nINCONCLUSIVE\n");
            }
            DeleteIORequest((struct IORequest*)tr);
        }
        DeleteMsgPort(port);
    }
    CloseLibrary((struct Library*)PowerPCBase);
    return rc;
}
