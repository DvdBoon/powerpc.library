/*
 * zenwatch.c -- the vertical-blank pick-up on the K1 and the M1s: what it finds at each blank, and whether it serves frames while GortInt is serving them.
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
#define _LVOCloseLibrary -414
#define _LVOOpenLibrary  -552
#define _LVOCopyMem      -624
#define _LVOCacheClearU  -636

#define _LVOPrm_FindBoardTagList -30
#define _LVOPrm_ReadConfigWord   -48
#define _LVOPrm_ReadConfigByte   -54
#define PRM_Vendor      0x6EDA0000UL    /* pci-sdk/include/libraries/prometheus.h */
#define PRM_Device      0x6EDA0001UL

#define INT_PORTS       3               /* hardware/intbits.h INTB_PORTS */
#define INT_VERTB       5               /* INTB_VERTB */

/* the library's base */
#define OFFS_DEVICEID   0x40
#define OFFS_BRIDGECFG  0x44
#define OFFS_PPCMEMBASE 0x60
#define OFFS_NUMRUN68K  0x430

/* lib/constants.h, lib/libstructs.h */
#define VENDOR_FREESCALE 0x1957UL
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL
#define FIFO_END        0x3C0000UL
#define KF_MIOPT        0x04UL
#define KF_MIOPH        0x24UL
#define IMMR_OMISR      0x8030UL
#define IMMR_PEX_OMBCR  0x9B20UL
#define IMMR_PEX_HIER   0x9BA0UL
#define IMMR_PEX_HISR   0x9BA4UL
#define OMISR_OM0I      0x01000000UL    /* IMMR_OMISR_OM0I, as the 68k reads it */
#define PEX_HISR_OMB    0x00040000UL    /* bit 10 of the little-endian register, as read */
#define PEX_HIER_OMBIE  0x00040000UL

/* the CHIP block: the code, the settings, the counts, the nodes, the names */
#define AT_A            0x000UL
#define AT_MARK         0x020UL
#define AT_B            0x030UL
#define AT_PRE          0x040UL
#define AT_POST         0x0E0UL
#define AT_READ         0x110UL
#define AT_PAIR         0x114UL
#define AT_FIND         0x120UL
#define CODE_LONGS      88UL
#define P_FLAGADDR      0x160UL
#define P_FLAGMASK      0x164UL
#define P_READYADDR     0x168UL
#define P_FIFOADDR      0x16CUL
#define P_RUN68K        0x170UL
#define P_TBHI          0x174UL
#define P_TBLO          0x178UL
#define P_MAGIC         0x17CUL
#define P_DEVICE        0x180UL
#define C_I2ENT         0x190UL
#define C_I2PEND        0x194UL
#define C_I2MARK        0x198UL
#define C_I2LATE        0x19CUL
#define C_VBBLANK       0x1A0UL
#define C_VBWAIT        0x1A4UL
#define C_VBWPEND       0x1A8UL
#define C_VBWCLEAR      0x1ACUL
#define C_VBWCLRRDY     0x1B0UL
#define C_VBSTILL       0x1B4UL
#define C_VBWIN         0x1B8UL
#define C_VBWINWAIT     0x1BCUL
#define C_VBNEST        0x1C0UL
#define AT_NODE_A       0x1E0UL
#define AT_NODE_MARK    0x200UL
#define AT_NODE_B       0x220UL
#define AT_NODE_PRE     0x240UL
#define AT_NODE_POST    0x260UL
#define AT_NAME_A       0x280UL
#define AT_NAME_MARK    0x290UL
#define AT_NAME_B       0x2A0UL
#define AT_NAME_PRE     0x2B0UL
#define AT_NAME_POST    0x2C0UL
#define NAME_NODE       15UL            /* the node-name slots are 16 bytes apart */
#define BLOCK_BYTES     0x2D0UL
#define MAGIC           0x5A454E31UL    /* "ZEN1" */

#define PRI_A           125
#define PRI_MARK        111
#define PRI_B           109
#define PRI_PRE         100
#define PRI_POST        (-60)

