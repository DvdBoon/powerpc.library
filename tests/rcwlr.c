/*
 * rcwlr.c -- the reset configuration word is read as the big-endian register it is, and the clocks follow DDRCM.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define _LVOAllocMem    -198
#define _LVOFreeMem     -210
#define _LVOCacheClearU -636

#define CODE_BLOCK      4

/* the card and the clocks: offsets in the library base from lib/libstructs.h (pp_DeviceID 0x40 as tests/frep,
   pp_BridgeConfig the next longword, pp_StdQuantum 0x42C as tests/firstquantum) */
#define OFFS_DEVICEID   0x40
#define OFFS_BRIDGECFG  0x44
#define OFFS_STDQUANTUM 0x42C
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL

#define IMMR_RCWLR      0x900UL
#define BUSCLOCK_E300   266666666UL

/* RCWLR, MPC8349EA RM Table 4-8: bit 0 LBIUCM, bit 1 DDRCM, 2-3 reserved, 4-7 SPMF, 8 reserved, 9-15 COREPLL, 16-31 reserved.
   MPC8315E RM Table 4-8: bit 0 LBCM, bit 1 DDRCM, 2-3 SVCOD, 4-7 SPMF, 8 reserved, 9-15 COREPLL, 16-31 reserved. */
#define RCWLR_LBIUCM    0x80000000UL
#define RCWLR_DDRCM     0x40000000UL
#define RCWLR_RESERVED_8343 0x3080FFFFUL
#define RCWLR_RESERVED_8314 0x0080FFFFUL

/* the routine, as 68k words: 2010  4E75 */
#define CODE_WORD       0x20104E75UL

