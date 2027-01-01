/*
 * k1probe.c -- how a K1 or a PCI M1 is set up, seen from the 68k, and whether one of its PCI windows lies on another card; it only reads, run it before powerpc.library is opened.
 */

#include <exec/types.h>
#include <exec/libraries.h>
#include <exec/execbase.h>
#include <dos/dos.h>
#include <utility/tagitem.h>
#include <libraries/prometheus.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/prometheus.h>
#include <proto/openpci.h>

#include <stdio.h>
#include <stdarg.h>

struct Library *PrometheusBase;
struct Library *OpenPciBase;            /* set: everything goes through openpci.library */

#define VENDOR_FREESCALE 0x1957         /* lib/constants.h */
#define DEVICE_MPC8343E  0x0086
#define OPENPCI_VERSION  40             /* lib/librev.h, VERPCIO */
#define SPRIDR_PART      0x8036UL
#define LOGNAME          "k1probe.log"

#define PCI_BAR_FIRST    0x10
#define PCI_BARS         6
#define PCI_ANY          0xFFFF         /* pci_find_device: every card */
#define PCI_FUNCTION     0x44           /* the chip's PCI function register, CFG_LOCK (p. 614) */

#define OFF_SPRIDR       0x00108UL
#define OFF_RCWHR        0x00904UL
#define OFF_DDRCFG       0x02110UL
#define OFF_CS0CONFIG    0x02080UL
#define OFF_PITAR0       0x08568UL
#define OFF_PIBAR0       0x08570UL
#define OFF_PIWAR0       0x08578UL

#define RCWHR_COREDIS    0x08000000UL   /* bit 4 */
#define RCWHR_BMS        0x04000000UL   /* bit 5 */
#define TOPBIT           0x80000000UL   /* CS0_EN, MEM_EN, PIWAR EN, LAWAR EN */

#define INITDATA         0x13000UL      /* the library's set-up block in the card's RAM */

static ULONG immr;
static PCIBoard *card;

static char logText[6000];              /* what the log file does not have yet */
static ULONG logUsed;

/* adds the kept text to the log file and closes it: then it is on the disk */
static void writeLog(void)
{
    BPTR fh;

    if (logUsed && (fh = Open((STRPTR)LOGNAME, MODE_READWRITE)))
    {
        Seek(fh, 0, OFFSET_END);
        Write(fh, logText, logUsed);
        Close(fh);
    }
    logUsed = 0;
}

static void out(const char *format, ...)
{
    static char line[400];
    va_list args;
    ULONG i;

    va_start(args, format);
    vsprintf(line, format, args);
    va_end(args);
    printf("%s", line);
    fflush(stdout);
    if (logUsed + sizeof(line) > sizeof(logText))
    {
        writeLog();
    }
    for (i = 0; line[i]; i++)
    {
        logText[logUsed++] = line[i];
    }
}

#ifdef __mc68000__
/* always one move.l: GCC 6.5 makes a byte access of a volatile longword when only one bit of it counts */
static inline __attribute__((always_inline)) ULONG RD32(ULONG address)
{
    ULONG value;

    __asm volatile ("move.l %1,%0" : "=d" (value) : "m" (*(volatile ULONG *)address) : "cc", "memory");
    return value;
}
#else
#define RD32(address) (*(volatile ULONG *)(address))
#endif

static ULONG rd32(ULONG off)
{
    return RD32(immr + off);
}

static UWORD configWord(UBYTE off)
{
    if (OpenPciBase)
    {
        return pci_read_config_word(off, card);
    }
    return Prm_ReadConfigWord(card, off);
}

static ULONG configLongOf(PCIBoard *board, UBYTE off)
{
    if (OpenPciBase)
    {
        return pci_read_config_long(off, (struct pci_dev *)board);
    }
    return Prm_ReadConfigLong(board, off);
}

static ULONG configLong(UBYTE off)
{
    return configLongOf(card, off);
}

static PCIBoard *findCard(void)
{
    if (OpenPciBase)
    {
        return (PCIBoard *)pci_find_device(VENDOR_FREESCALE, DEVICE_MPC8343E, NULL);
    }
    return Prm_FindBoardTags(NULL, PRM_Vendor, VENDOR_FREESCALE, PRM_Device, DEVICE_MPC8343E, TAG_END);
}