/* the staging block in PPC RAM: the image, a read-back of an installed block, prometheus' name and tags */
#define AT_IMAGE        0x000UL
#define AT_BACK         0x300UL
#define AT_PRMNAME      0x5E0UL
#define NAME_PRM        31UL            /* prometheus' name slot: 32 bytes, up to AT_TAGS */
#define AT_TAGS         0x600UL
#define STAGE_BYTES     0x620UL

static const ULONG code68k[CODE_LONGS] =
{
    0x2F0852A9UL, 0x01902069UL, 0x01602010UL, 0xC0A90164UL,
    0x670452A9UL, 0x0194205FUL, 0x70004E75UL, 0x4E714E71UL,
    0x52A90198UL, 0x70012340UL, 0x01CC7000UL, 0x4E754E71UL,
    0x52A9019CUL, 0x42A901CCUL, 0x70004E75UL, 0x4E714E71UL,
    0x48E720A0UL, 0x42A901D4UL, 0x52A901A0UL, 0x4AA901CCUL,
    0x670452A9UL, 0x01B82469UL, 0x016C222AUL, 0x0004242AUL,
    0x0024B481UL, 0x675852A9UL, 0x01A44AA9UL, 0x01C8670AUL,
    0xB2A901C4UL, 0x660452A9UL, 0x01B42341UL, 0x01C47401UL,
    0x234201C8UL, 0x4AA901CCUL, 0x670C52A9UL, 0x01BC2341UL,
    0x01D02342UL, 0x01D42069UL, 0x01602010UL, 0xC0A90164UL,
    0x670652A9UL, 0x01A8601AUL, 0x52A901ACUL, 0x20290168UL,
    0x67102040UL, 0x4A90670AUL, 0x52A901B0UL, 0x600442A9UL,
    0x01C84CDFUL, 0x05047000UL, 0x4E754E71UL, 0x4E714E71UL,
    0x4E714E71UL, 0x4E714E71UL, 0x4E714E71UL, 0x4E714E71UL,
    0x4AA901D4UL, 0x671A42A9UL, 0x01D42F0AUL, 0x2469016CUL,
    0x202A0004UL, 0x245FB0A9UL, 0x01D06704UL, 0x52A901C0UL,
    0x70004E75UL, 0x4E714E71UL, 0x4E714E71UL, 0x4E714E71UL,
    0x20104E75UL, 0x20280004UL, 0x22280024UL, 0x4E754E71UL,
    0x48E70022UL, 0x2C780004UL, 0x24484EAEUL, 0xFF88206EUL,
    0x00782008UL, 0x6708224AUL, 0x4EAEFEECUL, 0x60027000UL,
    0x24404EAEUL, 0xFF82200AUL, 0x4CDF4400UL, 0x4E754E71UL,
    0x4E714E71UL, 0x4E714E71UL, 0x4E714E71UL, 0x4E714E71UL,
};

ASMFUNC0(ULONG, tbl, "\tmftb\tr3")
ASMFUNC0(ULONG, tbu, "\tmftbu\tr3")
ASMFUNC1(void, flushLine, ULONG, "\tdcbf\t0,r3\n\tsync")

static ULONG g_failed = 0;
static ULONG g_d1 = 0;                  /* d1 of the last call to the 68k (0 if it failed) */
static ULONG g_fresh = 0;               /* this run's CHIP block: its reader and finder */

static const char* card(ULONG dev)
{
    if (dev == DEVICE_MPC8343E) { return "MPC8343E (K1 or PCI M1)"; }
    if (dev == DEVICE_MPC8314E) { return "MPC8314E (PCIe M1)"; }
    return "not a K1 or an M1";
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
 * a6 as given (tests/README, the second rule). d0 comes back and d1 goes to g_d1 (the library's
 * 68k glue stores d0-a6 back into PP_Regs, lib/functions68k.s xBack); a failed call is counted.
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
        g_d1 = 0;
        return 0;
    }
    g_d1 = pa.PP_Regs[PPREG_D1];
    return pa.PP_Regs[PPREG_D0];
}

/* a longword as the 68k reads it (the card's registers, the queue in PPC RAM) */
static ULONG read68k(ULONG addr)
{
    return call68k((APTR)(g_fresh + AT_READ), 0, (APTR)PowerPCBase, 0, 0, addr, 0);
}

