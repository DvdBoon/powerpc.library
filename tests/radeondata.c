/*
 * radeondata.c -- the PPC's data speed on the memory of a Radeon (ENV:sonnet/AddRadeonMem) against the M1's own memory.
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

#define BLOCK           0x100000UL          /* 1 MB */
#define LONGS           (BLOCK / 4)
#define SMALL           0x4000UL            /* 16 KB */
#define SMALL_LONGS     (SMALL / 4)
#define M1_PASSES       32UL
#define RADEON_PASSES   1UL
#define SMALL_PASSES    64UL
#define MODE_WRITE      0
#define MODE_READ       1
#define MODE_FLUSH      2
#define RUNS            8

/* lib/libstructs.h: pp_SystemBATs[3] in the library base (see above) */
#define OFFS_IBAT3U     1252
#define OFFS_IBAT3L     1256
#define OFFS_DBAT3U     1260
#define OFFS_DBAT3L     1264
#define BAT_I           0x20

static const ULONG memCode[] =
{
    0x81460000UL, 0x39600000UL, 0x2C050002UL, 0x41820050UL, 0x7D2C42E6UL, 0x7C8903A6UL,
    0x38E3FFFCUL, 0x2C050000UL, 0x40820010UL, 0x95470004UL, 0x4200FFFCUL, 0x48000010UL,
    0x85070004UL, 0x7D6B4214UL, 0x4200FFF8UL, 0x354AFFFFUL, 0x4082FFD4UL, 0x7C0004ACUL,
    0x7D0C42E6UL, 0x7C694050UL, 0x90660004UL, 0x91660008UL, 0x4E800020UL, 0x5488E8FEUL,
    0x7D0903A6UL, 0x7C671B78UL, 0x7C0038ACUL, 0x38E70020UL, 0x4200FFF8UL, 0x7C0004ACUL,
    0x38600000UL, 0x90660004UL, 0x90660008UL, 0x4E800020UL
};

struct Run
{
    const char* name;
    ULONG block;
    ULONG longs;
    ULONG mode;
    ULONG passes;
    ULONG ticks;
    ULONG sum;
    ULONG eclocks;
    LONG  err;
};

static ULONG eFreq;

static void runOnce(ULONG* code, volatile ULONG* par, struct Run* r)
{
    struct PPCArgs pa;
    struct EClockVal e0, e1;
    LONG i;

    for (i = 0; i < (LONG)(sizeof(pa) / 4); i++)
    {
        ((ULONG*)&pa)[i] = 0;
    }
    pa.PP_Code    = (APTR)code;
    pa.PP_Regs[0] = r->block;           /* r3 */
    pa.PP_Regs[1] = r->longs;           /* r4 */
    pa.PP_Regs[8] = r->mode;            /* r5 */
    pa.PP_Regs[9] = (ULONG)par;         /* r6 */

    par[0] = r->passes;
    par[1] = 0;
    par[2] = 0;
    CacheClearU();

    ReadEClock(&e0);
    r->err = RunPPC(&pa);
    ReadEClock(&e1);

    CacheClearU();
    r->ticks   = par[1];
    r->sum     = par[2];
    r->eclocks = e1.ev_lo - e0.ev_lo;
}

/* EClocks to microseconds, without overflowing 32 bits */
static ULONG eToMicros(ULONG e)
{
    ULONG kHz = eFreq / 1000;

    return (e / kHz) * 1000 + ((e % kHz) * 1000) / kHz;
}

/* time base ticks to microseconds, with tpms ticks per millisecond */
static ULONG tToMicros(ULONG t, ULONG tpms)
{
    return (t / tpms) * 1000 + ((t % tpms) * 1000) / tpms;
}

static void setRun(struct Run* r, const char* name, ULONG block, ULONG longs, ULONG mode, ULONG passes)
{
    r->name   = name;
    r->block  = block;
    r->longs  = longs;
    r->mode   = mode;
    r->passes = passes;
}

static const char* side(ULONG lower)
{
    if (lower & BAT_I)
    {
        return "cache-inhibited";
    }
    return "cached";
}