/* every card there is, NULL after the last one */
static PCIBoard *nextCard(PCIBoard *previous)
{
    if (OpenPciBase)
    {
        return (PCIBoard *)pci_find_device(PCI_ANY, PCI_ANY, (struct pci_dev *)previous);
    }
    return Prm_FindBoardTags(previous, TAG_END);
}

/* what the library knows about a card: an address as the 68k sees it, or a size; 0 = nothing */
static ULONG attribute(PCIBoard *board, ULONG tag)
{
    ULONG value = 0;

    if (OpenPciBase)
    {
        struct TagItem tags[2];

        tags[0].ti_Tag  = tag;
        tags[0].ti_Data = (ULONG)&value;
        tags[1].ti_Tag  = TAG_END;
        tags[1].ti_Data = 0;
        GetBoardAttrsA((struct pci_dev *)board, tags);
        return value;
    }
    Prm_GetBoardAttrsTags(board, tag, (ULONG)&value, TAG_END);
    return value;
}

#define KNOWN     1                     /* the M1's value is on record */
#define UNKNOWN   0

struct Row
{
    ULONG off;
    const char *name;
    ULONG known;
    ULONG m1;
};

static const struct Row systemRows[] =
{
    { 0x00000, "IMMRBAR    registers, local address", UNKNOWN, 0 },
    { 0x00100, "SGPRL      ready flag (AA......)",     KNOWN, 0xAA000001UL },
    { 0x00104, "SGPRH",                                KNOWN, 0x00001100UL },
    { 0x00108, "SPRIDR     chip",                      KNOWN, 0x80360101UL },
    { 0x00110, "SPCR",                                 KNOWN, 0x00400000UL },
    { 0x00114, "SICRL",                                KNOWN, 0xC0000000UL },
    { 0x00118, "SICRH",                                KNOWN, 0x00002002UL },
    { 0x00120, "I/O delay 1",                          KNOWN, 0x55415540UL },
    { 0x00124, "I/O delay 2",                          KNOWN, 0x2AAA6AA9UL },
    { 0x00128, "DDRCDR",                             UNKNOWN, 0 },
    { 0x0012C, "DDRDSR",                             UNKNOWN, 0 },
    { 0x00204, "SWCRR      watchdog",                UNKNOWN, 0 },
    { 0x00208, "SWCNR      watchdog count",          UNKNOWN, 0 },
    { 0x00900, "RCWLR      reset word, low",           KNOWN, 0x04230000UL },
    { 0x00904, "RCWHR      reset word, high",          KNOWN, 0x00600000UL },
    { 0x00910, "RSR        reset status",              KNOWN, 0x00000000UL },
    { 0x00914, "RMR        reset mode",                KNOWN, 0x00000000UL },
    { 0x00920, "RCER       reset enable",            UNKNOWN, 0 },
    { 0x00A00, "SPMR       PLLs",                      KNOWN, 0x04A30000UL },
    { 0x00A04, "OCCR",                                 KNOWN, 0x00000000UL },
    { 0x00A08, "SCCR       clocks",                    KNOWN, 0x7FFFFFFFUL },
    { 0, NULL, 0, 0 }
};

static const struct Row mapRows[] =
{
    { 0x00020, "LBLAWBAR0  flash",                     KNOWN, 0xFF800000UL },
    { 0x00024, "LBLAWAR0",                             KNOWN, 0x80000016UL },
    { 0x00028, "LBLAWBAR1",                            KNOWN, 0x00000000UL },
    { 0x0002C, "LBLAWAR1",                             KNOWN, 0x00000000UL },
    { 0x00030, "LBLAWBAR2",                            KNOWN, 0xFC000000UL },
    { 0x00034, "LBLAWAR2",                             KNOWN, 0x8000000EUL },
    { 0x00038, "LBLAWBAR3",                            KNOWN, 0xFC010000UL },
    { 0x0003C, "LBLAWAR3",                             KNOWN, 0x8000000EUL },
    { 0x00060, "PCILAWBAR0",                           KNOWN, 0x00000000UL },
    { 0x00064, "PCILAWAR0",                            KNOWN, 0x00000016UL },
    { 0x00068, "PCILAWBAR1 set by the library",      UNKNOWN, 0 },
    { 0x0006C, "PCILAWAR1  set by the library",      UNKNOWN, 0 },
    { 0x000A0, "DDRLAWBAR0 RAM, local address",        KNOWN, 0x00000000UL },
    { 0x000A4, "DDRLAWAR0  80000019 = 64 MB",          KNOWN, 0x80000019UL },
    { 0x000A8, "DDRLAWBAR1",                         UNKNOWN, 0 },
    { 0x000AC, "DDRLAWAR1",                          UNKNOWN, 0 },
    { 0x05000, "BR0        flash",                     KNOWN, 0xFF801001UL },
    { 0x05004, "OR0",                                  KNOWN, 0xFF806FF7UL },
    { 0x05008, "BR1",                                  KNOWN, 0xFC010881UL },
    { 0x0500C, "OR1",                                  KNOWN, 0xFFFFF106UL },
    { 0x05010, "BR2",                                  KNOWN, 0xFC000801UL },
    { 0x05014, "OR2",                                  KNOWN, 0xFFFFEC06UL },
    { 0x050D0, "LBCR",                                 KNOWN, 0x00020000UL },
    { 0x050D4, "LCRR",                                 KNOWN, 0x80000008UL },
    { 0, NULL, 0, 0 }
};