static ULONG getInfo1(ULONG tag)
{
    struct TagItem ti[2];

    ti[0].ti_Tag  = tag;
    ti[0].ti_Data = 0;
    ti[1].ti_Tag  = TAG_END;
    ti[1].ti_Data = 0;
    GetInfo(ti);
    return ti[0].ti_Data;
}

static void flushRange(ULONG a, ULONG len)
{
    ULONG e = a + len;

    for (a = a & ~31UL; a < e; a += 32)
    {
        flushLine(a);
    }
}

static void readTB(ULONG* hi, ULONG* lo)
{
    ULONG u1, l, u2;

    do
    {
        u1 = tbu();
        l  = tbl();
        u2 = tbu();
    } while (u1 != u2);
    *hi = u1;
    *lo = l;
}

/* a name and its terminating zero, cut at max characters (NAME_NODE, NAME_PRM: the slot less one) */
static void putName(ULONG at, const char* s, ULONG max)
{
    ULONG k = 0;

    while (s[k] && (k < max))
    {
        *(volatile UBYTE*)(at + k) = (UBYTE)s[k];
        k++;
    }
    *(volatile UBYTE*)(at + k) = 0;
}

/* an exec Interrupt node in the image (22 bytes, 2-aligned): node at img + at, data the block */
static void putNode(ULONG img, ULONG at, LONG pri, ULONG blockAddr, ULONG codeAt, ULONG nameAt)
{
    volatile UWORD* n = (volatile UWORD*)(img + at);

    n[0]  = 0;                                          /* ln_Succ */
    n[1]  = 0;
    n[2]  = 0;                                          /* ln_Pred */
    n[3]  = 0;
    n[4]  = (UWORD)((NT_INTERRUPT << 8) | ((ULONG)pri & 0xFF));         /* ln_Type, ln_Pri */
    n[5]  = (UWORD)((blockAddr + nameAt) >> 16);        /* ln_Name */
    n[6]  = (UWORD)((blockAddr + nameAt) & 0xFFFF);
    n[7]  = (UWORD)(blockAddr >> 16);                   /* is_Data: the block */
    n[8]  = (UWORD)(blockAddr & 0xFFFF);
    n[9]  = (UWORD)((blockAddr + codeAt) >> 16);        /* is_Code */
    n[10] = (UWORD)((blockAddr + codeAt) & 0xFFFF);
}

static const char* setClear(ULONG v)
{
    if (v)
    {
        return "set";
    }
    return "clear";
}