static const char* card(ULONG dev)
{
    if (dev == DEVICE_MPC8343E) { return "MPC8343E (K1 or PCI M1)"; }
    if (dev == DEVICE_MPC8314E) { return "MPC8314E (PCIe M1)"; }
    if (dev == 0x480BUL)        { return "Harrier"; }
    if (dev == 0x0004UL)        { return "MPC107"; }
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

static ULONG swap32(ULONG v)
{
    return (v << 24) | ((v & 0x0000FF00UL) << 8) | ((v >> 8) & 0x0000FF00UL) | (v >> 24);
}

int main(void)
{
    struct Library* sysBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    struct PPCArgs  pa;
    ULONG dev = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DEVICEID);
    ULONG cfg = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_BRIDGECFG);
    ULONG stdq = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_STDQUANTUM);
    ULONG block, raw, v, bus, expBus, expQ, ddrcm, lbiucm, reserved;
    int   fails = 0;
    int   swapped = 0;
    int   pex = (dev == DEVICE_MPC8314E);

    printf("rcwlr -- the reset configuration word is read as the big-endian register it is, and the clocks follow DDRCM (S4, S10)\n\n");
    printf("  card: %s, device id 0x%04lx, the card's registers at 0x%08lx\n", card(dev), dev, cfg);
    fflush(stdout);

    if ((dev != DEVICE_MPC8343E) && (!pex))
    {
        printf("  this check is for the K1 and the PCI M1 (the MPC8343E) and the PCIe M1 (the MPC8314E):\n"
               "  the Harrier and the MPC107 have no RCWLR\n\nINCONCLUSIVE\n");
        return 5;
    }
    if (!cfg)
    {
        printf("  pp_BridgeConfig reads 0 at base + 0x44: the offset is not what this program was written for\n"
               "\nINCONCLUSIVE\n");
        return 5;
    }

    block = libcall(sysBase, _LVOAllocMem, CODE_BLOCK, MEMF_PUBLIC | MEMF_CLEAR, 0);
    if (!block)
    {
        printf("  AllocMem on the 68k side failed\n\nFAIL\n");
        return 20;
    }
    *(volatile ULONG*)block = CODE_WORD;                /* an ordinary store: the block is PPC RAM */
    libcall(sysBase, _LVOCacheClearU, 0, 0, 0);

    clearArgs(&pa);
    pa.PP_Code           = (APTR)block;
    pa.PP_Offset         = 0;
    pa.PP_Regs[PPREG_A6] = (ULONG)PowerPCBase;
    pa.PP_Regs[PPREG_A0] = cfg + IMMR_RCWLR;
    if (Run68K(&pa) != PPERR_SUCCESS)
    {
        libcall(sysBase, _LVOFreeMem, CODE_BLOCK, 0, block);
        printf("  Run68K of the read routine failed\n\nFAIL\n");
        return 20;
    }
    raw = pa.PP_Regs[PPREG_D0];
    libcall(sysBase, _LVOFreeMem, CODE_BLOCK, 0, block);

    reserved = pex ? RCWLR_RESERVED_8314 : RCWLR_RESERVED_8343;
    printf("  RCWLR read through the card's window: 0x%08lx (byte-swapped: 0x%08lx)\n", raw, swap32(raw));
    if ((raw & reserved) == 0)
    {
        v = raw;
    }
    else if ((swap32(raw) & reserved) == 0)
    {
        v = swap32(raw);
        swapped = 1;
    }
    else
    {
        printf("  neither reading has its reserved bits clear: this is not an RCWLR read the way this program expects\n"
               "\nINCONCLUSIVE\n");
        return 5;
    }
    ddrcm  = (v & RCWLR_DDRCM) ? 1 : 0;
    lbiucm = (v & RCWLR_LBIUCM) ? 1 : 0;
    if (pex)
    {
        printf("  taken as 0x%08lx%s: LBCM %lu, DDRCM %lu, SVCOD %lu, SPMF %lu, COREPLL %lu\n",
               v, swapped ? " (the byte-swapped reading)" : "", lbiucm, ddrcm, (v >> 28) & 0x3, (v >> 24) & 0xF, (v >> 16) & 0x7F);
        printf("  what each rule gives for the clocks (table 266,666,666 and 1,333,333, halved when the rule says so):\n"
               "    the constants the library had (always halved): halved\n"
               "    the manual and this library (DDRCM):           %s\n",
               ddrcm ? "halved" : "not halved");
        if (ddrcm)
        {
            printf("  on this board the old constants and DDRCM agree: the libraries cannot be told apart here\n");
        }
    }
    else
    {
        printf("  taken as 0x%08lx%s: LBIUCM %lu, DDRCM %lu, SPMF %lu, COREPLL %lu\n",
               v, swapped ? " (the byte-swapped reading)" : "", lbiucm, ddrcm, (v >> 24) & 0xF, (v >> 16) & 0x7F);
        printf("  what each rule gives for the clocks (table 266,666,666 and 1,333,333, halved when the rule says so):\n"
               "    the old read (bit 25 of the register, 0x02000000): %s\n"
               "    17.13b (either of the two top bits):               %s\n"
               "    the manual and this library (DDRCM):               %s\n",
               (v & 0x02000000UL) ? "halved" : "not halved",
               (v >> 30) ? "halved" : "not halved",
               ddrcm ? "halved" : "not halved");
        if (((v & 0x02000000UL) ? 1UL : 0UL) == ddrcm)
        {
            printf("  on this board the old read and DDRCM agree: the libraries cannot be told apart here\n");
        }
        if (((v >> 30) ? 1UL : 0UL) != ddrcm)
        {
            printf("  on this board 17.13b and the library DISAGREE (LBIUCM is set and DDRCM is not)\n");
        }
    }

    bus    = getInfo1(GETINFO_BUSCLOCK);
    expBus = BUSCLOCK_E300 >> ddrcm;
    expQ   = bus / 200;
    printf("\n  GETINFO_BUSCLOCK %lu, expected about %lu; pp_StdQuantum %lu, expected %lu\n", bus, expBus, stdq, expQ);

    if ((bus < (expBus - expBus / 20)) || (bus > (expBus + expBus / 20)))
    {
        printf("  FAIL  the bus clock the library reports is not near the table value shifted by DDRCM\n");
        fails++;
    }
    else
    {
        printf("  ok    the bus clock follows DDRCM\n");
    }
    if (stdq != expQ)
    {
        printf("  FAIL  pp_StdQuantum is not the bus clock / 200\n");
        fails++;
    }
    else
    {
        printf("  ok    the quantum follows the bus clock\n");
    }

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
