/*
 * ppcpath.c -- the PPC's own paths to the Radeon and to its RAM, timed on the card that is in.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define _LVOOpenLibrary                 -552
#define _LVOCloseLibrary                -414
#define _LVODelay                       -198
#define _LVOPrm_FindBoardTagList        -30
#define _LVOPrm_GetBoardAttrsTagList    -36

/* the library base, as tests/gortwatch reads it */
#define OFFS_DEVICEID   0x40
#define OFFS_BRIDGECFG  0x44
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL

/* pci-sdk/include/libraries/prometheus.h */
#define PRM_Vendor      0x6EDA0000UL
#define PRM_Device      0x6EDA0001UL
#define PRM_MemoryAddr0 0x6EDA0010UL
#define PRM_MemoryAddr2 0x6EDA0012UL
#define PRM_MemorySize0 0x6EDA0020UL
#define PRM_MemorySize2 0x6EDA0022UL

/* lib/constants.h */
#define VENDOR_ATI      0x1002UL
#define VENDOR_3DFX     0x121AUL
#define DEVICE_VOODOO45 0x0009UL
#define DEVICE_VOODOO3  0x0005UL

#define REG_BIOS_SCRATCH 0x0010UL
#define REG_CP_CSQ_CNTL  0x0740UL
#define REG_CP_CSQ_STAT  0x07F8UL
#define REG_RBBM_STATUS  0x0E40UL

#define REPS            64UL
#define REPS_COPY       16UL
#define VRAM_LINES      256UL                   /* 8 KB */
#define VRAM_BYTES      (VRAM_LINES * 32UL)
#define RAM_LINES       8192UL                  /* 256 KB */
#define RAM_BYTES       (RAM_LINES * 32UL)
#define L1_LINES        128UL                   /* 4 KB */
#define L1_BYTES        (L1_LINES * 32UL)
#define CHAIN_N         25000UL                 /* times four steps */

#define ALIGN32(p)      ((((ULONG)(p)) + 31UL) & ~31UL)

static const ULONG atiList[] = { 0x5960UL, 0x5961UL, 0x5962UL, 0x5C63UL, 0x5964UL, 0x514CUL, 0x5159UL, 0 };

static const ULONG kList[] = { 0, 8, 16, 32, 64, 128, 256, 1024 };
#define N_K             8

/* ppcpath.s */
extern ULONG ppReadDep(ULONG addr, ULONG n);
extern ULONG ppReadPair(ULONG addr, ULONG n);
extern ULONG ppWriteRead(ULONG regs, ULONG n8, ULONG* vals);
extern ULONG ppWriteSame(ULONG reg, ULONG n8, ULONG val);
extern ULONG ppCopy(ULONG dst, ULONG src, ULONG lines, ULONG drain);
extern ULONG ppCopyF(ULONG dst, ULONG src, ULONG lines, ULONG drain);
extern ULONG ppSum(ULONG src, ULONG lines);
extern ULONG ppFill(ULONG dst, ULONG lines, ULONG val);
extern ULONG ppIntChain(ULONG n);
extern ULONG ppFpChain(ULONG n, double* k);

ASMFUNC0(ULONG, tbNow, "\tmftb\tr3")
ASMFUNC1(void, dcbfLine, ULONG, "\tdcbf\t0,r3")
ASMFUNC0(void, syncAll, "\tsync")

/*
 * Where the 68k reads the tags and writes the answers: PPC RAM, flushed from the PPC's data cache
 * before each call and again after it. The two pads keep every other variable out of its cache lines.
 */
static volatile struct
{
    ULONG           padA[8];
    struct TagItem  find[3];
    struct TagItem  attrs[5];
    ULONG           vram;
    ULONG           vramSize;
    ULONG           regs;
    ULONG           regsSize;
    char            name[24];
    ULONG           padB[8];
} g_prm;

static UBYTE  g_vbufRaw[VRAM_BYTES + 32];
static UBYTE  g_imgRaw[VRAM_BYTES + 32];
static UBYTE  g_chkRaw[VRAM_BYTES + 32];
static UBYTE  g_ramRaw[2 * RAM_BYTES + 32];
static UBYTE  g_l1Raw[L1_BYTES + 32];
static double g_fk[2] = { 0.5, 1.0 };
static ULONG  g_vals[8];