/* the card's interrupt set-up, read only */
static void showSetup(ULONG stage, ULONG dev, ULONG cfg, ULONG fifo)
{
    struct Library* sysBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    ULONG prm, board, cmd, sts, pin, p, id, nxt, n, msiAt = 0, msiCtl = 0, nCaps = 0;
    ULONG caps[16];
    ULONG hier, hisr, ombcr, omisr, tail, head;
    const char* s;
    const char* t;
    const char* u;
    volatile ULONG* tags;

    printf("  the card's interrupt set-up (read only):\n");
    s = "prometheus.library";
    putName(stage + AT_PRMNAME, s, NAME_PRM);
    tags = (volatile ULONG*)(stage + AT_TAGS);
    tags[0] = PRM_Vendor;
    tags[1] = VENDOR_FREESCALE;
    tags[2] = PRM_Device;
    tags[3] = dev;
    tags[4] = TAG_END;
    tags[5] = 0;
    flushRange(stage + AT_PRMNAME, 0x40);
    prm = call68k(sysBase, _LVOOpenLibrary, sysBase, 0, 0, 0, stage + AT_PRMNAME);
    board = 0;
    if (prm)
    {
        board = call68k((APTR)prm, _LVOPrm_FindBoardTagList, (APTR)prm, 0, 0, 0, stage + AT_TAGS);
    }
    if (board)
    {
        cmd = call68k((APTR)prm, _LVOPrm_ReadConfigWord, (APTR)prm, 0x04, 0, board, 0) & 0xFFFFUL;
        sts = call68k((APTR)prm, _LVOPrm_ReadConfigWord, (APTR)prm, 0x06, 0, board, 0) & 0xFFFFUL;
        pin = call68k((APTR)prm, _LVOPrm_ReadConfigByte, (APTR)prm, 0x3D, 0, board, 0) & 0xFFUL;
        if (sts & 0x0010UL)
        {
            p = call68k((APTR)prm, _LVOPrm_ReadConfigByte, (APTR)prm, 0x34, 0, board, 0) & 0xFCUL;
            for (n = 0; (p >= 0x40UL) && (n < 16UL); n++)
            {
                id  = call68k((APTR)prm, _LVOPrm_ReadConfigByte, (APTR)prm, p, 0, board, 0) & 0xFFUL;
                nxt = call68k((APTR)prm, _LVOPrm_ReadConfigByte, (APTR)prm, p + 1, 0, board, 0) & 0xFCUL;
                caps[nCaps] = (id << 8) | p;
                nCaps++;
                if ((id == 0x05UL) && (msiAt == 0))
                {
                    msiAt  = p;
                    msiCtl = call68k((APTR)prm, _LVOPrm_ReadConfigWord, (APTR)prm, p + 2, 0, board, 0) & 0xFFFFUL;
                }
                p = nxt;
            }
        }
        s = setClear(cmd & 0x0400UL);
        t = setClear(sts & 0x0008UL);
        printf("    PCI Command 0x%04lx: Interrupt Disable (bit 10) %s; Status 0x%04lx: Interrupt Status (bit 3) %s;\n"
               "    Interrupt Pin 0x%02lx\n", cmd, s, sts, t, pin);
        printf("    capabilities (id at offset):");
        if (nCaps == 0)
        {
            printf(" none listed");
        }
        for (n = 0; n < nCaps; n++)
        {
            id = caps[n] >> 8;
            p  = caps[n] & 0xFFUL;
            printf(" 0x%02lx at 0x%02lx", id, p);
        }
        printf("\n");
        if (msiAt)
        {
            s = setClear(msiCtl & 0x0001UL);
            printf("    MSI at 0x%02lx: Message Control 0x%04lx, MSI Enable (bit 0) %s\n", msiAt, msiCtl, s);
        }
        else
        {
            printf("    MSI: no MSI capability in the list\n");
        }
    }
    else if (prm)
    {
        printf("    prometheus.library has no board 0x%04lx:0x%04lx (a Mediator, or not found)\n", VENDOR_FREESCALE, dev);
    }
    else
    {
        printf("    prometheus.library does not open\n");
    }
    if (prm)
    {
        call68k(sysBase, _LVOCloseLibrary, sysBase, 0, 0, 0, prm);
    }

    if (dev == DEVICE_MPC8314E)
    {
        hier  = read68k(cfg + IMMR_PEX_HIER);
        hisr  = read68k(cfg + IMMR_PEX_HISR);
        ombcr = read68k(cfg + IMMR_PEX_OMBCR);
        s = setClear(hier & PEX_HIER_OMBIE);
        t = setClear(hisr & PEX_HISR_OMB);
        u = setClear(ombcr);
        printf("    as the 68k reads them: PEX_HIER 0x%08lx (OMBIE %s), PEX_HISR 0x%08lx (OMB %s),\n"
               "    PEX_OMBCR 0x%08lx (READY %s)\n", hier, s, hisr, t, ombcr, u);
    }
    else
    {
        omisr = read68k(cfg + IMMR_OMISR);
        s = setClear(omisr & OMISR_OM0I);
        printf("    as the 68k reads it: OMISR 0x%08lx (OM0I %s)\n", omisr, s);
    }
    /* both in one call (+0x114 reads KF_MIOPT into d0 and KF_MIOPH into d1): each call posts a frame */
    tail = call68k((APTR)(g_fresh + AT_PAIR), 0, (APTR)PowerPCBase, 0, 0, fifo, 0);
    head = g_d1;
    s = "empty";
    if (tail != head)
    {
        s = "a message waits";
    }
    printf("    the outgoing queue: tail 0x%08lx, head 0x%08lx (%s)\n\n", tail, head, s);
    fflush(stdout);
}