static const struct Row ddrRows[] =
{
    { 0x02000, "CS0_BNDS",            UNKNOWN, 0 },
    { 0x02008, "CS1_BNDS",            UNKNOWN, 0 },
    { 0x02010, "CS2_BNDS",            UNKNOWN, 0 },
    { 0x02018, "CS3_BNDS",            UNKNOWN, 0 },
    { 0x02080, "CS0_CONFIG",          UNKNOWN, 0 },
    { 0x02084, "CS1_CONFIG",          UNKNOWN, 0 },
    { 0x02088, "CS2_CONFIG",          UNKNOWN, 0 },
    { 0x0208C, "CS3_CONFIG",          UNKNOWN, 0 },
    { 0x02100, "TIMING_CFG_3",        UNKNOWN, 0 },
    { 0x02104, "TIMING_CFG_0",        UNKNOWN, 0 },
    { 0x02108, "TIMING_CFG_1",        UNKNOWN, 0 },
    { 0x0210C, "TIMING_CFG_2",        UNKNOWN, 0 },
    { 0x02110, "DDR_SDRAM_CFG",       UNKNOWN, 0 },
    { 0x02114, "DDR_SDRAM_CFG_2",     UNKNOWN, 0 },
    { 0x02118, "DDR_SDRAM_MODE",      UNKNOWN, 0 },
    { 0x0211C, "DDR_SDRAM_MODE_2",    UNKNOWN, 0 },
    { 0x02124, "DDR_SDRAM_INTERVAL",  UNKNOWN, 0 },
    { 0x02130, "DDR_SDRAM_CLK_CNTL",  UNKNOWN, 0 },
    { 0x02E40, "ERR_DETECT",          UNKNOWN, 0 },
    { 0x02E44, "ERR_DISABLE",         UNKNOWN, 0 },
    { 0x02E4C, "CAPTURE_ATTRIBUTES",  UNKNOWN, 0 },
    { 0x02E50, "CAPTURE_ADDRESS",     UNKNOWN, 0 },
    { 0x02E58, "ERR_SBE",             UNKNOWN, 0 },
    { 0, NULL, 0, 0 }
};

static const struct Row pciRows[] =
{
    { 0x08568, "PITAR0     BAR1's window, local",   UNKNOWN, 0 },
    { 0x08570, "PIBAR0     BAR1's window, PCI",     UNKNOWN, 0 },
    { 0x08578, "PIWAR0     BAR1's window, size",    UNKNOWN, 0 },
    { 0x08550, "PITAR1",                            UNKNOWN, 0 },
    { 0x08558, "PIBAR1",                            UNKNOWN, 0 },
    { 0x0855C, "PIEBAR1",                           UNKNOWN, 0 },
    { 0x08560, "PIWAR1",                            UNKNOWN, 0 },
    { 0x08538, "PITAR2",                            UNKNOWN, 0 },
    { 0x08540, "PIBAR2",                            UNKNOWN, 0 },
    { 0x08544, "PIEBAR2",                           UNKNOWN, 0 },
    { 0x08548, "PIWAR2",                            UNKNOWN, 0 },
    { 0x08400, "POTAR0",                            UNKNOWN, 0 },
    { 0x08408, "POBAR0",                            UNKNOWN, 0 },
    { 0x08410, "POCMR0",                            UNKNOWN, 0 },
    { 0x08500, "PCI_ESR    PCI errors",             UNKNOWN, 0 },
    { 0x0850C, "PCI_EATCR",                         UNKNOWN, 0 },
    { 0x08510, "PCI_EACR   PCI error address",      UNKNOWN, 0 },
    { 0x08520, "PCI_GCR",                           UNKNOWN, 0 },
    { 0x08524, "PCI_ECR",                           UNKNOWN, 0 },
    { 0x08528, "PCI_GSR",                           UNKNOWN, 0 },
    { 0, NULL, 0, 0 }
};