static ULONG  g_t[REPS];
static ULONG  g_sorted[REPS];

/* ticks of the time base in a millisecond (measured), and nanoseconds a tick */
static ULONG  g_D = 1;
static double g_nsTick = 1.0;

static char   g_fbuf[16][24];
static ULONG  g_fi;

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

/* one 68k library call: PP_Code the base, a6 the base as well (tests/README, the second rule) */
static ULONG libcall(APTR base, LONG lvo, ULONG d0, ULONG d1, ULONG a0, ULONG a1)
{
    struct PPCArgs pa;

    clearArgs(&pa);
    pa.PP_Code           = base;
    pa.PP_Offset         = lvo;
    pa.PP_Regs[PPREG_A6] = (ULONG)base;
    pa.PP_Regs[PPREG_D0] = d0;
    pa.PP_Regs[PPREG_D1] = d1;
    pa.PP_Regs[PPREG_A0] = a0;
    pa.PP_Regs[PPREG_A1] = a1;
    Run68K(&pa);
    return pa.PP_Regs[PPREG_D0];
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
        dcbfLine(a);
    }
    syncAll();
}

static void flushPrm(void)
{
    flushRange((ULONG)&g_prm.find[0], (ULONG)&g_prm.padB[0] - (ULONG)&g_prm.find[0]);
}

static ULONG rd32(ULONG a)
{
    return *(volatile ULONG*)a;
}

static ULONG findBoard(APTR prm, ULONG vendor, ULONG device)
{
    g_prm.find[0].ti_Tag  = PRM_Vendor;
    g_prm.find[0].ti_Data = vendor;
    g_prm.find[1].ti_Tag  = PRM_Device;
    g_prm.find[1].ti_Data = device;
    g_prm.find[2].ti_Tag  = TAG_END;
    g_prm.find[2].ti_Data = 0;
    flushPrm();
    return libcall(prm, _LVOPrm_FindBoardTagList, 0, 0, 0, (ULONG)&g_prm.find[0]);
}

