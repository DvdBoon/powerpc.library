/*
 * netprobe.c -- what the Ethernet of a K1 or a PCI M1 looks like from the 68k: the reset word, the pin and clock set-up, the PHYs, the two controllers and the I2C EEPROMs.
 */

#include <exec/types.h>
#include <exec/libraries.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include <stdio.h>

struct Library* PowerPCBase = NULL;

#define OFFS_DEVICEID   0x40UL
#define OFFS_BRIDGECFG  0x44UL
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL

/* IMMR offsets, MPC8349EA RM */
#define IMMR_SGPRL      0x100UL         /* p. 104, 210: for software use; the card's ready flag */
#define IMMR_SGPRH      0x104UL
#define IMMR_SPRIDR     0x108UL         /* p. 104 */
#define IMMR_SPCR       0x110UL         /* p. 104 */
#define IMMR_SICRL      0x114UL         /* p. 104 */
#define IMMR_SICRH      0x118UL         /* p. 104 */
#define IMMR_SIDCR0     0x120UL         /* reserved in the manual; the I/O delay register of errata TSEC7 and TSEC20 */
#define IMMR_SIDCR1     0x124UL
#define IMMR_ACR        0x800UL         /* p. 107, 270 */
#define IMMR_RSR        0x910UL         /* p. 108, 185 */
#define IMMR_RMR        0x914UL         /* p. 108, 186 */
#define UNIT_TASK_NAME  "killernic.device (0)"
#define IMMR_RCWLR      0x900UL
#define IMMR_RCWHR      0x904UL         /* p. 108 */
#define IMMR_SCCR       0xA08UL         /* p. 108, its fields p. 192 */

#define RCWLR_RESERVED  0x3080FFFFUL    /* bits 2-3, 8, 16-31: tests/rcwlr */
#define RCWHR_RESERVED  0x000F0FF0UL    /* bits 12-15 and 20-27: p. 167 */

/* the controllers: TSEC1 at 0x2_4000, TSEC2 at 0x2_5000 (p. 751), the registers of Table 15-3 */
#define TSEC1           0x24000UL
#define TSEC2           0x25000UL
#define T_IEVENT        0x010UL
#define T_IMASK         0x014UL
#define T_ECNTRL        0x020UL
#define T_DMACTRL       0x02CUL
#define T_MACCFG1       0x500UL
#define T_MACCFG2       0x504UL
#define T_MIIMCFG       0x520UL
#define T_MIIMCOM       0x524UL
#define T_MIIMADD       0x528UL
#define T_MIIMCON       0x52CUL
#define T_MIIMSTAT      0x530UL
#define T_MIIMIND       0x534UL
#define T_STNADDR1      0x540UL
#define T_STNADDR2      0x544UL

#define MIIMCFG_CLK28   0x00000007UL    /* Mgmt Clock Select 111, Reset Mgmt and No Pre clear (p. 792) */
#define MIIMCOM_READ    0x00000001UL    /* Read Cycle, bit 31 (p. 793) */
#define MIIMIND_BUSY    0x00000001UL    /* Busy, bit 31 (p. 795) */

/* I2C1, Table 17-3 (p. 1058); the control and status bits of Tables 17-6 and 17-7 (p. 1061-1062) */
#define I2C1            0x3000UL
#define I2C_ADR         0x00UL
#define I2C_FDR         0x04UL
#define I2C_CR          0x08UL
#define I2C_SR          0x0CUL
#define I2C_DR          0x10UL
#define I2C_DFSRR       0x14UL

#define CR_MEN          0x80
#define CR_MSTA         0x20
#define CR_MTX          0x10
#define CR_TXAK         0x08
#define SR_MBB          0x20
#define SR_MAL          0x10
#define SR_MIF          0x02
#define SR_RXAK         0x01

#define FDR_SLOW        0x0F            /* divider 3840 (p. 1060) */
#define EEPROM_FIRST    0x50            /* the boot sequencer's calling address, 0b101_0000 (p. 176) */
#define EEPROM_LAST     0x57
#define DUMP_BYTES      1024

/* TSEC1's registers, Table 15-3 (PDF p. 751-756): offset, name, reset value. Left out: the MIB
   counters 0x680-0x72C (statistics, zeroed by a read when ECNTRL[AUTOZ] is set) and MIIMCON
   (write-only). */
struct TsecReg
{
    ULONG       tr_Off;
    const char *tr_Name;
    ULONG       tr_Reset;
};