static int run(void)
{
    struct MemHeader* mh;
    ULONG lower = 0, upper = 0, radeonBlock = 0, totalTicks, totalMicros, tpms, us, bytes, want, ratio10;
    ULONG ibatu, ibatl, dbatu, dbatl, mbps10[RUNS];
    ULONG *code = NULL, *m1Block = NULL;
    volatile ULONG* par;
    struct Run runs[RUNS], fl;
    struct EClockVal ev;
    const char* word;
    LONG i;
    int ok = 1;

    ibatu = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_IBAT3U);
    ibatl = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_IBAT3L);
    dbatu = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DBAT3U);
    dbatl = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DBAT3L);
    printf("  BAT3 as the library set it: IBAT3 %08lx %08lx, DBAT3 %08lx %08lx\n", ibatu, ibatl, dbatu, dbatl);
    word = side(ibatl);
    printf("  instruction side %s, ", word);
    word = side(dbatl);
    printf("data side %s\n\n", word);

    Forbid();
    if ((mh = (struct MemHeader*)FindName(&SysBase->MemList, (STRPTR)"radeon memory")))
    {
        lower = (ULONG)mh->mh_Lower;
        upper = (ULONG)mh->mh_Upper;
        radeonBlock = (ULONG)Allocate(mh, BLOCK);
    }
    Permit();

    if (!mh)
    {
        printf("  no \"radeon memory\" in the memory list (see tests/radeonmem)\n\nINCONCLUSIVE\n");
        return 5;
    }
    if (!radeonBlock)
    {
        printf("  \"radeon memory\" has no 1 MB free\n\nINCONCLUSIVE\n");
        return 5;
    }

    code    = (ULONG*)AllocVec32(sizeof(memCode) + 64, MEMF_PUBLIC | MEMF_CLEAR);
    m1Block = (ULONG*)AllocVec32(BLOCK, MEMF_PUBLIC);
    if (!code || !m1Block ||
        (((ULONG)code >= lower) && ((ULONG)code < upper)) ||
        (((ULONG)m1Block >= lower) && ((ULONG)m1Block < upper)))
    {
        printf("  no room for the routine and 1 MB in the M1's own memory\n\nINCONCLUSIVE\n");
        ok = -1;
        goto done;
    }

    for (i = 0; i < (LONG)(sizeof(memCode) / 4); i++)
    {
        code[i] = memCode[i];
    }
    par = (volatile ULONG*)&code[40];           /* 24 bytes after the routine's 136, in its block */
    CacheClearU();

    setRun(&runs[0], "M1 1MB write",      (ULONG)m1Block, LONGS,       MODE_WRITE, M1_PASSES);
    setRun(&runs[1], "M1 1MB read",       (ULONG)m1Block, LONGS,       MODE_READ,  M1_PASSES);
    setRun(&runs[2], "Radeon 1MB write",  radeonBlock,    LONGS,       MODE_WRITE, RADEON_PASSES);
    setRun(&runs[3], "Radeon 1MB read",   radeonBlock,    LONGS,       MODE_READ,  RADEON_PASSES);
    setRun(&runs[4], "M1 16KB write",     (ULONG)m1Block, SMALL_LONGS, MODE_WRITE, SMALL_PASSES);
    setRun(&runs[5], "M1 16KB read",      (ULONG)m1Block, SMALL_LONGS, MODE_READ,  SMALL_PASSES);
    setRun(&runs[6], "Radeon 16KB write", radeonBlock,    SMALL_LONGS, MODE_WRITE, SMALL_PASSES);
    setRun(&runs[7], "Radeon 16KB read",  radeonBlock,    SMALL_LONGS, MODE_READ,  SMALL_PASSES);

    eFreq = ReadEClock(&ev);
    printf("  M1 block 0x%08lx, Radeon block 0x%08lx; EClock %lu Hz\n", (ULONG)m1Block, radeonBlock, eFreq);
    printf("  a crash in a Radeon run means the PPC cannot reach that memory\n\n");

    totalTicks = 0;
    totalMicros = 0;
    for (i = 0; i < RUNS; i++)
    {
        runOnce(code, par, &runs[i]);
        totalTicks  += runs[i].ticks;
        totalMicros += eToMicros(runs[i].eclocks);
    }

    /* the changed lines of the Radeon block out of the data cache before the 68k frees it */
    setRun(&fl, "flush", radeonBlock, LONGS, MODE_FLUSH, 1);
    runOnce(code, par, &fl);
    if (fl.err != PPERR_SUCCESS)
    {
        printf("  the flush of the Radeon block failed: RunPPC %ld\n", fl.err);
        ok = 0;
    }

    if (totalMicros < 1000)
    {
        printf("  the runs took %lu microseconds in all: too short to calibrate\n\nINCONCLUSIVE\n", totalMicros);
        ok = -1;
        goto done;
    }
    tpms = totalTicks / (totalMicros / 1000);
    printf("  time base: %lu ticks per millisecond (all runs against the EClock)\n\n", tpms);
    if (!tpms)
    {
        printf("  the time base did not move\n\nINCONCLUSIVE\n");
        ok = -1;
        goto done;
    }

    for (i = 0; i < RUNS; i++)
    {
        bytes = runs[i].passes * runs[i].longs * 4;
        us = tToMicros(runs[i].ticks, tpms);
        mbps10[i] = 0;
        if (us)
        {
            mbps10[i] = (bytes / us) * 10 + ((bytes % us) * 10) / us;
        }
        us = eToMicros(runs[i].eclocks);
        word = "";
        if (runs[i].mode == MODE_READ)
        {
            want = runs[i].passes * runs[i].longs;
            word = "  sum ok";
            if (runs[i].sum != want)
            {
                word = "  SUM WRONG";
                ok = 0;
            }
        }
        if (runs[i].err != PPERR_SUCCESS)
        {
            ok = 0;
        }
        printf("  %-18s %8lu bytes  %10lu ticks  %4lu.%03lu ms  %5lu.%lu MB/s  RunPPC %ld%s\n",
               runs[i].name, bytes, runs[i].ticks, us / 1000, us % 1000,
               mbps10[i] / 10, mbps10[i] % 10, runs[i].err, word);
    }

    printf("\n");
    for (i = 0; i < RUNS; i += 2)
    {
        if (i == 2 || i == 6)
        {
            continue;
        }
        if (mbps10[i + 2] && mbps10[i + 3])
        {
            word = "16KB";
            if (i == 0)
            {
                word = "1MB";
            }
            ratio10 = (mbps10[i] * 10) / mbps10[i + 2];
            printf("  %-6s writes: the M1's memory %lu.%lu times as fast", word, ratio10 / 10, ratio10 % 10);
            ratio10 = (mbps10[i + 1] * 10) / mbps10[i + 3];
            printf("; reads: %lu.%lu times\n", ratio10 / 10, ratio10 % 10);
        }
    }

done:
    Forbid();
    Deallocate(mh, (APTR)radeonBlock, BLOCK);
    Permit();
    if (m1Block)
    {
        FreeVec32(m1Block);
    }
    if (code)
    {
        FreeVec32(code);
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

    printf("radeondata -- the PPC's write and read speed on the M1's memory and on \"radeon memory\"\n\n");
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