/* hundredths: part of whole, as a percentage with one decimal, into *i and *f */
static void pct(ULONG part, ULONG whole, ULONG* i, ULONG* f)
{
    ULONG t = 0;

    if (whole)
    {
        t = (ULONG)(((double)part * 1000.0) / (double)whole + 0.5);
    }
    *i = t / 10UL;
    *f = t % 10UL;
}

static ULONG perSec(ULONG count, ULONG ms10)
{
    if (ms10 == 0)
    {
        return 0;
    }
    return (ULONG)(((double)count * 10000.0) / (double)ms10 + 0.5);
}

/* the counts of the block read back into back; the verdict on Q10: 0 PASS, 20 FAIL, 5 INCONCLUSIVE */
static ULONG showCounts(ULONG back, ULONG dev)
{
    ULONG v[32];
    ULONG k, hi, lo, dHi, dLo, perMs, ms10, calls, run68k;
    ULONG pi, pf, rate, ended, open, verdict;
    const char* s;

    for (k = 0; k < 32; k++)
    {
        v[k] = *(volatile ULONG*)(back + C_I2ENT + 4 * k);
    }
    readTB(&hi, &lo);
    dHi = hi - *(volatile ULONG*)(back + P_TBHI);
    dLo = lo - *(volatile ULONG*)(back + P_TBLO);
    if (lo < *(volatile ULONG*)(back + P_TBLO))
    {
        dHi = dHi - 1;
    }
    perMs = getInfo1(GETINFO_BUSCLOCK) / 4000UL;
    if (perMs < 10)
    {
        perMs = 10;
    }
    ms10 = (ULONG)((((double)dHi * 4294967296.0) + (double)dLo) * 10.0 / (double)perMs);
    run68k = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_NUMRUN68K);
    calls  = run68k - *(volatile ULONG*)(back + P_RUN68K);
    rate   = perSec(calls, ms10);
    printf("  since \"zenwatch\": %lu.%lu s (the time base at the model's %lu a ms), %lu calls to the 68k\n"
           "  (pp_NumRun68k), %lu a second\n", ms10 / 10000UL, (ms10 / 1000UL) % 10UL, perMs, calls, rate);

#define V(off) v[((off) - C_I2ENT) / 4]
    rate = perSec(V(C_I2ENT), ms10);
    pct(V(C_I2PEND), V(C_I2ENT), &pi, &pf);
    printf("\n  INT2: %lu entries (%lu a second); with the card's flag set at the entry: %lu (%lu.%lu %%)\n",
           V(C_I2ENT), rate, V(C_I2PEND), pi, pf);
    ended = 0;
    if (V(C_I2ENT) > V(C_I2MARK))
    {
        ended = V(C_I2ENT) - V(C_I2MARK);
    }
    printf("  walks that reached GortInt (MARK, 111): %lu; got past it (B, 109): %lu; ended before it: %lu\n",
           V(C_I2MARK), V(C_I2LATE), ended);

    rate  = perSec(V(C_VBBLANK), ms10);
    pct(V(C_VBWAIT), V(C_VBBLANK), &pi, &pf);
    printf("\n  vertical blanks: %lu (%lu a second); with a message waiting: %lu (%lu.%lu %%)\n",
           V(C_VBBLANK), rate, V(C_VBWAIT), pi, pf);
    s = "OMISR[OM0I]";
    if (dev == DEVICE_MPC8314E)
    {
        s = "PEX_HISR[OMB]";
    }
    printf("    of those, the card's flag (%s) set: %lu -- GortInt's to serve (ZenInt before Q11 A\n"
           "      took them on the PCIe M1)\n", s, V(C_VBWPEND));
    printf("    the flag clear: %lu -- ZenInt serves these", V(C_VBWCLEAR));
    if (dev == DEVICE_MPC8314E)
    {
        printf("; with READY set: %lu", V(C_VBWCLRRDY));
    }
    printf("\n    still waiting at the next blank, the tail unmoved: %lu\n", V(C_VBSTILL));

    printf("\n  Q10, blanks inside the INT2 walk at GortInt: %lu; with a message waiting: %lu;\n"
           "  ZenInt took frames during them: %lu\n", V(C_VBWIN), V(C_VBWINWAIT), V(C_VBNEST));
    fflush(stdout);

    /* MARK and B count the same walks, give or take the one a read or a removal falls into */
    open = V(C_I2MARK) - V(C_I2LATE);
    if (V(C_I2LATE) > V(C_I2MARK))
    {
        open = V(C_I2LATE) - V(C_I2MARK);
    }
    verdict = 5;
    if (open > 2UL)
    {
        printf("  MARK and B differ by %lu walks: a server of priority 110 ended walks, so the mark was\n"
               "  left open and the Q10 counts do not hold\n", open);
    }
    else if (V(C_VBNEST) > 0)
    {
        verdict = 20;
    }
    else if (V(C_VBWINWAIT) > 0)
    {
        verdict = 0;
    }