static const struct TsecReg tsecRegs[] =
{
    { 0x010, "IEVENT",                 0x00000000UL },
    { 0x014, "IMASK",                  0x00000000UL },
    { 0x018, "EDIS",                   0x00000000UL },
    { 0x020, "ECNTRL",                 0x00000000UL },
    { 0x024, "MINFLR",                 0x00000040UL },
    { 0x028, "PTV",                    0x00000000UL },
    { 0x02C, "DMACTRL",                0x00000000UL },
    { 0x030, "TBIPA",                  0x00000000UL },
    { 0x08C, "FIFO_TX_THR",            0x00000100UL },
    { 0x094, "FIFO_TX_SP",             0x00000010UL },
    { 0x098, "FIFO_TX_STARVE",         0x00000080UL },
    { 0x09C, "FIFO_TX_STARVE_SHUTOFF", 0x00000100UL },
    { 0x100, "TCTRL",                  0x00000000UL },
    { 0x104, "TSTAT",                  0x00000000UL },
    { 0x10C, "TBDLEN",                 0x00000000UL },
    { 0x110, "TXIC",                   0x00000000UL },
    { 0x124, "CTBPTR",                 0x00000000UL },
    { 0x184, "TBPTR",                  0x00000000UL },
    { 0x204, "TBASE",                  0x00000000UL },
    { 0x2B0, "OSTBD",                  0x08000000UL },
    { 0x2B4, "OSTBDP",                 0x00000000UL },
    { 0x300, "RCTRL",                  0x00000000UL },
    { 0x304, "RSTAT",                  0x00000000UL },
    { 0x30C, "RBDLEN",                 0x00000000UL },
    { 0x310, "RXIC",                   0x00000000UL },
    { 0x324, "CRBPTR",                 0x00000000UL },
    { 0x340, "MRBLR",                  0x00000000UL },
    { 0x384, "RBPTR",                  0x00000000UL },
    { 0x404, "RBASE",                  0x00000000UL },
    { 0x500, "MACCFG1",                0x00000000UL },
    { 0x504, "MACCFG2",                0x00007000UL },
    { 0x508, "IPGIFG",                 0x40605060UL },
    { 0x50C, "HAFDUP",                 0x00A1F037UL },
    { 0x510, "MAXFRM",                 0x00000600UL },
    { 0x520, "MIIMCFG",                0x00000000UL },
    { 0x524, "MIIMCOM",                0x00000000UL },
    { 0x528, "MIIMADD",                0x00000000UL },
    { 0x530, "MIIMSTAT",               0x00000000UL },
    { 0x534, "MIIMIND",                0x00000000UL },
    { 0x53C, "IFSTAT",                 0x00000000UL },
    { 0x540, "MACSTNADDR1",            0x00000000UL },
    { 0x544, "MACSTNADDR2",            0x00000000UL },
    { 0x730, "CAR1",                   0x00000000UL },
    { 0x734, "CAR2",                   0x00000000UL },
    { 0x738, "CAM1",                   0xFE01FFFFUL },
    { 0x73C, "CAM2",                   0x000FFFFFUL },
    { 0x800, "IADDR0",                 0x00000000UL },
    { 0x804, "IADDR1",                 0x00000000UL },
    { 0x808, "IADDR2",                 0x00000000UL },
    { 0x80C, "IADDR3",                 0x00000000UL },
    { 0x810, "IADDR4",                 0x00000000UL },
    { 0x814, "IADDR5",                 0x00000000UL },
    { 0x818, "IADDR6",                 0x00000000UL },
    { 0x81C, "IADDR7",                 0x00000000UL },
    { 0x880, "GADDR0",                 0x00000000UL },
    { 0x884, "GADDR1",                 0x00000000UL },
    { 0x888, "GADDR2",                 0x00000000UL },
    { 0x88C, "GADDR3",                 0x00000000UL },
    { 0x890, "GADDR4",                 0x00000000UL },
    { 0x894, "GADDR5",                 0x00000000UL },
    { 0x898, "GADDR6",                 0x00000000UL },
    { 0x89C, "GADDR7",                 0x00000000UL },
    { 0xBF8, "ATTR",                   0x00000000UL }
};

#define TSEC_REGS       (sizeof(tsecRegs) / sizeof(tsecRegs[0]))

/* GPIO1 and GPIO2, Table 21-2 (PDF p. 1124-1125): DIR, ODR, DAT, IER, IMR, ICR */
#define GPIO1           0xC00UL
#define GPIO2           0xD00UL

#define PHY_AUXCTL      0x18UL
#define PHY_SHD         0x1CUL
#define AUXCTL_SELMASK  0x0007UL
#define AUXCTL_RDSHIFT  12

#define PHY_EXPDATA     0x15UL
#define PHY_EXPSEL      0x17UL
#define EXP_SEL_ER      0x0F00UL
#define EXP_REGS        256
#define BMCR_RESET      0x8000UL
#define BMSR_LINK       0x0004UL

/* one full picture of the PHY */
struct PhyPic
{
    LONG pp_Reg[32];
    LONG pp_Aux[8];
    LONG pp_Shd[32];
    LONG pp_Exp[EXP_REGS];
};

static struct PhyPic picBefore, picAfter;

static ULONG cfg;
static UBYTE dump[DUMP_BYTES];

static ULONG rd32(ULONG off)
{
    return *(volatile ULONG*)(cfg + off);
}