static void boardAttrs(APTR prm, ULONG board)
{
    g_prm.vram     = 0;
    g_prm.vramSize = 0;
    g_prm.regs     = 0;
    g_prm.regsSize = 0;
    g_prm.attrs[0].ti_Tag  = PRM_MemoryAddr0;
    g_prm.attrs[0].ti_Data = (ULONG)&g_prm.vram;
    g_prm.attrs[1].ti_Tag  = PRM_MemorySize0;
    g_prm.attrs[1].ti_Data = (ULONG)&g_prm.vramSize;
    g_prm.attrs[2].ti_Tag  = PRM_MemoryAddr2;
    g_prm.attrs[2].ti_Data = (ULONG)&g_prm.regs;
    g_prm.attrs[3].ti_Tag  = PRM_MemorySize2;
    g_prm.attrs[3].ti_Data = (ULONG)&g_prm.regsSize;
    g_prm.attrs[4].ti_Tag  = TAG_END;
    g_prm.attrs[4].ti_Data = 0;
    flushPrm();
    libcall(prm, _LVOPrm_GetBoardAttrsTagList, 0, 0, board, (ULONG)&g_prm.attrs[0]);
    flushPrm();                                 /* the 68k wrote the answers: drop any copy the PPC holds */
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

static void minMed(ULONG n, ULONG* mn, ULONG* md)
{
    ULONG i;

    for (i = 0; i < n; i++)
    {
        g_sorted[i] = g_t[i];
    }
    sortUL(g_sorted, n);
    *mn = g_sorted[0];
    *md = g_sorted[n / 2];
}

/* a value with one decimal, in one of sixteen rotating buffers */
static const char* fx(double v)
{
    char* b = g_fbuf[g_fi & 15];
    ULONG w, t;

    g_fi++;
    if (v < 0.0)
    {
        v = 0.0;
    }
    v = v + 0.05;
    w = (ULONG)v;
    t = (ULONG)((v - (double)w) * 10.0);
    if (t > 9)
    {
        t = 9;
    }
    sprintf(b, "%lu.%lu", w, t);
    return b;
}

static double nsOf(ULONG ticks, ULONG ops)
{
    return ((double)ticks * g_nsTick) / (double)ops;
}

static double mbsOf(ULONG ticks, ULONG bytes)
{
    double ns = (double)ticks * g_nsTick;

    if (ns <= 0.0)
    {
        return 0.0;
    }
    return ((double)bytes * 1000.0) / ns;       /* bytes a nanosecond times 1000 = MB a second */
}

int main(void)
{
    struct Library* sysBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    struct Library* dosBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_DosLib;
    ULONG dev = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DEVICEID);
    ULONG cfg = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_BRIDGECFG);
    ULONG busclock, cpuclock, modelD, ticksCal, ratio100, t0, t1;
    ULONG prm, board = 0, devId = 0, vram, vramSize, regs, regsSize, window;
    ULONG i, k, mn, md, md0, region, vbuf, img, chk, src, dst, l1, bad, firstBad;
    ULONG rdLat = 0, rdPair = 0, stStream = 0, vmRead = 0, vmStw = 0, vmStfd = 0;
    ULONG ramCp = 0, ramCpF = 0, intStep = 0, fpStep = 0;
    const char* s;

    printf("ppcpath -- the PPC's own paths to the Radeon and to its RAM, on the card that is in (G1 I)\n\n");
    printf("  card: %s, device id 0x%04lx, the card's registers at 0x%08lx\n", card(dev), dev, cfg);

    if ((dev != DEVICE_MPC8343E) && (dev != DEVICE_MPC8314E))
    {
        printf("  the K1 and the M1s only\n\nINCONCLUSIVE\n");
        return 5;
    }

    /* the clocks */
    busclock = getInfo1(GETINFO_BUSCLOCK);
    cpuclock = getInfo1(GETINFO_CPUCLOCK);
    modelD   = busclock / 4000UL;
    t0 = tbNow();
    libcall((APTR)dosBase, _LVODelay, 0, 100, 0, 0);
    t1 = tbNow();
    ticksCal = t1 - t0;
    printf("  CLOCKS (the library's GetInfo): CPU %lu Hz, bus %lu Hz; the time base should tick %lu times a\n"
           "  millisecond (bus / 4).\n", cpuclock, busclock, modelD);
    if (ticksCal > 2000UL)
    {
        g_D = ticksCal / 2000UL;
        ratio100 = modelD ? ((g_D * 100UL) / modelD) : 0;
        printf("  dos Delay(100) through Run68K, 2.00 s give or take one tick of 20 ms, took %lu ticks: %lu a\n"
               "  millisecond, %lu percent of the model. Every time below uses the measured rate.\n",
               ticksCal, g_D, ratio100);
    }
    else
    {
        g_D = modelD ? modelD : 1;
        printf("  the clock could not be measured: the model's rate is used.\n");
    }
    g_nsTick = 1000000.0 / (double)g_D;

    /* the Radeon, as the library finds it */
    s = "prometheus.library";
    for (i = 0; s[i]; i++)
    {
        g_prm.name[i] = s[i];
    }
    g_prm.name[i] = 0;
    flushPrm();
    prm = libcall(sysBase, _LVOOpenLibrary, 0, 0, 0, (ULONG)&g_prm.name[0]);
    if (!prm)
    {
        printf("  prometheus.library does not open\n\nINCONCLUSIVE\n");
        return 5;
    }
    if (findBoard((APTR)prm, VENDOR_3DFX, DEVICE_VOODOO45) || findBoard((APTR)prm, VENDOR_3DFX, DEVICE_VOODOO3))
    {
        printf("  a Voodoo is in: the library maps it and not a Radeon (lib/libinit.c:731-752)\n\nINCONCLUSIVE\n");
        libcall(sysBase, _LVOCloseLibrary, 0, 0, 0, prm);
        return 5;
    }
    for (i = 0; atiList[i]; i++)
    {
        board = findBoard((APTR)prm, VENDOR_ATI, atiList[i]);
        if (board)
        {
            devId = atiList[i];
            break;
        }
    }
    if (!board)
    {
        printf("  no Radeon of the library's list (lib/libinit.c:202-212) is found\n\nINCONCLUSIVE\n");
        libcall(sysBase, _LVOCloseLibrary, 0, 0, 0, prm);
        return 5;
    }
    boardAttrs((APTR)prm, board);
    vram     = g_prm.vram;
    vramSize = g_prm.vramSize;
    regs     = g_prm.regs;
    regsSize = g_prm.regsSize;
    libcall(sysBase, _LVOCloseLibrary, 0, 0, 0, prm);

    window = (dev == DEVICE_MPC8314E) ? 0x10000000UL : 0x20000000UL;
    printf("  THE RADEON (prometheus.library, the library's list): device 0x%04lx; video memory (BAR0) at\n"
           "  0x%08lx, %lu MB; registers (BAR2) at 0x%08lx, %lu KB. The card's outbound window: %lu MB from\n"
           "  BAR0.\n", devId, vram, vramSize >> 20, regs, regsSize >> 10, window >> 20);
    if ((!vram) || (!regs) || (vramSize < 0x01000000UL) || (regs < vram) || ((regs - vram) > (window - 0x10000UL)))
    {
        printf("  the registers or the video memory lie outside what the library maps for the PPC\n\nINCONCLUSIVE\n");
        return 5;
    }
    printf("  as read now (lwz): CP_CSQ_CNTL 0x%08lx, RBBM_STATUS 0x%08lx\n",
           rd32(regs + REG_CP_CSQ_CNTL), rd32(regs + REG_RBBM_STATUS));
    fflush(stdout);

    /* 1. a register read */
    ppReadDep(regs + REG_CP_CSQ_STAT, 1);
    ppReadDep(regs + REG_RBBM_STATUS, 1);
    printf("\n  1. A REGISTER READ (lwz; %lu runs each, the minimum and the median):\n", REPS);
    for (i = 0; i < REPS; i++)
    {
        g_t[i] = ppReadDep(regs + REG_CP_CSQ_STAT, 16);
    }
    minMed(REPS, &mn, &md);
    rdLat = md;
    printf("    CP_CSQ_STAT, each read waiting for the one before   min %s, median %s ns a read\n",
           fx(nsOf(mn, 16)), fx(nsOf(md, 16)));
    for (i = 0; i < REPS; i++)
    {
        g_t[i] = ppReadPair(regs + REG_CP_CSQ_STAT, 8);
    }
    minMed(REPS, &mn, &md);
    rdPair = md;
    printf("    CP_CSQ_STAT twice, as the driver's poll             min %s, median %s ns a pair\n",
           fx(nsOf(mn, 8)), fx(nsOf(md, 8)));
    for (i = 0; i < REPS; i++)
    {
        g_t[i] = ppReadDep(regs + REG_RBBM_STATUS, 16);
    }
    minMed(REPS, &mn, &md);
    printf("    RBBM_STATUS, each read waiting for the one before   min %s, median %s ns a read\n",
           fx(nsOf(mn, 16)), fx(nsOf(md, 16)));

    /* 2. register stores */
    for (i = 0; i < 8; i++)
    {
        g_vals[i] = rd32(regs + REG_BIOS_SCRATCH + (i * 4));
    }
    printf("\n  2. REGISTER STORES (stw into the eight BIOS scratch registers +0x10 to +0x2C, each the value it\n"
           "     holds, then one load whose answer waits for them; %lu runs each, the median):\n", REPS);
    md0 = 0;
    for (k = 0; k < N_K; k++)
    {
        for (i = 0; i < REPS; i++)
        {
            g_t[i] = ppWriteRead(regs + REG_BIOS_SCRATCH, kList[k] / 8, g_vals);
        }
        minMed(REPS, &mn, &md);
        if (kList[k] == 0)
        {
            md0 = md;
            printf("    K =    0: the load alone                        %s ns\n", fx(nsOf(md, 1)));
        }
        else
        {
            printf("    K = %4lu: %s us in all, %s ns a store beyond the load alone\n", kList[k],
                   fx(nsOf(md, 1000)), fx(nsOf((md > md0) ? (md - md0) : 0, kList[k])));
            if (kList[k] == 1024)
            {
                stStream = (md > md0) ? (md - md0) : 0;
            }
        }
    }
    for (i = 0; i < REPS; i++)
    {
        g_t[i] = ppWriteSame(regs + REG_BIOS_SCRATCH, 128, g_vals[0]);
    }
    minMed(REPS, &mn, &md);
    printf("    1024 stores into one register, then the load:     %s ns a store beyond the load alone\n",
           fx(nsOf((md > md0) ? (md - md0) : 0, 1024)));
    bad = 0;
    for (i = 0; i < 8; i++)
    {
        if (rd32(regs + REG_BIOS_SCRATCH + (i * 4)) != g_vals[i])
        {
            bad++;
        }
    }
    printf("    the eight registers hold what they held: %s\n", bad ? "NO" : "yes");
    if (bad)
    {
        printf("\nFAIL (%lu scratch registers changed)\n", bad);
        return 20;
    }
    fflush(stdout);

    /* 3. video memory */
    region = ALIGN32(vram + (vramSize / 4));
    vbuf   = ALIGN32(g_vbufRaw);
    img    = ALIGN32(g_imgRaw);
    chk    = ALIGN32(g_chkRaw);
    printf("\n  3. VIDEO MEMORY (8 KB at 0x%08lx, a quarter into BAR0, through the write-through BAT; %lu runs\n"
           "     each, the median):\n", region, REPS_COPY);
    for (i = 0; i < REPS_COPY; i++)
    {
        flushRange(region, VRAM_BYTES);
        g_t[i] = ppCopy(vbuf, region, VRAM_LINES, 0);
    }
    minMed(REPS_COPY, &mn, &md);
    vmRead = md;
    printf("    read into PPC RAM (cache line fills)            %s MB/s, %s ns a 32-byte line\n",
           fx(mbsOf(md, VRAM_BYTES)), fx(nsOf(md, VRAM_LINES)));
    ppCopy(img, vbuf, VRAM_LINES, 0);
    for (i = 0; i < REPS_COPY; i++)
    {
        g_t[i] = ppCopy(region, img, VRAM_LINES, regs + REG_RBBM_STATUS);
    }
    minMed(REPS_COPY, &mn, &md);
    vmStw = md;
    printf("    written back with stw, then a register load     %s MB/s, %s ns a 4-byte store\n",
           fx(mbsOf(md, VRAM_BYTES)), fx(nsOf(md, VRAM_BYTES / 4)));
    for (i = 0; i < REPS_COPY; i++)
    {
        g_t[i] = ppCopyF(region, img, VRAM_LINES, regs + REG_RBBM_STATUS);
    }
    minMed(REPS_COPY, &mn, &md);
    vmStfd = md;
    printf("    written back with stfd, then a register load    %s MB/s, %s ns an 8-byte store\n",
           fx(mbsOf(md, VRAM_BYTES)), fx(nsOf(md, VRAM_BYTES / 8)));
    flushRange(region, VRAM_BYTES);
    ppCopy(chk, region, VRAM_LINES, 0);
    flushRange(region, VRAM_BYTES);
    bad = 0;
    firstBad = 0;
    for (i = 0; i < (VRAM_BYTES / 4); i++)
    {
        if (((ULONG*)chk)[i] != ((ULONG*)img)[i])
        {
            if (!bad)
            {
                firstBad = i * 4;
            }
            bad++;
        }
    }
    if (bad)
    {
        printf("    the 8 KB hold what they held: NO, %lu words differ, the first at +0x%lx\n\nFAIL\n", bad, firstBad);
        return 20;
    }
    printf("    the 8 KB hold what they held: yes\n");
    fflush(stdout);

    /* 4. PPC RAM */
    src = ALIGN32(g_ramRaw);
    dst = src + RAM_BYTES;
    ppFill(src, RAM_LINES, 0x5A5A5A5AUL);
    ppFill(dst, RAM_LINES, 0);
    printf("\n  4. PPC RAM (256 KB, larger than the data cache; %lu runs each, the median):\n", REPS_COPY);
    for (i = 0; i < REPS_COPY; i++)
    {
        g_t[i] = ppCopy(dst, src, RAM_LINES, 0);
    }
    minMed(REPS_COPY, &mn, &md);
    ramCp = md;
    printf("    copy with lwz/stw                               %s MB/s\n", fx(mbsOf(md, RAM_BYTES)));
    for (i = 0; i < REPS_COPY; i++)
    {
        g_t[i] = ppCopyF(dst, src, RAM_LINES, 0);
    }
    minMed(REPS_COPY, &mn, &md);
    ramCpF = md;
    printf("    copy with lfd/stfd                              %s MB/s\n", fx(mbsOf(md, RAM_BYTES)));
    for (i = 0; i < REPS_COPY; i++)
    {
        g_t[i] = ppSum(src, RAM_LINES);
    }
    minMed(REPS_COPY, &mn, &md);
    printf("    read (lwz)                                      %s MB/s\n", fx(mbsOf(md, RAM_BYTES)));
    for (i = 0; i < REPS_COPY; i++)
    {
        g_t[i] = ppFill(dst, RAM_LINES, 0);
    }
    minMed(REPS_COPY, &mn, &md);
    printf("    fill (stw)                                      %s MB/s\n", fx(mbsOf(md, RAM_BYTES)));
    fflush(stdout);

    /* 5. the control */
    printf("\n  5. THE CONTROL (the core alone; %lu runs each, the median; cycles at the CPU clock above):\n", REPS_COPY);
    for (i = 0; i < REPS_COPY; i++)
    {
        g_t[i] = ppIntChain(CHAIN_N);
    }
    minMed(REPS_COPY, &mn, &md);
    intStep = md;
    printf("    integer step (mullw, addi)                      %s ns, %s cycles\n",
           fx(nsOf(md, CHAIN_N * 4)), fx(nsOf(md, CHAIN_N * 4) * (double)cpuclock / 1000000000.0));
    for (i = 0; i < REPS_COPY; i++)
    {
        g_t[i] = ppFpChain(CHAIN_N, g_fk);
    }
    minMed(REPS_COPY, &mn, &md);
    fpStep = md;
    printf("    FPU step (fmadd)                                %s ns, %s cycles\n",
           fx(nsOf(md, CHAIN_N * 4)), fx(nsOf(md, CHAIN_N * 4) * (double)cpuclock / 1000000000.0));
    l1 = ALIGN32(g_l1Raw);
    ppSum(l1, L1_LINES);
    for (i = 0; i < REPS; i++)
    {
        g_t[i] = ppSum(l1, L1_LINES);
    }
    minMed(REPS, &mn, &md);
    printf("    4 KB read in the data cache                     %s ns a 32-byte line, %s cycles\n",
           fx(nsOf(md, L1_LINES)), fx(nsOf(md, L1_LINES) * (double)cpuclock / 1000000000.0));

    printf("\n  SUMMARY (medians; compare the two cards line by line):\n");
    printf("    register read                %s ns\n", fx(nsOf(rdLat, 16)));
    printf("    the driver's poll (2 reads)  %s ns\n", fx(nsOf(rdPair, 8)));
    printf("    register store, in a stream  %s ns\n", fx(nsOf(stStream, 1024)));
    printf("    video memory read            %s MB/s\n", fx(mbsOf(vmRead, VRAM_BYTES)));
    printf("    video memory write stw/stfd  %s / %s MB/s\n", fx(mbsOf(vmStw, VRAM_BYTES)), fx(mbsOf(vmStfd, VRAM_BYTES)));
    printf("    PPC RAM copy lwz/lfd         %s / %s MB/s\n", fx(mbsOf(ramCp, RAM_BYTES)), fx(mbsOf(ramCpF, RAM_BYTES)));
    printf("    integer / FPU step           %s / %s ns\n", fx(nsOf(intStep, CHAIN_N * 4)), fx(nsOf(fpStep, CHAIN_N * 4)));

    printf("\nDONE (a measurement: no pass or fail for the times)\n");
    return 0;
}