#undef V
    return verdict;
}

int main(int argc, char** argv)
{
    struct Library* sysBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    ULONG dev    = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DEVICEID);
    ULONG cfg    = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_BRIDGECFG);
    ULONG ppcmem = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_PPCMEMBASE);
    ULONG mode = 0, stage, img, k, found, blk, back, fifo, hi, lo, verdict;
    const char* a;
    const char* s;

    printf("zenwatch -- the vertical-blank pick-up at each blank, and inside GortInt (Q11, Q10)\n\n");
    if (argc > 1)
    {
        a = argv[1];
        if ((a[0] == 's') && (a[1] == 'h') && (a[2] == 'o') && (a[3] == 'w') && (a[4] == 0))
        {
            mode = 1;
        }
        else if ((a[0] == 's') && (a[1] == 't') && (a[2] == 'o') && (a[3] == 'p') && (a[4] == 0))
        {
            mode = 2;
        }
        else
        {
            printf("  usage: zenwatch [show|stop]\n\nINCONCLUSIVE\n");
            return 5;
        }
    }
    printf("  card: %s, device id 0x%04lx\n", card(dev), dev);
    if ((dev != DEVICE_MPC8343E) && (dev != DEVICE_MPC8314E))
    {
        printf("  ZenInt is installed for the K1 and the M1s only\n\nINCONCLUSIVE\n");
        return 5;
    }
    if ((cfg == 0) || (ppcmem == 0))
    {
        printf("  pp_BridgeConfig 0x%08lx or pp_PPCMemBase 0x%08lx reads 0: the offsets are not what this program\n"
               "  was written for\n\nINCONCLUSIVE\n", cfg, ppcmem);
        return 5;
    }
    fifo = ppcmem + FIFO_END;
    fflush(stdout);

    g_fresh = call68k(sysBase, _LVOAllocMem, sysBase, BLOCK_BYTES, MEMF_CHIP | MEMF_PUBLIC | MEMF_CLEAR, 0, 0);
    stage   = call68k(sysBase, _LVOAllocMem, sysBase, STAGE_BYTES, MEMF_PUBLIC | MEMF_CLEAR, 0, 0);
    if (g_failed || (!g_fresh) || (!stage))
    {
        printf("  AllocMem on the 68k side failed (CHIP 0x%08lx, staging 0x%08lx)\n\nINCONCLUSIVE\n", g_fresh, stage);
        if (g_fresh) { call68k(sysBase, _LVOFreeMem, sysBase, BLOCK_BYTES, 0, 0, g_fresh); }
        if (stage)   { call68k(sysBase, _LVOFreeMem, sysBase, STAGE_BYTES, 0, 0, stage); }
        return 5;
    }

    /* the image: the code, the settings, the counts at 0, the five nodes, the names */
    img = stage + AT_IMAGE;
    for (k = 0; k < CODE_LONGS; k++)
    {
        *(volatile ULONG*)(img + 4 * k) = code68k[k];
    }
    if (dev == DEVICE_MPC8314E)
    {
        *(volatile ULONG*)(img + P_FLAGADDR)  = cfg + IMMR_PEX_HISR;
        *(volatile ULONG*)(img + P_FLAGMASK)  = PEX_HISR_OMB;
        *(volatile ULONG*)(img + P_READYADDR) = cfg + IMMR_PEX_OMBCR;
    }
    else
    {
        *(volatile ULONG*)(img + P_FLAGADDR)  = cfg + IMMR_OMISR;
        *(volatile ULONG*)(img + P_FLAGMASK)  = OMISR_OM0I;
        *(volatile ULONG*)(img + P_READYADDR) = 0;
    }
    *(volatile ULONG*)(img + P_FIFOADDR) = fifo;
    *(volatile ULONG*)(img + P_MAGIC)    = MAGIC;
    *(volatile ULONG*)(img + P_DEVICE)   = dev;
    putNode(img, AT_NODE_A,    PRI_A,    g_fresh, AT_A,    AT_NAME_A);
    putNode(img, AT_NODE_MARK, PRI_MARK, g_fresh, AT_MARK, AT_NAME_MARK);
    putNode(img, AT_NODE_B,    PRI_B,    g_fresh, AT_B,    AT_NAME_B);
    putNode(img, AT_NODE_PRE,  PRI_PRE,  g_fresh, AT_PRE,  AT_NAME_PRE);
    putNode(img, AT_NODE_POST, PRI_POST, g_fresh, AT_POST, AT_NAME_POST);
    putName(img + AT_NAME_A,    "zenwatch",      NAME_NODE);
    putName(img + AT_NAME_MARK, "zenwatch mark", NAME_NODE);
    putName(img + AT_NAME_B,    "zenwatch late", NAME_NODE);
    putName(img + AT_NAME_PRE,  "zenwatch vb",   NAME_NODE);
    putName(img + AT_NAME_POST, "zenwatch vb2",  NAME_NODE);
    flushRange(img, BLOCK_BYTES);
    call68k(sysBase, _LVOCopyMem, sysBase, BLOCK_BYTES, 0, img, g_fresh);
    call68k(sysBase, _LVOCacheClearU, sysBase, 0, 0, 0, 0);
    if (g_failed)
    {
        printf("  a Run68K call failed while the code was set up\n\nFAIL\n");
        return 20;
    }

    showSetup(stage, dev, cfg, fifo);

    /* an installed block, by A's name on the INT2 chain */
    found = call68k((APTR)(g_fresh + AT_FIND), 0, (APTR)PowerPCBase, 0, 0, g_fresh + AT_NAME_A, 0);
    if (g_failed)
    {
        printf("  a Run68K call failed while looking for an installed block\n\nFAIL\n");
        return 20;
    }

    if ((mode == 0) && (!found))
    {
        /* the settings that only a start knows: the call count and the time base now */
        *(volatile ULONG*)(img + P_RUN68K) = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_NUMRUN68K);
        readTB(&hi, &lo);
        *(volatile ULONG*)(img + P_TBHI) = hi;
        *(volatile ULONG*)(img + P_TBLO) = lo;
        flushRange(img + P_RUN68K, 0x10);
        call68k(sysBase, _LVOCopyMem, sysBase, 0x10, 0, img + P_RUN68K, g_fresh + P_RUN68K);
        /* the consumers first: B before MARK and A, POST before PRE */
        call68k(sysBase, _LVOAddIntServer, sysBase, INT_PORTS, 0, 0, g_fresh + AT_NODE_B);
        call68k(sysBase, _LVOAddIntServer, sysBase, INT_PORTS, 0, 0, g_fresh + AT_NODE_MARK);
        call68k(sysBase, _LVOAddIntServer, sysBase, INT_PORTS, 0, 0, g_fresh + AT_NODE_A);
        call68k(sysBase, _LVOAddIntServer, sysBase, INT_VERTB, 0, 0, g_fresh + AT_NODE_POST);
        call68k(sysBase, _LVOAddIntServer, sysBase, INT_VERTB, 0, 0, g_fresh + AT_NODE_PRE);
        call68k(sysBase, _LVOFreeMem, sysBase, STAGE_BYTES, 0, 0, stage);
        if (g_failed)
        {
            printf("  a Run68K call failed while the servers went on (the block stays at 0x%08lx)\n\nFAIL\n", g_fresh);
            return 20;
        }
        printf("  the servers are on, in the CHIP block at 0x%08lx: INT2 \"zenwatch\" %d, \"zenwatch mark\" %d,\n"
               "  \"zenwatch late\" %d; vertical blank \"zenwatch vb\" %d, \"zenwatch vb2\" %d.\n"
               "  Run a game, then \"zenwatch show\" or \"zenwatch stop\".\n\nINSTALLED\n",
               g_fresh, PRI_A, PRI_MARK, PRI_B, PRI_PRE, PRI_POST);
        return 0;
    }

    if (!found)
    {
        printf("  no \"zenwatch\" server is on the INT2 chain: run \"zenwatch\" first\n\nINCONCLUSIVE\n");
        call68k(sysBase, _LVOFreeMem, sysBase, BLOCK_BYTES, 0, 0, g_fresh);
        call68k(sysBase, _LVOFreeMem, sysBase, STAGE_BYTES, 0, 0, stage);
        return 5;
    }

    blk  = found - AT_NODE_A;
    back = stage + AT_BACK;
    flushRange(back, BLOCK_BYTES);
    call68k(sysBase, _LVOCopyMem, sysBase, BLOCK_BYTES, 0, blk, back);
    flushRange(back, BLOCK_BYTES);
    if ((*(volatile ULONG*)(back + P_MAGIC) != MAGIC) || (*(volatile ULONG*)(back + P_DEVICE) != dev))
    {
        printf("  the \"zenwatch\" server at 0x%08lx is not this program's (magic 0x%08lx, device 0x%04lx):\n"
               "  left alone\n\nINCONCLUSIVE\n", found, *(volatile ULONG*)(back + P_MAGIC), *(volatile ULONG*)(back + P_DEVICE));
        call68k(sysBase, _LVOFreeMem, sysBase, BLOCK_BYTES, 0, 0, g_fresh);
        call68k(sysBase, _LVOFreeMem, sysBase, STAGE_BYTES, 0, 0, stage);
        return 5;
    }
    s = "the servers stay on";
    if (mode == 0)
    {
        s = "they were on already; they stay on";
    }
    if (mode == 2)
    {
        /* off in the order they went on, reversed: the producers first */
        call68k(sysBase, _LVORemIntServer, sysBase, INT_VERTB, 0, 0, blk + AT_NODE_PRE);
        call68k(sysBase, _LVORemIntServer, sysBase, INT_VERTB, 0, 0, blk + AT_NODE_POST);
        call68k(sysBase, _LVORemIntServer, sysBase, INT_PORTS, 0, 0, blk + AT_NODE_A);
        call68k(sysBase, _LVORemIntServer, sysBase, INT_PORTS, 0, 0, blk + AT_NODE_MARK);
        call68k(sysBase, _LVORemIntServer, sysBase, INT_PORTS, 0, 0, blk + AT_NODE_B);
        call68k(sysBase, _LVOCopyMem, sysBase, BLOCK_BYTES, 0, blk, back);
        flushRange(back, BLOCK_BYTES);
        s = "the servers are off";
    }
    printf("  the block at 0x%08lx: %s\n\n", blk, s);
    verdict = showCounts(back, dev);
    if (mode == 2)
    {
        if (!g_failed)
        {
            call68k(sysBase, _LVOFreeMem, sysBase, BLOCK_BYTES, 0, 0, blk);
        }
        else
        {
            printf("  a Run68K call failed: the block at 0x%08lx is left allocated\n", blk);
        }
    }
    call68k(sysBase, _LVOFreeMem, sysBase, BLOCK_BYTES, 0, 0, g_fresh);
    call68k(sysBase, _LVOFreeMem, sysBase, STAGE_BYTES, 0, 0, stage);

    if (g_failed)
    {
        printf("\n  %lu Run68K calls failed\n\nFAIL\n", g_failed);
        return 20;
    }
    if (verdict == 20)
    {
        printf("\n  ZenInt served frames while the INT2 walk at GortInt was open: a GortInt inside GortInt\n\nFAIL\n");
        return 20;
    }
    if (verdict == 0)
    {
        printf("\n  blanks with a message waiting came inside the walk, and ZenInt took no frame in them\n\nPASS\n");
        return 0;
    }
    printf("\n  no blank with a message waiting came inside the walk at GortInt (or the mark was left open)\n\nINCONCLUSIVE\n");
    return 5;
}
