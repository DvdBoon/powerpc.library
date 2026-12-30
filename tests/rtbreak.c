/*
 * rtbreak.c -- where a PPC to 68k round trip spends its time.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define _LVOAllocMem     -198
#define _LVOFreeMem      -210
#define _LVOCacheClearU  -636
#define _LVOOpenLibrary  -552
#define _LVOCloseLibrary -414
#define _LVODelay        -198

/* the card: pp_DeviceID and pp_BridgeConfig in the library's base, as tests/killack and tests/rcwlr read them */
#define OFFS_DEVICEID   0x40
#define OFFS_BRIDGECFG  0x44
#define DEVICE_MPC107   0x0004UL
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL
#define DEVICE_HARRIER  0x480BUL

#define IMMR_RCWLR      0x900UL

/* the staging block in PPC RAM: the bootstrap at +0, the payload at +0x80, the name "dos.library" at +0xD0 */
#define STAGE_BYTES     0x100UL
#define PAYLOAD_AT      0x80UL
#define PAYLOAD_SIZE    0x50UL
#define NAME_AT         0xD0UL

/* the helpers, as offsets in the payload */
#define H_EMPTY         0x00UL
#define H_READ          0x10UL
#define H_WRITE         0x20UL
#define H_CARD          0x30UL
#define H_ALU           0x40UL

#define DATA_BYTES      0x10000UL       /* 200 accesses 256 bytes apart span 51,200 */

#define N_WARM          100UL
#define N_ROUND         2000UL
#define N_PRIM          200UL
#define N_PRIMWARM      20UL
#define K_MEM           200UL
#define K_ALU           4000UL

#define N_BUCKETS       8

static const ULONG code68kBoot[13] =
{
    0x48E73022UL, 0x24482400UL, 0x2C780004UL, 0x72024EAEUL,
    0xFF3A4A80UL, 0x67162240UL, 0x26002002UL, 0xE4885380UL,
    0x22DA51C8UL, 0xFFFC4EAEUL, 0xFD842003UL, 0x4CDF440CUL,
    0x4E750000UL,
};

/*
 * The payload, five helpers on 16-byte boundaries; d0 = loop count minus one, a0 = the address.
 *   +0x00 rts
 *   +0x10 loop: move.l (a0),d1 / lea $100(a0),a0 / dbra d0,loop / rts
 *   +0x20 loop: move.l d1,(a0) / lea $100(a0),a0 / dbra d0,loop / rts
 *   +0x30 loop: move.l (a0),d1 / dbra d0,loop / rts
 *   +0x40 loop: add.l d1,d1 / add.l d1,d1 / dbra d0,loop / rts
 * They touch d0, d1 and a0 alone, which the 68k's calling convention leaves free.
 */
static const ULONG code68kPayload[20] =
{
    0x4E750000UL, 0x00000000UL, 0x00000000UL, 0x00000000UL,
    0x221041E8UL, 0x010051C8UL, 0xFFF84E75UL, 0x00000000UL,
    0x208141E8UL, 0x010051C8UL, 0xFFF84E75UL, 0x00000000UL,
    0x221051C8UL, 0xFFFC4E75UL, 0x00000000UL, 0x00000000UL,
    0xD281D281UL, 0x51C8FFFAUL, 0x4E750000UL, 0x00000000UL,
};

/* the thresholds of the histogram, in microseconds */
static const ULONG usThreshold[N_BUCKETS] = { 300, 500, 700, 900, 1200, 2000, 5000, 15000 };

static ULONG g_all[N_ROUND];
static ULONG g_sorted[N_ROUND];
static ULONG g_base[N_PRIM];
static ULONG g_prim[N_PRIM];

/* ticks of the time base in a millisecond: the measured rate, set once the clock has been checked */
static ULONG g_D = 1;

ASMFUNC0(ULONG, tb, "\tmftb\tr3")

static const char* card(ULONG dev)
{
    if (dev == DEVICE_MPC8343E) { return "MPC8343E (K1 or PCI M1)"; }
    if (dev == DEVICE_MPC8314E) { return "MPC8314E (PCIe M1)"; }
    if (dev == DEVICE_HARRIER)  { return "Harrier"; }
    if (dev == DEVICE_MPC107)   { return "MPC107"; }
    return "not known";
}