static void wr32(ULONG off, ULONG v)
{
    *(volatile ULONG*)(cfg + off) = v;
}

static ULONG rd8(ULONG off)
{
    return (ULONG)*(volatile UBYTE*)(cfg + off);
}

static void wr8(ULONG off, ULONG v)
{
    *(volatile UBYTE*)(cfg + off) = (UBYTE)v;
}

static const char* tsecMode(ULONG m)
{
    if (m == 0) { return "RGMII"; }
    if (m == 1) { return "RTBI"; }
    if (m == 2) { return "GMII"; }
    return "TBI";
}

static const char* clockMode(ULONG m)
{
    if (m == 0) { return "off"; }
    if (m == 1) { return "1:1 to csb_clk"; }
    if (m == 2) { return "1:2 to csb_clk"; }
    return "1:3 to csb_clk";
}

/* one controller's state and its station address (MACSTNADDR1 0xCDAB7856 and MACSTNADDR2
   0x34120000 hold 12:34:56:78:AB:CD, p. 796) */
static void showTsec(const char* name, ULONG base)
{
    ULONG a1 = rd32(base + T_STNADDR1);
    ULONG a2 = rd32(base + T_STNADDR2);
    ULONG m0 = (a2 >> 16) & 0xFF;
    ULONG m1 = (a2 >> 24) & 0xFF;
    ULONG m2 = a1 & 0xFF;
    ULONG m3 = (a1 >> 8) & 0xFF;
    ULONG m4 = (a1 >> 16) & 0xFF;
    ULONG m5 = (a1 >> 24) & 0xFF;
    ULONG ievent  = rd32(base + T_IEVENT);
    ULONG imask   = rd32(base + T_IMASK);
    ULONG ecntrl  = rd32(base + T_ECNTRL);
    ULONG dmactrl = rd32(base + T_DMACTRL);
    ULONG maccfg1 = rd32(base + T_MACCFG1);
    ULONG maccfg2 = rd32(base + T_MACCFG2);

    printf("  %s: IEVENT 0x%08lx  IMASK 0x%08lx  ECNTRL 0x%08lx  DMACTRL 0x%08lx\n",
           name, ievent, imask, ecntrl, dmactrl);
    printf("  %s: MACCFG1 0x%08lx  MACCFG2 0x%08lx\n", name, maccfg1, maccfg2);
    printf("  %s: MACSTNADDR1 0x%08lx  MACSTNADDR2 0x%08lx  = station address %02lx:%02lx:%02lx:%02lx:%02lx:%02lx\n",
           name, a1, a2, m0, m1, m2, m3, m4, m5);
}

/* one MDIO read through TSEC1: the 16-bit value, or -1 when Busy was never seen set, -2 when it
   did not clear */
static LONG mdioRead(ULONG phy, ULONG reg)
{
    ULONG n;
    ULONG seen = 0;
    ULONG v;

    wr32(TSEC1 + T_MIIMCOM, 0);
    wr32(TSEC1 + T_MIIMADD, (phy << 8) | reg);
    wr32(TSEC1 + T_MIIMCOM, MIIMCOM_READ);
    for (n = 0; n < 2000; n++)
    {
        if (rd32(TSEC1 + T_MIIMIND) & MIIMIND_BUSY)
        {
            seen = 1;
            break;
        }
    }
    if (!seen)
    {
        wr32(TSEC1 + T_MIIMCOM, 0);
        return -1;
    }
    for (n = 0; n < 200000; n++)
    {
        if (!(rd32(TSEC1 + T_MIIMIND) & MIIMIND_BUSY))
        {
            v = rd32(TSEC1 + T_MIIMSTAT) & 0xFFFFUL;
            wr32(TSEC1 + T_MIIMCOM, 0);
            return (LONG)v;
        }
    }
    wr32(TSEC1 + T_MIIMCOM, 0);
    return -2;
}

/* one MDIO write through TSEC1 (writing MIIMCON performs the write cycle to the PHY address and
   register in MIIMADD, p. 794): 0, or -1 when Busy was never seen set, -2 when it did not clear */
static LONG mdioWrite(ULONG phy, ULONG reg, ULONG val)
{
    ULONG n;
    ULONG seen = 0;

    wr32(TSEC1 + T_MIIMADD, (phy << 8) | reg);
    wr32(TSEC1 + T_MIIMCON, val & 0xFFFFUL);
    for (n = 0; n < 2000; n++)
    {
        if (rd32(TSEC1 + T_MIIMIND) & MIIMIND_BUSY)
        {
            seen = 1;
            break;
        }
    }
    if (!seen)
    {
        return -1;
    }
    for (n = 0; n < 200000; n++)
    {
        if (!(rd32(TSEC1 + T_MIIMIND) & MIIMIND_BUSY))
        {
            return 0;
        }
    }
    return -2;
}