static const struct Row errorRows[] =
{
    { 0x00800, "ACR        arbiter",                   KNOWN, 0x00100000UL },
    { 0x00804, "ATR",                                UNKNOWN, 0 },
    { 0x0080C, "AER        bus errors",              UNKNOWN, 0 },
    { 0x00818, "AEATR      first error, who",        UNKNOWN, 0 },
    { 0x0081C, "AEADR      first error, address",    UNKNOWN, 0 },
    { 0x050B0, "LTESR      local bus errors",        UNKNOWN, 0 },
    { 0x050BC, "LTEATR",                             UNKNOWN, 0 },
    { 0x050C0, "LTEAR      local bus error address", UNKNOWN, 0 },
    { 0, NULL, 0, 0 }
};

/* shows one table, returns how many values are not the M1's */
static ULONG showRows(const char *title, const struct Row *row)
{
    ULONG value, different = 0;

    out("\n%s\n", title);
    for (; row->name; row++)
    {
        value = rd32(row->off);
        if (!row->known)
        {
            out("  %05lx %-34s %08lx  M1 not recorded\n", row->off, row->name, value);
        }
        else if (value == row->m1)
        {
            out("  %05lx %-34s %08lx  as the M1\n", row->off, row->name, value);
        }
        else
        {
            out("  %05lx %-34s %08lx  M1 %08lx  DIFFERENT\n", row->off, row->name, value, row->m1);
            different++;
        }
    }
    writeLog();
    return different;
}

static void showConfig(void)
{
    ULONG i, a, b, c;

    a = configLong(0x00);
    b = configLong(0x08);
    out("\nPCI CONFIGURATION\n");
    out("  ID %08lx  class and revision %08lx\n", a, b);
    a = configWord(0x04);
    b = configWord(0x06);
    c = configWord(PCI_FUNCTION);
    out("  command %04lx  status %04lx  register 44 %04lx\n", a, b, c);
    for (i = 0; i < PCI_BARS; i++)
    {
        a = configLong((UBYTE)(PCI_BAR_FIRST + 4 * i));
        out("  BAR%lu %08lx\n", i, a);
    }
}

/* one of the card's three inbound windows: its registers (MPC8349EA RM, PDF p. 117 and 599-601) */
struct CardWindow
{
    ULONG pibar;                                /* bits 43-12 of the PCI address */
    ULONG piebar;                               /* bits 63-44, 0 = the window has no such register */
    ULONG piwar;                                /* the top bit: on; the low 6 bits N: 2^(N+1) bytes */
    const char *name;
    ULONG first, last;                          /* found by readWindows, PCI addresses */
    int open;                                   /* on, and below 4 GB */
};

static struct CardWindow windows[] =
{
    { OFF_PIBAR0, 0,         OFF_PIWAR0, "BAR1, the RAM",            0, 0, 0 },
    { 0x08558UL,  0x0855CUL, 0x08560UL,  "BAR2 and BAR3, the flash", 0, 0, 0 },
    { 0x08540UL,  0x08544UL, 0x08548UL,  "BAR4 and BAR5",            0, 0, 0 },
};

#define WINDOWS ((ULONG)(sizeof(windows) / sizeof(windows[0])))