static void clearArgs(struct PPCArgs* pa)
{
    LONG i;

    for (i = 0; i < (LONG)(sizeof(*pa) / 4); i++)
    {
        ((ULONG*)pa)[i] = 0;
    }
}

/* one 68k library call: PP_Code the base, a6 the base as well (tests/README, the second rule) */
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

static ULONG getInfo1(ULONG tag)
{
    struct TagItem ti[2];

    ti[0].ti_Tag  = tag;
    ti[0].ti_Data = 0xDEADBEEFUL;
    ti[1].ti_Tag  = TAG_END;
    ti[1].ti_Data = 0;
    GetInfo(ti);
    return ti[0].ti_Data;
}

/* n timed calls of the 68k code at code, d0 = k, a0 = ptr; the ticks of each go to out (not when it is 0); 1 if all went well */
static int timeCalls(ULONG code, ULONG k, ULONG ptr, ULONG n, ULONG* out)
{
    struct PPCArgs pa;
    ULONG i, t0, t1;

    for (i = 0; i < n; i++)
    {
        clearArgs(&pa);
        pa.PP_Code           = (APTR)code;
        pa.PP_Offset         = 0;
        pa.PP_Regs[PPREG_A6] = (ULONG)PowerPCBase;
        pa.PP_Regs[PPREG_D0] = k;
        pa.PP_Regs[PPREG_A0] = ptr;
        t0 = tb();
        if (Run68K(&pa) != PPERR_SUCCESS)
        {
            return 0;
        }
        t1 = tb();
        if (out)
        {
            out[i] = t1 - t0;
        }
    }
    return 1;
}

static void sortUL(ULONG* a, ULONG n)
{
    ULONG gap, i, j, v;

    for (gap = n / 2; gap > 0; gap = gap / 2)
    {
        for (i = gap; i < n; i++)
        {
            v = a[i];
            for (j = i; (j >= gap) && (a[j - gap] > v); j = j - gap)
            {
                a[j] = a[j - gap];
            }
            a[j] = v;
        }
    }
}

/* the median of n values; they are copied to g_sorted, which then holds them in order */
static ULONG medianOf(const ULONG* src, ULONG n)
{
    ULONG i;

    for (i = 0; i < n; i++)
    {
        g_sorted[i] = src[i];
    }
    sortUL(g_sorted, n);
    return g_sorted[n / 2];
}

/* ticks to microseconds, whole and tenths, at the measured rate (up to 4,000,000 ticks, more than 100 ms) */
static ULONG usWhole(ULONG t)
{
    if (t > 4000000UL) { t = 4000000UL; }
    return (t * 1000UL) / g_D;
}

static ULONG usTenth(ULONG t)
{
    ULONG x;

    if (t > 4000000UL) { t = 4000000UL; }
    x = (t * 1000UL) % g_D;
    return (x * 10UL) / g_D;
}

/*
 * nanoseconds for one of k operations that took delta ticks together: ticks * 1e6 / g_D, in two parts that
 * each fit 32 bits (the first run clipped delta at 400,000 ticks, which the PCI M1's faster time base
 * passes in the register-only loop: 1505 ns printed for 1719).
 */
static ULONG nsPerOp(ULONG delta, ULONG k)
{
    ULONG whole = delta / k;                /* whole ticks for one */
    ULONG rest  = delta % k;                /* the remainder, in 1/k of a tick */

    return (whole * 1000000UL) / g_D + (rest * 1000000UL) / (k * g_D);
}

static void release(APTR sysBase, ULONG stage, ULONG data, ULONG chip)
{
    if (chip)  { libcall(sysBase, _LVOFreeMem, PAYLOAD_SIZE, 0, chip); }
    if (data)  { libcall(sysBase, _LVOFreeMem, DATA_BYTES, 0, data); }
    if (stage) { libcall(sysBase, _LVOFreeMem, STAGE_BYTES, 0, stage); }
}