/* every TSEC1 register of tsecRegs; one that is not at its reset value is marked */
static void showTsecAll(void)
{
    ULONG i, v, r, off, differ = 0;
    ULONG total = TSEC_REGS;
    const char *name;

    printf("  TSEC1, the registers of Table 15-3 but the MIB counters; \"<-\" marks one not at its reset value:\n");
    for (i = 0; i < TSEC_REGS; i++)
    {
        off  = tsecRegs[i].tr_Off;
        name = tsecRegs[i].tr_Name;
        r    = tsecRegs[i].tr_Reset;
        v    = rd32(TSEC1 + off);
        if (v != r)
        {
            differ++;
            printf("    +0x%03lx %-22s 0x%08lx  <- reset 0x%08lx\n", off, name, v, r);
        }
        else
        {
            printf("    +0x%03lx %-22s 0x%08lx\n", off, name, v);
        }
    }
    printf("  TSEC1: %lu of %lu registers differ from their reset value\n", differ, total);
}

static void showPhyAll(ULONG phy)
{
    ULONG r, n;
    LONG v, w;

    printf("  PHY %lu, registers 0x00-0x1F:\n", phy);
    for (r = 0; r < 32; r++)
    {
        v = mdioRead(phy, r);
        if ((r & 7) == 0)
        {
            printf("    0x%02lx:", r);
        }
        if (v < 0)
        {
            printf("  ????");
        }
        else
        {
            printf("  %04lx", (ULONG)v);
        }
        if ((r & 7) == 7)
        {
            printf("\n");
        }
    }

    printf("  PHY %lu, register 0x18 shadows 0-7 (written 0x0007 | n << 12, then read):\n   ", phy);
    for (n = 0; n < 8; n++)
    {
        w = mdioWrite(phy, PHY_AUXCTL, AUXCTL_SELMASK | (n << AUXCTL_RDSHIFT));
        v = mdioRead(phy, PHY_AUXCTL);
        if ((w < 0) || (v < 0))
        {
            printf("  %lu:????", n);
        }
        else
        {
            printf("  %lu:%04lx", n, (ULONG)v);
        }
    }
    printf("\n");
    mdioWrite(phy, PHY_AUXCTL, AUXCTL_SELMASK);

    printf("  PHY %lu, register 0x1C shadows 0x00-0x1F (written n << 10, then read; bits 9-0 are the value):\n", phy);
    for (n = 0; n < 32; n++)
    {
        w = mdioWrite(phy, PHY_SHD, n << 10);
        v = mdioRead(phy, PHY_SHD);
        if ((n & 7) == 0)
        {
            printf("    0x%02lx:", n);
        }
        if ((w < 0) || (v < 0))
        {
            printf("  ????");
        }
        else
        {
            printf("  %04lx", (ULONG)v);
        }
        if ((n & 7) == 7)
        {
            printf("\n");
        }
    }
    mdioWrite(phy, PHY_SHD, 0);
}

static void showGpio(const char *name, ULONG base)
{
    ULONG dir = rd32(base + 0x00);
    ULONG odr = rd32(base + 0x04);
    ULONG dat = rd32(base + 0x08);
    ULONG ier = rd32(base + 0x0C);
    ULONG imr = rd32(base + 0x10);
    ULONG icr = rd32(base + 0x14);

    printf("  %s: DIR 0x%08lx  ODR 0x%08lx  DAT 0x%08lx  IER 0x%08lx  IMR 0x%08lx  ICR 0x%08lx\n",
           name, dir, odr, dat, ier, imr, icr);
}

/* PHYRESET: one full picture of the PHY, every selector put back to 0 at the end */
static void phyPicture(ULONG phy, struct PhyPic *p)
{
    ULONG n;

    for (n = 0; n < 32; n++)
    {
        p->pp_Reg[n] = mdioRead(phy, n);
    }
    for (n = 0; n < 8; n++)
    {
        mdioWrite(phy, PHY_AUXCTL, AUXCTL_SELMASK | (n << AUXCTL_RDSHIFT));
        p->pp_Aux[n] = mdioRead(phy, PHY_AUXCTL);
    }
    mdioWrite(phy, PHY_AUXCTL, AUXCTL_SELMASK);
    for (n = 0; n < 32; n++)
    {
        mdioWrite(phy, PHY_SHD, n << 10);
        p->pp_Shd[n] = mdioRead(phy, PHY_SHD);
    }
    mdioWrite(phy, PHY_SHD, 0);
    for (n = 0; n < EXP_REGS; n++)
    {
        mdioWrite(phy, PHY_EXPSEL, EXP_SEL_ER | n);
        p->pp_Exp[n] = mdioRead(phy, PHY_EXPDATA);
    }
    mdioWrite(phy, PHY_EXPSEL, 0);
}

static void printWord(LONG v)
{
    ULONG u = (ULONG)v;

    if (v < 0)
    {
        printf("  ????");
    }
    else
    {
        printf("  %04lx", u);
    }
}