static void readWindows(void)
{
    ULONG i, pibar, piebar, piwar, field, kb;

    for (i = 0; i < WINDOWS; i++)
    {
        struct CardWindow *w = &windows[i];

        pibar  = rd32(w->pibar);
        piebar = w->piebar ? rd32(w->piebar) : 0;
        piwar  = rd32(w->piwar);
        field  = piwar & 0x3FUL;
        w->open = 0;
        if (!(piwar & TOPBIT))
        {
            out("  window %lu, %s: off\n", i, w->name);
        }
        else if ((field < 0x0B) || (field > 0x1E))
        {
            out("  window %lu, %s: on, size field %02lx is not in the manual\n", i, w->name, field);
        }
        else
        {
            kb = 1UL << (field + 1 - 10);
            if ((pibar & 0xFFF00000UL) || piebar)
            {
                out("  window %lu, %s: on, %lu KB, at 4 GB or above\n", i, w->name, kb);
            }
            else
            {
                w->first = pibar << 12;
                w->last  = w->first + ((kb << 10) - 1);
                w->open  = 1;
                out("  window %lu, %s: on, %lu KB, %08lx to %08lx\n", i, w->name, kb, w->first, w->last);
            }
        }
    }
}

/* 0 = no window lies on another card, 20 = at least one does */
static int showOverlaps(ULONG boardBase)
{
    PCIBoard *other = NULL;
    ULONG bar, i, id, vendor, device, size, first, last, areas = 0, clashes = 0;

    out("\nTHE CARD'S WINDOWS AND THE OTHER CARDS, PCI addresses (the 68k's: %08lx more)\n", boardBase);
    readWindows();

    while ((other = nextCard(other)))
    {
        if (other == card)
        {
            continue;
        }
        id     = configLongOf(other, 0x00);
        vendor = id & 0xFFFFUL;
        device = id >> 16;
        for (bar = 0; bar < PCI_BARS; bar++)
        {
            size = attribute(other, PRM_MemorySize0 + bar);
            if (!size || (configLongOf(other, (UBYTE)(PCI_BAR_FIRST + 4 * bar)) & 1UL))
            {
                continue;                       /* not there, or I/O */
            }
            first = attribute(other, PRM_MemoryAddr0 + bar) - boardBase;
            last  = first + (size - 1);
            out("  %04lx:%04lx BAR%lu: %08lx to %08lx\n", vendor, device, bar, first, last);
            areas++;
            for (i = 0; i < WINDOWS; i++)
            {
                if (windows[i].open && (windows[i].first <= last) && (first <= windows[i].last))
                {
                    out("    WINDOW %lu LIES ON IT\n", i);
                    clashes++;
                }
            }
        }
    }

    if (clashes)
    {
        out("  FAIL: both cards answer at the same addresses\n");
    }
    else
    {
        out("  PASS: no open window lies on another card (%lu pieces of memory compared)\n", areas);
    }
    writeLog();
    return clashes ? 20 : 0;
}

static const char *statusName(ULONG status)
{
    switch (status)
    {
        case 0xABCDABCDUL: return "the library wrote it, the PPC did not change it";
        case 0x494E4954UL: return "INIT: the PPC runs our set-up code";
        case 0x426F6F6EUL: return "the PPC finished its set-up";
        case 0xFFFFFFFFUL: return "all ones: the card did not answer";
    }
    return "not a value of the library";
}

static void showWords(ULONG ram, ULONG first, ULONG last)
{
    ULONG off, value;

    for (off = first; off < last; off += 4)
    {
        value = RD32(ram + off);
        if ((off == first) || !(off & 15))
        {
            out("%s  %05lx ", (off == first) ? "" : "\n", off);
        }
        out(" %08lx", value);
    }
    out("\n");
}

/* 0 = read, 10 = not read */
static int showRam(ULONG boardBase)
{
    ULONG bar1, pibar, pitar, piwar, sizeField, ram, status;
    const char *state;

    bar1  = configLong(PCI_BAR_FIRST + 4) & 0xFFFFFFF0UL;
    pibar = rd32(OFF_PIBAR0) << 12;
    pitar = rd32(OFF_PITAR0) << 12;
    piwar = rd32(OFF_PIWAR0);
    sizeField = piwar & 0x3FUL;
    state = (piwar & TOPBIT) ? "on" : "OFF";

    out("\nTHE CARD'S RAM, through BAR1\n");
    out("  BAR1 holds PCI address %08lx. The card's window: PCI %08lx, local %08lx, size field %02lx, %s\n",
        bar1, pibar, pitar, sizeField, state);

    if (!(rd32(OFF_DDRCFG) & TOPBIT) || !(rd32(OFF_CS0CONFIG) & TOPBIT))
    {
        out("  NOT READ: the DDR controller is off.\n");
        return 10;
    }
    if (!bar1 || (bar1 != pibar) || pitar || !(piwar & TOPBIT) || (sizeField < 0x10) || (sizeField > 0x1E))
    {
        out("  NOT READ: the window is not open at BAR1's address, or does not show local address 0.\n");
        return 10;
    }

    ram = boardBase + bar1;
    out("  The 68k reads it at %08lx. If nothing follows here, the card did not answer.\n", ram);
    writeLog();

    showWords(ram, 0x000, 0x010);
    showWords(ram, 0x0F0, 0x110);               /* 00100: where the PPC starts */
    showWords(ram, 0x1E0, 0x1E4);
    showWords(ram, INITDATA, INITDATA + 0x60);
    status = RD32(ram + INITDATA + 4);
    out("  13004 is the library's status word, %08lx: %s\n", status, statusName(status));
    return 0;
}