/* one operation: 200 empty calls, then 200 calls of the helper doing k of them; the two medians in ticks */
static int measurePrim(ULONG chip, ULONG helper, ULONG k, ULONG ptr, ULONG* baseMed, ULONG* primMed)
{
    if (!timeCalls(chip + H_EMPTY, 0, 0, N_PRIMWARM, 0))             { return 0; }
    if (!timeCalls(chip + H_EMPTY, 0, 0, N_PRIM, g_base))            { return 0; }
    if (!timeCalls(chip + helper, k - 1, ptr, N_PRIMWARM, 0))        { return 0; }
    if (!timeCalls(chip + helper, k - 1, ptr, N_PRIM, g_prim))       { return 0; }
    *baseMed = medianOf(g_base, N_PRIM);
    *primMed = medianOf(g_prim, N_PRIM);
    return 1;
}

static void printOp(const char* what, ULONG k, ULONG baseMed, ULONG primMed, ULONG* nsOut)
{
    ULONG delta = (primMed > baseMed) ? (primMed - baseMed) : 0;
    ULONG ns = nsPerOp(delta, k);

    *nsOut = ns;
    printf("    %-30s %5lu.%03lu us each   (call %lu.%lu us, empty call before %lu.%lu us)\n",
           what, ns / 1000UL, ns % 1000UL,
           usWhole(primMed), usTenth(primMed), usWhole(baseMed), usTenth(baseMed));
}