/* one line per value that changed; the number of them */
static ULONG diffPart(const char *what, const LONG *a, const LONG *b, ULONG count)
{
    ULONG n, va, vb, found = 0;

    for (n = 0; n < count; n++)
    {
        if (a[n] != b[n])
        {
            va = (ULONG)a[n] & 0xFFFFUL;
            vb = (ULONG)b[n] & 0xFFFFUL;
            printf("    %s 0x%02lx: 0x%04lx -> 0x%04lx\n", what, n, va, vb);
            found++;
        }
    }
    return found;
}

static int argIs(const char *a, const char *b)
{
    char ca, cb;

    while (*a && *b)
    {
        ca = *a++;
        cb = *b++;
        if ((ca >= 'a') && (ca <= 'z'))
        {
            ca = (char)(ca - 'a' + 'A');
        }
        if ((cb >= 'a') && (cb <= 'z'))
        {
            cb = (char)(cb - 'a' + 'A');
        }
        if (ca != cb)
        {
            return 0;
        }
    }
    return (*a == 0) && (*b == 0);
}

/* PHYRESET: the picture, the reset, the link, the picture again, the differences */
static void phyResetSearch(ULONG phy)
{
    ULONG n, t, found = 0, tenths;
    LONG v = -1;

    printf("  PHYRESET: the PHY's picture before its reset\n");
    phyPicture(phy, &picBefore);
    printf("  PHY %lu, expansion registers 0x00-0xFF before the reset (0x17 = 0x0F00 | n, then 0x15):\n", phy);
    for (n = 0; n < EXP_REGS; n++)
    {
        if ((n & 7) == 0)
        {
            printf("    0x%02lx:", n);
        }
        printWord(picBefore.pp_Exp[n]);
        if ((n & 7) == 7)
        {
            printf("\n");
        }
    }

    printf("  PHYRESET: BMCR bit 15, the PHY's software reset\n");
    mdioWrite(phy, 0, BMCR_RESET);
    for (n = 0; n < 50; n++)
    {
        v = mdioRead(phy, 0);
        if ((v >= 0) && !((ULONG)v & BMCR_RESET))
        {
            break;
        }
        Delay(1);
    }
    if (n < 50)
    {
        printf("  PHYRESET: the reset bit cleared (%lu x 20 ms)\n", n);
    }
    else
    {
        printf("  PHYRESET: the reset bit did not clear in a second\n");
    }

    for (t = 0; t < 100; t++)
    {
        mdioRead(phy, 1);
        v = mdioRead(phy, 1);
        if ((v >= 0) && ((ULONG)v & BMSR_LINK))
        {
            break;
        }
        Delay(5);
    }
    tenths = t;
    if (t < 100)
    {
        ULONG secs = tenths / 10;
        ULONG frac = tenths % 10;

        printf("  PHYRESET: link up after about %lu.%lu s\n", secs, frac);
    }
    else
    {
        printf("  PHYRESET: no link after 10 s\n");
    }
    Delay(50);

    phyPicture(phy, &picAfter);
    printf("  PHYRESET: what changed (before -> after the reset and the link):\n");
    found += diffPart("register", picBefore.pp_Reg, picAfter.pp_Reg, 32);
    found += diffPart("0x18 shadow", picBefore.pp_Aux, picAfter.pp_Aux, 8);
    found += diffPart("0x1C page", picBefore.pp_Shd, picAfter.pp_Shd, 32);
    found += diffPart("expansion", picBefore.pp_Exp, picAfter.pp_Exp, EXP_REGS);
    printf("  PHYRESET: %lu values changed. Nothing was written back: registers 0x09 and 0x1B stay as\n"
           "  the reset left them (the driver writes 0x09 again at its next start).\n", found);
}

/* MIF set: clears MIF and MAL and returns the status byte; -1 timeout, -2 arbitration lost */
static LONG i2cWait(void)
{
    ULONG n;
    ULONG sr;

    for (n = 0; n < 200000; n++)
    {
        sr = rd8(I2C1 + I2C_SR);
        if (sr & SR_MIF)
        {
            wr8(I2C1 + I2C_SR, 0);
            if (sr & SR_MAL)
            {
                return -2;
            }
            return (LONG)sr;
        }
    }
    return -1;
}

static LONG i2cIdle(void)
{
    ULONG n;

    for (n = 0; n < 200000; n++)
    {
        if (!(rd8(I2C1 + I2C_SR) & SR_MBB))
        {
            return 1;
        }
    }
    return 0;
}

/* len bytes from the device at addr, from its own address counter: no word address is sent.
   The bytes read, 0 when nobody acknowledged, -1 timeout, -2 arbitration lost, -3 bus busy */