static int run(void)
{
    ULONG rcwhr, different, bar0, value;
    const char *first, *second;
    int rc, clash;

    card = findCard();
    if (!card)
    {
        out("No K1 or PCI M1 found.\n");
        return 5;
    }
    showConfig();

    immr = attribute(card, PRM_MemoryAddr0);
    out("  the 68k sees BAR0, the registers, at %08lx\n", immr);
    writeLog();
    if (!immr)
    {
        out("BAR0 has no address: the registers cannot be read.\n");
        return 5;
    }
    value = rd32(OFF_SPRIDR);
    if ((value >> 16) != SPRIDR_PART)
    {
        out("SPRIDR reads %08lx, not 8036xxxx: this is not the card's register block.\n", value);
        return 5;
    }

    different  = showRows("SYSTEM", systemRows);
    different += showRows("LOCAL MEMORY MAP", mapRows);
    different += showRows("DDR CONTROLLER", ddrRows);
    different += showRows("PCI WINDOWS", pciRows);
    different += showRows("BUS ERRORS", errorRows);

    rcwhr = rd32(OFF_RCWHR);
    out("\nIN WORDS\n");
    first = (rcwhr & RCWHR_BMS) ? "FFF00100, IN THE FLASH" : "00000100, in the RAM";
    out("  after a reset the PPC starts at %s (RCWHR BMS)\n", first);
    first = (rcwhr & RCWHR_COREDIS) ? "HELD" : "not held";
    out("  after a reset the PPC is %s (RCWHR COREDIS)\n", first);
    first  = (rd32(OFF_DDRCFG) & TOPBIT) ? "on" : "OFF";
    second = (rd32(OFF_CS0CONFIG) & TOPBIT) ? "on" : "OFF";
    out("  the DDR controller is %s, its first bank is %s\n", first, second);
    out("  %lu values are not the M1's\n", different);

    bar0 = configLong(PCI_BAR_FIRST) & 0xFFFFFFF0UL;
    clash = showOverlaps(immr - bar0);
    rc = showRam(immr - bar0);
    if (clash)
    {
        rc = clash;
    }
    out("\nDone. All of this was added to %s.\n", LOGNAME);
    return rc;
}

int main(int argc, char **argv)
{
    struct Node *loaded;
    const char *where;
    ULONG version, revision;
    int rc = 5;

    Forbid();
    loaded = FindName(&SysBase->LibList, (STRPTR)"powerpc.library");
    Permit();

    where = loaded ? "IN MEMORY" : "not in memory";
    out("\n=== k1probe 2, 1 Jan 2027. It only reads. powerpc.library is %s.\n", where);

    if ((OpenPciBase = OpenLibrary("openpci.library", OPENPCI_VERSION)))
    {
        version  = OpenPciBase->lib_Version;
        revision = OpenPciBase->lib_Revision;
        out("Through openpci.library %lu.%lu\n", version, revision);
        rc = run();
        CloseLibrary(OpenPciBase);
    }
    else if ((PrometheusBase = OpenLibrary("prometheus.library", 4)))
    {
        version  = PrometheusBase->lib_Version;
        revision = PrometheusBase->lib_Revision;
        out("Through prometheus.library %lu.%lu\n", version, revision);
        rc = run();
        CloseLibrary(PrometheusBase);
    }
    else
    {
        out("No openpci.library and no prometheus.library.\n");
    }

    writeLog();
    return rc;
}
