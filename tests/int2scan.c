/*
 * int2scan.c -- is a server behind GortInt called at every message interrupt?
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/nodes.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define _LVOAddIntServer -168
#define _LVORemIntServer -174
#define _LVOAllocMem     -198
#define _LVOFreeMem      -210
#define _LVOCopyMem      -624
#define _LVOCacheClearU  -636
#define _LVODelay        -198

#define INT2_PORTS      3               /* hardware/intbits.h INTB_PORTS */

/* the card: pp_DeviceID in the library's base, as tests/rtbreak reads it */
#define OFFS_DEVICEID   0x40
#define DEVICE_MPC107   0x0004UL
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL
#define DEVICE_HARRIER  0x480BUL

/* the CHIP block, a copy of the first CHIP_BYTES of the staging block */
#define CHIP_BYTES      0xC0UL
#define AT_WITNESS      0x00UL
#define AT_READER       0x10UL
#define AT_WALK         0x20UL
#define AT_COUNT        0x80UL
#define AT_NODE         0x90UL
#define AT_NAME         0xB0UL
#define WITNESS_PRI     100

/* the staging block in PPC RAM: the image at 0, the two lists of the chain after it */
#define STAGE_BYTES     0x400UL
#define AT_LIST1        0x100UL
#define AT_LIST2        0x280UL
#define MAX_NODES       16UL
#define ENTRY_BYTES     24UL

#define N_CALLS         1000UL

static const ULONG code68k[32] =
{
    0x52917000UL, 0x4E754E71UL, 0x4E714E71UL, 0x4E714E71UL,
    0x20104E75UL, 0x4E714E71UL, 0x4E714E71UL, 0x4E714E71UL,
    0x48E73032UL, 0x2C780004UL, 0x26002448UL, 0x74004EAEUL,
    0xFF88266EUL, 0x0078200BUL, 0x6738266BUL, 0x00004AABUL,
    0x0000672EUL, 0xB483642AUL, 0x24CB102BUL, 0x00094880UL,
    0x48C024C0UL, 0x41EA0010UL, 0x226B000AUL, 0x20096708UL,
    0x720E14D9UL, 0x57C9FFFCUL, 0x24485282UL, 0x266B0000UL,
    0x60CC4EAEUL, 0xFF822002UL, 0x4CDF4C0CUL, 0x4E754E71UL,
};

ASMFUNC0(ULONG, tb, "\tmftb\tr3")
ASMFUNC1(void, flushLine, ULONG, "\tdcbf\t0,r3\n\tsync")

static ULONG g_failed = 0;
static ULONG g_chip = 0;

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

/*
 * One call to the 68k: code at code + offset (a library base and an LVO, or a routine and 0),
 * a6 as given (tests/README, the second rule). d0 comes back; a failed call is counted.
 */
static ULONG call68k(APTR code, LONG offset, APTR a6, ULONG d0, ULONG d1, ULONG a0, ULONG a1)
{
    struct PPCArgs pa;

    clearArgs(&pa);
    pa.PP_Code           = code;
    pa.PP_Offset         = offset;
    pa.PP_Regs[PPREG_A6] = (ULONG)a6;
    pa.PP_Regs[PPREG_D0] = d0;
    pa.PP_Regs[PPREG_D1] = d1;
    pa.PP_Regs[PPREG_A0] = a0;
    pa.PP_Regs[PPREG_A1] = a1;
    if (Run68K(&pa) != PPERR_SUCCESS)
    {
        g_failed++;
        return 0;
    }
    return pa.PP_Regs[PPREG_D0];
}