static LONG i2cRead(ULONG addr, UBYTE* buf, ULONG len)
{
    LONG  sr;
    ULONG i;

    if (!i2cIdle())
    {
        return -3;
    }
    wr8(I2C1 + I2C_CR, CR_MEN | CR_MSTA | CR_MTX);         /* START, transmit for the address */
    wr8(I2C1 + I2C_DR, (addr << 1) | 1);                    /* the address with the read bit */
    sr = i2cWait();
    if (sr < 0)
    {
        wr8(I2C1 + I2C_CR, CR_MEN);
        return sr;
    }
    if (sr & SR_RXAK)
    {
        wr8(I2C1 + I2C_CR, CR_MEN);                         /* nobody acknowledged: STOP */
        i2cIdle();
        return 0;
    }
    if (len == 1)
    {
        wr8(I2C1 + I2C_CR, CR_MEN | CR_MSTA | CR_TXAK);     /* receive, the only byte unacknowledged */
    }
    else
    {
        wr8(I2C1 + I2C_CR, CR_MEN | CR_MSTA);               /* receive */
    }
    rd8(I2C1 + I2C_DR);                                     /* the dummy read starts the first byte */
    for (i = 0; i < len; i++)
    {
        sr = i2cWait();
        if (sr < 0)
        {
            wr8(I2C1 + I2C_CR, CR_MEN);
            return sr;
        }
        if (i == len - 1)
        {
            wr8(I2C1 + I2C_CR, CR_MEN);                     /* STOP before the last byte is read */
        }
        else if (i == len - 2)
        {
            wr8(I2C1 + I2C_CR, CR_MEN | CR_MSTA | CR_TXAK); /* the last byte gets no acknowledge */
        }
        buf[i] = (UBYTE)rd8(I2C1 + I2C_DR);
    }
    i2cIdle();
    return (LONG)len;
}

static void showDump(ULONG addr, ULONG len)
{
    ULONG i, j, c;
    LONG  pre = -1;

    printf("  I2C 0x%02lx: %lu bytes from its own address counter\n", addr, len);
    for (i = 0; i < len; i += 16)
    {
        printf("    %04lx ", i);
        for (j = 0; j < 16; j++)
        {
            c = dump[i + j];
            printf(" %02lx", c);
        }
        printf("  ");
        for (j = 0; j < 16; j++)
        {
            c = dump[i + j];
            if ((c < 0x20) || (c > 0x7E))
            {
                c = '.';
            }
            printf("%c", (int)c);
        }
        printf("\n");
    }
    for (i = 0; i + 2 < len; i++)
    {
        if ((dump[i] == 0xAA) && (dump[i + 1] == 0x55) && (dump[i + 2] == 0xAA))
        {
            pre = (LONG)i;
            break;
        }
    }
    if (pre >= 0)
    {
        printf("  the preamble AA 55 AA is at 0x%04lx of this dump: the EEPROM's offset 0 is there\n", (ULONG)pre);
    }
    else
    {
        printf("  the preamble AA 55 AA is not in this dump\n");
    }
}

/* the scan; the first address that answered, or -1 */
static LONG mdioScan(void)
{
    ULONG phy, k, found = 0;
    LONG  id1, id2, r, first = -1;
    ULONG regs[7];
    LONG  vals[7];

    regs[0] = 0; regs[1] = 1; regs[2] = 4; regs[3] = 5; regs[4] = 9; regs[5] = 10; regs[6] = 15;

    for (phy = 1; phy <= 32; phy++)
    {
        ULONG a = phy & 31;                                 /* 1 to 31, then 0, which p. 793 calls reserved */

        id1 = mdioRead(a, 2);
        id2 = mdioRead(a, 3);
        if ((id1 < 0) || (id2 < 0))
        {
            printf("  MDIO %2lu: the read did not complete (%ld, %ld): the scan stops\n", a, id1, id2);
            return first;
        }
        if (((id1 == 0xFFFF) && (id2 == 0xFFFF)) || ((id1 == 0) && (id2 == 0)))
        {
            continue;
        }
        if (first < 0)
        {
            first = (LONG)a;
        }
        found++;
        for (k = 0; k < 7; k++)
        {
            r = mdioRead(a, regs[k]);
            vals[k] = r;
        }
        printf("  MDIO %2lu: PHY id 0x%04lx 0x%04lx (OUI bits and model in registers 2 and 3)\n",
               a, (ULONG)id1, (ULONG)id2);
        printf("           reg 0 0x%04lx  1 0x%04lx  4 0x%04lx  5 0x%04lx  9 0x%04lx  10 0x%04lx  15 0x%04lx\n",
               (ULONG)vals[0], (ULONG)vals[1], (ULONG)vals[2], (ULONG)vals[3],
               (ULONG)vals[4], (ULONG)vals[5], (ULONG)vals[6]);
    }
    printf("  MDIO: %lu address(es) answered\n", found);
    return first;
}