int main(void)
{
    struct Library* sysBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    struct PPCArgs  pa;
    ULONG dev = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DEVICEID);
    ULONG cfg = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_BRIDGECFG);
    ULONG stage = 0, data = 0, chip = 0, dos, name;
    ULONG i, j, busclock, modelD, ticksCal = 0, ratio100;
    ULONG medEmpty, minT, maxT, sum, p90, p99, medBase, medPrim, nsRead = 0, nsWrite = 0, nsCard = 0, nsAlu = 0;
    ULONG thr[N_BUCKETS], cnt[N_BUCKETS + 1];
    ULONG t0, t1;
    int   hasCard = (((dev == DEVICE_MPC8343E) || (dev == DEVICE_MPC8314E)) && cfg) ? 1 : 0;

    printf("rtbreak -- where a PPC to 68k round trip spends its time (G1)\n\n");
    printf("  card: %s, device id 0x%04lx, the card's registers at 0x%08lx\n", card(dev), dev, cfg);
    fflush(stdout);

    if ((dev != DEVICE_MPC8343E) && (dev != DEVICE_MPC8314E) && (dev != DEVICE_HARRIER) && (dev != DEVICE_MPC107))
    {
        printf("  this card is not one the program knows\n\nINCONCLUSIVE\n");
        return 5;
    }

    /* the staging block and the data region, in PPC RAM (Run68K gives an AllocMem call MEMF_PPC) */
    stage = libcall(sysBase, _LVOAllocMem, STAGE_BYTES, MEMF_PUBLIC | MEMF_CLEAR, 0);
    data  = libcall(sysBase, _LVOAllocMem, DATA_BYTES, MEMF_PUBLIC | MEMF_CLEAR, 0);
    if ((!stage) || (!data))
    {
        printf("  AllocMem on the 68k side failed\n\nINCONCLUSIVE\n");
        release(sysBase, stage, data, 0);
        return 5;
    }
    for (i = 0; i < 13; i++)
    {
        ((volatile ULONG*)stage)[i] = code68kBoot[i];
    }
    for (i = 0; i < 20; i++)
    {
        ((volatile ULONG*)(stage + PAYLOAD_AT))[i] = code68kPayload[i];
    }
    name = stage + NAME_AT;
    ((volatile ULONG*)name)[0] = 0x646F732EUL;                  /* "dos." */
    ((volatile ULONG*)name)[1] = 0x6C696272UL;                  /* "libr" */
    ((volatile ULONG*)name)[2] = 0x61727900UL;                  /* "ary" and the NUL */
    libcall(sysBase, _LVOCacheClearU, 0, 0, 0);

    /* the bootstrap: the helpers into CHIP RAM */
    clearArgs(&pa);
    pa.PP_Code           = (APTR)stage;
    pa.PP_Offset         = 0;
    pa.PP_Regs[PPREG_A6] = (ULONG)PowerPCBase;
    pa.PP_Regs[PPREG_D0] = PAYLOAD_SIZE;
    pa.PP_Regs[PPREG_A0] = stage + PAYLOAD_AT;
    if (Run68K(&pa) != PPERR_SUCCESS)
    {
        printf("  Run68K of the bootstrap failed\n\nFAIL\n");
        release(sysBase, stage, data, 0);
        return 20;
    }
    chip = pa.PP_Regs[PPREG_D0];
    if (!chip)
    {
        printf("  the 68k could not allocate CHIP RAM for its helpers\n\nINCONCLUSIVE\n");
        release(sysBase, stage, data, 0);
        return 5;
    }
    printf("  the helpers: staged in PPC RAM at 0x%08lx, copied by the 68k to CHIP RAM at 0x%08lx\n\n", stage, chip);

    /* the time base against the Amiga's clock */
    busclock = getInfo1(GETINFO_BUSCLOCK);
    modelD   = busclock / 4000UL;
    dos = libcall(sysBase, _LVOOpenLibrary, 0, 0, name);
    if (dos)
    {
        t0 = tb();
        libcall((APTR)dos, _LVODelay, 0, 100, 0);
        t1 = tb();
        libcall(sysBase, _LVOCloseLibrary, 0, 0, dos);
        ticksCal = t1 - t0;
    }
    printf("  TIME BASE. The library's bus clock is %lu, so the time base should tick %lu times a\n"
           "  millisecond (a quarter of the bus clock, as the e300 core's does).\n", busclock, modelD);
    if (ticksCal > 2000UL)
    {
        g_D = ticksCal / 2000UL;
        ratio100 = modelD ? ((g_D * 100UL) / modelD) : 0;
        printf("  dos Delay(100) through Run68K, 2.00 s give or take one tick of 20 ms, took %lu ticks: %lu a\n"
               "  millisecond, %lu percent of the model.\n", ticksCal, g_D, ratio100);
        if ((ratio100 < 90UL) || (ratio100 > 110UL))
        {
            printf("  THE MODEL AND THE CLOCK DISAGREE: every time the library converts on this card is\n"
                   "  scaled by that ratio, and so are the figures it gives.\n");
        }
        printf("  Every time below uses the measured rate.\n\n");
    }
    else
    {
        g_D = modelD ? modelD : 1;
        printf("  the clock could not be measured (dos.library or Delay failed): the model's rate is used.\n\n");
    }

    /* the round trip of an empty helper */
    if ((!timeCalls(chip + H_EMPTY, 0, 0, N_WARM, 0)) || (!timeCalls(chip + H_EMPTY, 0, 0, N_ROUND, g_all)))
    {
        printf("  Run68K of a helper failed\n\nFAIL\n");
        release(sysBase, stage, data, chip);
        return 20;
    }
    sum = 0;
    minT = 0xFFFFFFFFUL;
    maxT = 0;
    for (i = 0; i < N_ROUND; i++)
    {
        sum += g_all[i];
        if (g_all[i] < minT) { minT = g_all[i]; }
        if (g_all[i] > maxT) { maxT = g_all[i]; }
    }
    medEmpty = medianOf(g_all, N_ROUND);
    p90      = g_sorted[(N_ROUND * 90UL) / 100UL];
    p99      = g_sorted[(N_ROUND * 99UL) / 100UL];
    for (j = 0; j < N_BUCKETS; j++)
    {
        thr[j] = (usThreshold[j] * g_D) / 1000UL;
        cnt[j] = 0;
    }
    cnt[N_BUCKETS] = 0;
    for (i = 0; i < N_ROUND; i++)
    {
        for (j = 0; j < N_BUCKETS; j++)
        {
            if (g_all[i] < thr[j]) { break; }
        }
        cnt[j]++;
    }
    printf("  ROUND TRIP of a 68k routine that is just rts: %lu calls after %lu to warm up\n", N_ROUND, N_WARM);
    printf("    minimum %lu.%lu us, median %lu.%lu us, mean %lu.%lu us, 90th %lu.%lu us, 99th %lu.%lu us, maximum %lu.%lu us\n",
           usWhole(minT), usTenth(minT), usWhole(medEmpty), usTenth(medEmpty), usWhole(sum / N_ROUND), usTenth(sum / N_ROUND),
           usWhole(p90), usTenth(p90), usWhole(p99), usTenth(p99), usWhole(maxT), usTenth(maxT));
    printf("    calls by time: under %lu us %lu", usThreshold[0], cnt[0]);
    for (j = 1; j < N_BUCKETS; j++)
    {
        printf(" | to %lu us %lu", usThreshold[j], cnt[j]);
    }
    printf(" | %lu us and over %lu\n\n", usThreshold[N_BUCKETS - 1], cnt[N_BUCKETS]);

    /* what one more operation adds */
    printf("  WHAT ONE OPERATION ADDS to a round trip, as the PPC sees it: the median of %lu calls of a\n"
           "  helper that does it %lu times, minus the median of %lu empty calls just before, over %lu.\n",
           N_PRIM, K_MEM, N_PRIM, K_MEM);
    if (!measurePrim(chip, H_READ, K_MEM, data, &medBase, &medPrim))
    {
        printf("  Run68K of a helper failed\n\nFAIL\n");
        release(sysBase, stage, data, chip);
        return 20;
    }
    printOp("68k read of PPC RAM (PCI)", K_MEM, medBase, medPrim, &nsRead);
    if (!measurePrim(chip, H_WRITE, K_MEM, data, &medBase, &medPrim))
    {
        printf("  Run68K of a helper failed\n\nFAIL\n");
        release(sysBase, stage, data, chip);
        return 20;
    }
    printOp("68k write of PPC RAM (PCI)", K_MEM, medBase, medPrim, &nsWrite);
    if (hasCard)
    {
        if (!measurePrim(chip, H_CARD, K_MEM, cfg + IMMR_RCWLR, &medBase, &medPrim))
        {
            printf("  Run68K of a helper failed\n\nFAIL\n");
            release(sysBase, stage, data, chip);
            return 20;
        }
        printOp("68k read of a card register", K_MEM, medBase, medPrim, &nsCard);
    }
    else
    {
        printf("    68k read of a card register     not measured on this card\n");
    }
    if (!measurePrim(chip, H_ALU, K_ALU, 0, &medBase, &medPrim))
    {
        printf("  Run68K of a helper failed\n\nFAIL\n");
        release(sysBase, stage, data, chip);
        return 20;
    }
    {
        ULONG delta = (medPrim > medBase) ? (medPrim - medBase) : 0;

        nsAlu = nsPerOp(delta, K_ALU);
        printf("    %-30s %5lu ns each, a pass of two adds and a dbra  (call %lu.%lu us, empty call before %lu.%lu us)\n",
               "68k register-only loop", nsAlu, usWhole(medPrim), usTenth(medPrim), usWhole(medBase), usTenth(medBase));
    }
    {
        ULONG f10 = (nsAlu * 10UL) / 8UL;
        ULONG f6  = (nsAlu * 6UL) / 8UL;
        ULONG netRead  = (nsRead  > f10) ? (nsRead  - f10) : 0;
        ULONG netWrite = (nsWrite > f10) ? (nsWrite - f10) : 0;
        ULONG netCard  = (nsCard  > f6)  ? (nsCard  - f6)  : 0;

        printf("\n  NET OF THE HELPERS' OWN FETCH. The helpers run from CHIP RAM, which this Amiga may fetch uncached:\n"
               "  the register-only loop (8 bytes a pass) says a byte of the loop costs %lu ns, and the read and write\n"
               "  loops are 10 bytes a pass, the card loop 6. What one operation costs, with the fetch taken away:\n",
               nsAlu / 8UL);
        printf("    68k read of PPC RAM (PCI)      %5lu.%03lu us each\n", netRead / 1000UL, netRead % 1000UL);
        printf("    68k write of PPC RAM (PCI)     %5lu.%03lu us each\n", netWrite / 1000UL, netWrite % 1000UL);
        if (hasCard)
        {
            printf("    68k read of a card register    %5lu.%03lu us each\n", netCard / 1000UL, netCard % 1000UL);
        }
        if (netRead)
        {
            printf("\n  An empty round trip would hold %lu reads of PPC RAM if it were nothing else (%lu.%lu us / %lu ns).\n",
                   (medEmpty * 1000UL) / ((netRead * g_D) / 1000UL), usWhole(medEmpty), usTenth(medEmpty), netRead);
        }
    }
    printf("  Count the PCI reads and writes the 68k code makes in one call (GortInt, GetMsgFrame, the mirror task,\n"
           "  CreateMsgFrame, SendMsgFrame, FreeMsgFrame) and set them against these costs: what is left is latency.\n");

    release(sysBase, stage, data, chip);
    printf("\nDONE (a measurement: no pass or fail)\n");
    return 0;
}