static ULONG readCount(void)
{
    return call68k((APTR)(g_chip + AT_READER), 0, (APTR)PowerPCBase, 0, 0, g_chip + AT_COUNT, 0);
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

/* does the name start with prefix, and (whole) end there too */
static int nameIs(const char* name, const char* prefix, int whole)
{
    ULONG k = 0;

    while (prefix[k])
    {
        if (name[k] != prefix[k])
        {
            return 0;
        }
        k++;
    }
    if (whole && name[k])
    {
        return 0;
    }
    return 1;
}

/* the chain into list (PPC RAM) by the 68k walk; printed; the places of Gort and the witness */
static ULONG showChain(const char* when, ULONG list, LONG* gortAt, LONG* witAt)
{
    ULONG n, i, k, node;
    LONG  pri;
    char  name[16];
    const char* shown;
    volatile UBYTE* e;

    *gortAt = -1;
    *witAt  = -1;
    n = call68k((APTR)(g_chip + AT_WALK), 0, (APTR)PowerPCBase, MAX_NODES, 0, list, 0);
    if (g_failed)
    {
        return 0;
    }
    for (k = 0; k < MAX_NODES * ENTRY_BYTES; k += 32)
    {
        flushLine(list + k);
    }
    printf("  exec's INT2 server chain %s, in the order exec calls it: %lu servers\n", when, n);
    for (i = 0; i < n; i++)
    {
        e    = (volatile UBYTE*)(list + i * ENTRY_BYTES);
        node = *(volatile ULONG*)e;
        pri  = *(volatile LONG*)(e + 4);
        for (k = 0; k < 15; k++)
        {
            name[k] = (char)e[8 + k];
        }
        name[15] = 0;
        shown = name;
        if (!name[0])
        {
            shown = "(no name)";
        }
        printf("    %4ld  %-16s node 0x%08lx\n", pri, shown, node);
        if ((*gortAt < 0) && nameIs(name, "Gort", 0))
        {
            *gortAt = (LONG)i;
        }
        if ((*witAt < 0) && nameIs(name, "int2scan", 1))
        {
            *witAt = (LONG)i;
        }
    }
    if (n >= MAX_NODES)
    {
        printf("    (the list stops at %lu)\n", MAX_NODES);
    }
    fflush(stdout);
    return n;
}

int main(void)
{
    struct Library* sysBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    struct Library* dosBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_DosLib;
    ULONG dev = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DEVICEID);
    ULONG stage, k, i, v, prev, d, hits = 0, multi = 0, extra = 0, maxD = 0, done = 0;
    ULONG c0, c1, idle, tIdle, t0, t1, tLoop, perMs, ms10Idle, ms10Loop, us10Call, expect;
    ULONG after0, after1, still, added = 0, verdict, failBefore;
    LONG  gort1 = -1, wit1 = -1, gort2 = -1, wit2 = -1;
    volatile UWORD* node;
    volatile ULONG* img;

    printf("int2scan -- is a server behind GortInt called at every message interrupt (Q12)\n\n");
    printf("  card: %s, device id 0x%04lx\n", card(dev), dev);
    fflush(stdout);

    /* the CHIP block for the 68k code and the witness, the staging block in PPC RAM */
    g_chip = call68k(sysBase, _LVOAllocMem, sysBase, CHIP_BYTES, MEMF_CHIP | MEMF_PUBLIC | MEMF_CLEAR, 0, 0);
    stage  = call68k(sysBase, _LVOAllocMem, sysBase, STAGE_BYTES, MEMF_PUBLIC | MEMF_CLEAR, 0, 0);
    if (g_failed || (!g_chip) || (!stage))
    {
        printf("  AllocMem on the 68k side failed (CHIP 0x%08lx, staging 0x%08lx)\n\nINCONCLUSIVE\n", g_chip, stage);
        if (g_chip) { call68k(sysBase, _LVOFreeMem, sysBase, CHIP_BYTES, 0, 0, g_chip); }
        if (stage)  { call68k(sysBase, _LVOFreeMem, sysBase, STAGE_BYTES, 0, 0, stage); }
        return 5;
    }

    /* the image: the code, the count (0), the Interrupt node, the name */
    img = (volatile ULONG*)stage;
    for (k = 0; k < 32; k++)
    {
        img[k] = code68k[k];
    }
    img[AT_COUNT / 4] = 0;
    node = (volatile UWORD*)(stage + AT_NODE);
    node[0] = 0;                                    /* ln_Succ */
    node[1] = 0;
    node[2] = 0;                                    /* ln_Pred */
    node[3] = 0;
    node[4] = (UWORD)((NT_INTERRUPT << 8) | (WITNESS_PRI & 0xFF));     /* ln_Type, ln_Pri */
    node[5] = (UWORD)((g_chip + AT_NAME) >> 16);    /* ln_Name */
    node[6] = (UWORD)((g_chip + AT_NAME) & 0xFFFF);
    node[7] = (UWORD)((g_chip + AT_COUNT) >> 16);   /* is_Data */
    node[8] = (UWORD)((g_chip + AT_COUNT) & 0xFFFF);
    node[9] = (UWORD)((g_chip + AT_WITNESS) >> 16); /* is_Code */
    node[10] = (UWORD)((g_chip + AT_WITNESS) & 0xFFFF);
    img[AT_NAME / 4]     = 0x696E7432UL;            /* "int2" */
    img[AT_NAME / 4 + 1] = 0x7363616EUL;            /* "scan" */
    img[AT_NAME / 4 + 2] = 0;
    for (k = 0; k < CHIP_BYTES; k += 32)
    {
        flushLine(stage + k);
    }
    call68k(sysBase, _LVOCopyMem, sysBase, CHIP_BYTES, 0, stage, g_chip);
    call68k(sysBase, _LVOCacheClearU, sysBase, 0, 0, 0, 0);
    if (g_failed)
    {
        printf("  a Run68K call failed while the code was set up\n\nFAIL\n");
        return 20;
    }
    printf("  the 68k code and the witness in CHIP RAM at 0x%08lx, its count at 0x%08lx\n\n", g_chip, g_chip + AT_COUNT);

    /* 1. the chain before and after the witness goes on */
    showChain("before", stage + AT_LIST1, &gort1, &wit1);
    call68k(sysBase, _LVOAddIntServer, sysBase, INT2_PORTS, 0, 0, g_chip + AT_NODE);
    if (!g_failed)
    {
        added = 1;
        printf("\n");
        showChain("with the witness", stage + AT_LIST2, &gort2, &wit2);
    }

    if ((!g_failed) && (gort2 >= 0) && (wit2 > gort2))
    {
        /* 2. the idle count over one second */
        c0 = readCount();
        t0 = tb();
        call68k(dosBase, _LVODelay, dosBase, 0, 50, 0, 0);
        c1 = readCount();
        t1 = tb();
        idle  = c1 - c0;
        tIdle = t1 - t0;

        /* 3. the calls */
        prev = readCount();
        t0 = tb();
        for (i = 0; i < N_CALLS; i++)
        {
            v = readCount();
            if (g_failed)
            {
                break;
            }
            d = v - prev;
            if (d >= 1)
            {
                hits++;
            }
            if (d >= 2)
            {
                multi++;
                extra += d - 1;
            }
            if (d > maxD)
            {
                maxD = d;
            }
            prev = v;
            done++;
        }
        t1 = tb();
        tLoop = t1 - t0;

        perMs = getInfo1(GETINFO_BUSCLOCK) / 4000UL;
        if (perMs < 10)
        {
            perMs = 10;
        }
        ms10Idle = tIdle / (perMs / 10UL);
        ms10Loop = tLoop / (perMs / 10UL);
        us10Call = 0;
        if (done)
        {
            us10Call = (tLoop / done) * 10000UL / perMs;
        }
        expect = 0;
        if (tIdle >= 1000UL)
        {
            expect = (idle * (tLoop / 1000UL)) / (tIdle / 1000UL);
        }
        printf("\n  idle: the witness ran %lu times in %lu.%lu ms of dos Delay(50) (with Q12 two of them are\n"
               "  this program's own calls)\n", idle, ms10Idle / 10UL, ms10Idle % 10UL);
        printf("  the calls: %lu of %lu in %lu.%lu ms, %lu.%lu us a call (the time base at the model's %lu a ms)\n",
               done, N_CALLS, ms10Loop / 10UL, ms10Loop % 10UL, us10Call / 10UL, us10Call % 10UL, perMs);
        printf("  the witness's count went up in %lu of them; in %lu by more than one (%lu more INT2 entries,\n"
               "  the most in one call %lu); entries of other sources expected in the loop from the idle count: %lu\n",
               hits, multi, extra, maxD, expect);
        fflush(stdout);
    }

    /* 4. off the chain, and the count must stand still */
    still = 1;
    if (added)
    {
        failBefore = g_failed;
        call68k(sysBase, _LVORemIntServer, sysBase, INT2_PORTS, 0, 0, g_chip + AT_NODE);
        after0 = readCount();
        after1 = readCount();
        still  = 0;
        if ((g_failed == failBefore) && (after1 == after0))
        {
            still = 1;
        }
        printf("\n  the witness taken off the chain: its count %lu, then %lu\n", after0, after1);
    }
    if (still)
    {
        call68k(sysBase, _LVOFreeMem, sysBase, CHIP_BYTES, 0, 0, g_chip);
    }
    else
    {
        printf("  ITS COUNT STILL MOVES: the CHIP block at 0x%08lx is left allocated\n", g_chip);
    }
    call68k(sysBase, _LVOFreeMem, sysBase, STAGE_BYTES, 0, 0, stage);

    /* the verdict */
    if (g_failed)
    {
        printf("\n  %lu Run68K calls failed\n\nFAIL\n", g_failed);
        return 20;
    }
    if ((gort2 < 0) || (wit2 < 0))
    {
        printf("\n  \"Gort\" or the witness is not on exec's INT2 chain as listed\n\nINCONCLUSIVE\n");
        return 5;
    }
    if (wit2 < gort2)
    {
        printf("\n  the witness stands ahead of \"Gort\", so it says nothing about GortInt's answer\n\nINCONCLUSIVE\n");
        return 5;
    }
    if (done == 0)
    {
        printf("\n  no call was measured\n\nINCONCLUSIVE\n");
        return 5;
    }
    verdict = 5;
    if ((hits * 100UL) >= (done * 98UL))
    {
        verdict = 0;
    }
    else if ((hits * 2UL) < done)
    {
        verdict = 20;
    }
    if (verdict == 0)
    {
        printf("\n  exec went on past GortInt at the message interrupts\n\nPASS\n");
        return 0;
    }
    if (verdict == 20)
    {
        printf("\n  exec stopped at GortInt at the message interrupts: the servers behind it went uncalled\n\nFAIL\n");
        return 20;
    }
    printf("\n  between the two marks (98 and 50 percent of the calls)\n\nINCONCLUSIVE\n");
    return 5;
}