int main(int argc, char **argv)
{
    int phyReset = (argc > 1) && argIs(argv[1], "PHYRESET");
    ULONG dev, rcwlr, rcwhr, spridr, sicrl, sicrh, sccr;
    ULONG sgprl, sgprh, spcr, sidcr0, sidcr1, acr, rsr, rmr;
    struct Task *unitTask;
    ULONG t1cm, t2cm, coredis, bms, bootseq, swen, romloc, t1m, t2m, tle;
    ULONG savedCfg, savedAdd, savedCom, savedInd, n;
    ULONG i2cAdr, i2cFdr, i2cCr, i2cSr, i2cDfsrr, addr;
    LONG  got, phyAddr;

    printf("netprobe -- the K1's and PCI M1's Ethernet as the 68k sees it (the network-driver scope, 17 Nov 2026)\n\n");

    if (!(PowerPCBase = OpenLibrary("powerpc.library", 15)))
    {
        printf("  powerpc.library would not open\n\nINCONCLUSIVE\n");
        return 5;
    }
    dev = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DEVICEID);
    cfg = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_BRIDGECFG);
    printf("  card: device id 0x%04lx, the card's registers at 0x%08lx\n", dev, cfg);

    if (dev != DEVICE_MPC8343E)
    {
        if (dev == DEVICE_MPC8314E)
        {
            printf("  this is the PCIe M1 (MPC8314E): another chip, outside this survey\n\nINCONCLUSIVE\n");
        }
        else
        {
            printf("  this survey is for the K1 and the PCI M1 (MPC8343E, device id 0x0086)\n\nINCONCLUSIVE\n");
        }
        CloseLibrary(PowerPCBase);
        return 5;
    }
    if (!cfg)
    {
        printf("  pp_BridgeConfig reads 0 at base + 0x44\n\nINCONCLUSIVE\n");
        CloseLibrary(PowerPCBase);
        return 5;
    }

    rcwlr = rd32(IMMR_RCWLR);
    rcwhr = rd32(IMMR_RCWHR);
    printf("  RCWLR 0x%08lx  RCWHR 0x%08lx\n", rcwlr, rcwhr);
    if ((rcwlr & RCWLR_RESERVED) || (rcwhr & RCWHR_RESERVED))
    {
        printf("  a reserved bit is set in RCWLR or RCWHR: the window is not read the way this program\n"
               "  expects, so nothing is written\n\nINCONCLUSIVE\n");
        CloseLibrary(PowerPCBase);
        return 5;
    }

    coredis = (rcwhr >> 27) & 1;
    bms     = (rcwhr >> 26) & 1;
    bootseq = (rcwhr >> 24) & 3;
    swen    = (rcwhr >> 23) & 1;
    romloc  = (rcwhr >> 20) & 7;
    t1m     = (rcwhr >> 14) & 3;
    t2m     = (rcwhr >> 12) & 3;
    tle     = (rcwhr >> 3) & 1;
    printf("  RCWHR: COREDIS %lu, BMS %lu, BOOTSEQ %lu, SWEN %lu, ROMLOC %lu, TLE %lu\n",
           coredis, bms, bootseq, swen, romloc, tle);
    printf("  RCWHR: TSEC1M %lu = %s, TSEC2M %lu = %s\n", t1m, tsecMode(t1m), t2m, tsecMode(t2m));

    spridr = rd32(IMMR_SPRIDR);
    sicrl  = rd32(IMMR_SICRL);
    sicrh  = rd32(IMMR_SICRH);
    sccr   = rd32(IMMR_SCCR);
    t1cm   = (sccr >> 30) & 3;
    t2cm   = (sccr >> 28) & 3;
    printf("  SPRIDR 0x%08lx  SICRL 0x%08lx  SICRH 0x%08lx  SCCR 0x%08lx\n", spridr, sicrl, sicrh, sccr);
    printf("  SCCR: TSEC1 clock %s; TSEC2 and I2C1 clock %s\n", clockMode(t1cm), clockMode(t2cm));
    sgprl  = rd32(IMMR_SGPRL);
    sgprh  = rd32(IMMR_SGPRH);
    spcr   = rd32(IMMR_SPCR);
    sidcr0 = rd32(IMMR_SIDCR0);
    sidcr1 = rd32(IMMR_SIDCR1);
    acr    = rd32(IMMR_ACR);
    rsr    = rd32(IMMR_RSR);
    rmr    = rd32(IMMR_RMR);
    printf("  SGPRL 0x%08lx  SGPRH 0x%08lx  SPCR 0x%08lx  ACR 0x%08lx  RSR 0x%08lx  RMR 0x%08lx\n",
           sgprl, sgprh, spcr, acr, rsr, rmr);
    if ((sgprl >> 24) == 0xAA)
    {
        printf("  SGPRL: top byte 0xAA, the flag the card's own software sets when it has finished starting\n");
    }
    else
    {
        printf("  SGPRL: top byte is not 0xAA: the card's own software had NOT set its ready flag\n");
    }
    printf("  I/O delay registers (IMMR 0x120, 0x124): 0x%08lx 0x%08lx\n\n", sidcr0, sidcr1);

    if (t1cm)
    {
        showTsec("TSEC1", TSEC1);
    }
    else
    {
        printf("  TSEC1: its clock is off, not read\n");
    }
    if (t2cm)
    {
        showTsec("TSEC2", TSEC2);
    }
    else
    {
        printf("  TSEC2: its clock is off, not read\n");
    }
    printf("\n");

    /* the known state: every TSEC1 register, and the GPIO pins */
    if (t1cm)
    {
        showTsecAll();
        printf("\n");
    }
    showGpio("GPIO1", GPIO1);
    showGpio("GPIO2", GPIO2);
    printf("\n");

    /* the MDIO bus, through TSEC1; not while the device's unit task uses the same registers */
    Forbid();
    unitTask = FindTask((STRPTR)UNIT_TASK_NAME);
    Permit();
    if (!t1cm)
    {
        printf("  MDIO: TSEC1's clock is off, so its management interface is not used: no scan\n");
    }
    else if (unitTask)
    {
        printf("  MDIO: killernic.device is in use (its unit task exists) and reads the PHY through the\n"
               "  same registers: no scan, no PHY dump, no reset. Stop the TCP/IP stack to get them.\n");
    }
    else
    {
        savedCfg = rd32(TSEC1 + T_MIIMCFG);
        savedAdd = rd32(TSEC1 + T_MIIMADD);
        savedCom = rd32(TSEC1 + T_MIIMCOM);
        savedInd = rd32(TSEC1 + T_MIIMIND);
        printf("  MDIO: MIIMCFG 0x%08lx  MIIMADD 0x%08lx  MIIMCOM 0x%08lx  MIIMIND 0x%08lx before the scan\n",
               savedCfg, savedAdd, savedCom, savedInd);
        wr32(TSEC1 + T_MIIMCOM, 0);
        wr32(TSEC1 + T_MIIMCFG, MIIMCFG_CLK28);
        for (n = 0; n < 200000; n++)
        {
            if (!(rd32(TSEC1 + T_MIIMIND) & MIIMIND_BUSY))
            {
                break;
            }
        }
        if (rd32(TSEC1 + T_MIIMIND) & MIIMIND_BUSY)
        {
            printf("  MDIO: the management interface stays busy: no scan\n");
        }
        else
        {
            phyAddr = mdioScan();
            if (phyAddr >= 0)
            {
                printf("\n");
                showPhyAll((ULONG)phyAddr);
                if (phyReset)
                {
                    printf("\n");
                    phyResetSearch((ULONG)phyAddr);
                }
            }
            else if (phyReset)
            {
                printf("  PHYRESET: no PHY answered, nothing reset\n");
            }
        }
        wr32(TSEC1 + T_MIIMCOM, savedCom);
        wr32(TSEC1 + T_MIIMADD, savedAdd);
        wr32(TSEC1 + T_MIIMCFG, savedCfg);
    }
    printf("\n");

    /* the I2C EEPROMs, through I2C1 */
    if (!t2cm)
    {
        printf("  I2C1: its clock is off (SCCR TSEC2CM): not used\n");
    }
    else
    {
        i2cAdr   = rd8(I2C1 + I2C_ADR);
        i2cFdr   = rd8(I2C1 + I2C_FDR);
        i2cCr    = rd8(I2C1 + I2C_CR);
        i2cSr    = rd8(I2C1 + I2C_SR);
        i2cDfsrr = rd8(I2C1 + I2C_DFSRR);
        printf("  I2C1: ADR 0x%02lx  FDR 0x%02lx  CR 0x%02lx  SR 0x%02lx  DFSRR 0x%02lx before the reads\n",
               i2cAdr, i2cFdr, i2cCr, i2cSr, i2cDfsrr);
        if (i2cSr & SR_MBB)
        {
            printf("  I2C1: the bus is busy: not used\n");
        }
        else
        {
            wr8(I2C1 + I2C_FDR, FDR_SLOW);
            wr8(I2C1 + I2C_CR, CR_MEN);
            for (addr = EEPROM_FIRST; addr <= EEPROM_LAST; addr++)
            {
                got = i2cRead(addr, dump, 1);
                if (got == 0)
                {
                    printf("  I2C 0x%02lx: no acknowledge\n", addr);
                    continue;
                }
                if (got < 0)
                {
                    printf("  I2C 0x%02lx: the read failed (%ld: -1 timeout, -2 arbitration lost, -3 bus busy): the I2C part stops\n",
                           addr, got);
                    break;
                }
                got = i2cRead(addr, dump, DUMP_BYTES);
                if (got != DUMP_BYTES)
                {
                    printf("  I2C 0x%02lx: answered, but the long read failed (%ld): the I2C part stops\n", addr, got);
                    break;
                }
                showDump(addr, DUMP_BYTES);
            }
            wr8(I2C1 + I2C_CR, i2cCr);
            wr8(I2C1 + I2C_FDR, i2cFdr);
        }
    }

    CloseLibrary(PowerPCBase);
    printf("\ndone\n");
    return 0;
}
