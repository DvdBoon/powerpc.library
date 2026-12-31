// Copyright (c) 2019-2021, 2024 Dennis van der Boon
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

/********************************************************************************************
*
*	Standard dummy entry of a device/library. It stands before the includes: these hold functions
*	of their own, and main has to be the first code of hunk 0 (checkstart.sh).
*
*********************************************************************************************/

int main (void)
{
    return -1;
}

#include <stdarg.h>

#include <libraries/mediatorpci.h>

#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/dos.h>
#include <proto/utility.h>
#include <proto/mediatorpci.h>
#include <proto/expansion.h>
#include <proto/prometheus.h>
#include <proto/openpci.h>

#include <exec/resident.h>
#include <exec/libraries.h>
#include <exec/execbase.h>
#include <hardware/intbits.h>
#include <exec/interrupts.h>

#include <devices/timer.h>
#include <proto/timer.h>

#include <dos/var.h>
#include <dos/dosextens.h>

#include <utility/tagitem.h>
#include <dos/dostags.h>

#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <intuition/intuition.h>
#include "librev.h"
#include "constants.h"
#include "libstructs.h"
#include "Internalsppc.h"
#include "Internals68k.h"

APTR OldLoadSeg, OldNewLoadSeg, OldAllocMem, OldAddTask, OldRemTask;
APTR OldCreateProc, OldCreateNewProc, OldRunCommand, OldSystemTagList;     //patched on an A1200 TX only
ULONG a1200Mediator;       //1 on an A1200 with a Mediator TX (findOpenPci); zero at load (BSS)
struct PPCBase* myPPCBase;
struct ExecBase* mySysBase;

/*
 * L8: THE TWO INTERRUPT NODES ARE STATIC, as 17.13b's MyInterrupt and
 * ZenInterrupt (powerpc.s:4559, :4563): there is no allocation to fail at
 * start-up, where an unchecked AllocVec result was stored through. Zero at
 * load (BSS); LibInit fills them in.
 */
static struct Interrupt gortNode;
static struct Interrupt zenNode;

#ifdef DEBUG
/*
 * THE DEBUG BUILD (build.ps1 -DebugInit, 6 Nov 2026): the PCIe board's IMMR
 * and RAM windows as SetupPKiller found them. Kept on the 68k side, because
 * the copy in the board's InitData can be gone by the time-out.
 */
ULONG dbgPexConfig, dbgPexMem;

/*
 * DEBUG-INIT 2: a time stamp in 1/50 s since midnight, from DateStamp, while
 * dos.library is open (CleanUp closes it). The start-up runs as a process
 * (getENVs calls GetVar), so DateStamp and Delay are allowed here.
 */
ULONG dbgTicks(struct InternalConsts* myConsts)
{
    struct DosLibrary* DOSBase = myConsts->ic_DOSBase;
    struct DateStamp ds;

    if (!(DOSBase))
    {
        return 0;
    }

    DateStamp(&ds);

    return (((ULONG)ds.ds_Minute * 60 * TICKS_PER_SECOND) + (ULONG)ds.ds_Tick);
}

/*
 * DEBUG-INIT 2: the PCIe card's address windows. The local access windows
 * are big-endian system registers, printed as read; the PCIe controller's
 * registers are little-endian, so they are swapped for printing (MPC8315ERM
 * 14.4.1 and 14.5). PEX_BAR_SIZEL is the mask of the BAR that PEX_BAR_SEL
 * selects.
 */
void dbgPexWindows(ULONG configBase, STRPTR when)
{
    D(("%s: LBLAW0 %08lx %08lx LBLAW1 %08lx %08lx LBLAW2 %08lx %08lx LBLAW3 %08lx %08lx\n", when,
       readmemL(configBase, IMMR_LBLAWBAR0), readmemL(configBase, IMMR_LBLAWAR0),
       readmemL(configBase, IMMR_LBLAWBAR1), readmemL(configBase, IMMR_LBLAWAR1),
       readmemL(configBase, IMMR_LBLAWBAR2), readmemL(configBase, IMMR_LBLAWAR2),
       readmemL(configBase, IMMR_LBLAWBAR3), readmemL(configBase, IMMR_LBLAWAR3)));
    D(("%s: PCILAW0 %08lx %08lx PCILAW1 %08lx %08lx PEX1LAW %08lx %08lx PEX2LAW %08lx %08lx\n", when,
       readmemL(configBase, IMMR_PCILAWBAR0), readmemL(configBase, IMMR_PCILAWAR0),
       readmemL(configBase, IMMR_PCILAWBAR1), readmemL(configBase, IMMR_PCILAWAR1),
       readmemL(configBase, IMMR_PCIEXP1LAWBAR), readmemL(configBase, IMMR_PCIEXP1LAWAR),
       readmemL(configBase, IMMR_PCIEXP2LAWBAR), readmemL(configBase, IMMR_PCIEXP2LAWAR)));
    D(("%s: DDRLAW0 %08lx %08lx DDRLAW1 %08lx %08lx\n", when,
       readmemL(configBase, IMMR_DDRLAWBAR0), readmemL(configBase, IMMR_DDRLAWAR0),
       readmemL(configBase, IMMR_DDRLAWBAR1), readmemL(configBase, IMMR_DDRLAWAR1)));
    D(("%s: PEX cmd/status %08lx BAR0 %08lx BAR1 %08lx CFG_READY %08lx BAR_ENABLE %08lx CSB_CTRL %08lx\n", when,
       swap32(readmemL(configBase, IMMR_PEX_CFG_CMD)), swap32(readmemL(configBase, IMMR_PEX_CFG_BAR0)),
       swap32(readmemL(configBase, IMMR_PEX_CFG_BAR1)), swap32(readmemL(configBase, IMMR_PEX_CFG_READY)),
       swap32(readmemL(configBase, IMMR_PEX_BAR_ENABLE)), swap32(readmemL(configBase, IMMR_PEX_CSB_CTRL))));
    D(("%s: PEX BAR_SEL %08lx BAR_SIZEL %08lx EPIWTAR0-3 %08lx %08lx %08lx %08lx\n", when,
       swap32(readmemL(configBase, IMMR_PEX_BAR_SEL)), swap32(readmemL(configBase, IMMR_PEX_BAR_SIZEL)),
       swap32(readmemL(configBase, IMMR_PEX_EPIWTAR0)), swap32(readmemL(configBase, IMMR_PEX_EPIWTAR1)),
       swap32(readmemL(configBase, IMMR_PEX_EPIWTAR2)), swap32(readmemL(configBase, IMMR_PEX_EPIWTAR3))));
    return;
}

/*
 * DEBUG-INIT 2: after PrintCrtErr's CleanUp has closed prometheus.library
 * and dos.library, six more readings a second apart (dos.library opened
 * once more for Delay).
 */
void dbgAfterCleanUp(void)
{
    struct ExecBase* SysBase = mySysBase;
    struct DosLibrary* DOSBase;
    ULONG dbgStep;

    if (!(dbgPexConfig))
    {
        return;
    }

    if (!(DOSBase = (struct DosLibrary*)OpenLibrary("dos.library", 37L)))
    {
        return;
    }

    for (dbgStep = 0; dbgStep < 6; dbgStep++)
    {
        D(("After CleanUp %ld: [%08lx] IMMRBAR %08lx [%08lx] RSR %08lx; 0xf0 %08lx 0x900 %08lx 0x100000 %08lx 0x100004 %08lx\n",
           dbgStep, dbgPexConfig + IMMR_IMMRBAR, readmemL(dbgPexConfig, IMMR_IMMRBAR),
           dbgPexConfig + IMMR_RSR, readmemL(dbgPexConfig, IMMR_RSR),
           readmemL(dbgPexMem, 0xf0), readmemL(dbgPexMem, VEC_DECREMENTER),
           readmemL(dbgPexMem, 0x100000), readmemL(dbgPexMem, 0x100004)));

        Delay(TICKS_PER_SECOND);
    }

    CloseLibrary((struct Library*)DOSBase);
    return;
}
#endif

/********************************************************************************************
*
*	Our Resident struct.
*
*********************************************************************************************/

/*
 * ONE VERSION STRING (17.17, 18 Nov 2026, the user: "fix the double version string in the
 * library too. go"). VSTRING was written out here and again for lib_IdString in LibInit, so the
 * binary held "$VER: powerpc.library ..." twice (17.16 f6dbff87 too). Both now point at this one
 * copy, as 17.13b's ROM tag (powerpc.s:96) and its init table (powerpc.s:4582) both point at
 * PowerIDString (powerpc.s:4819): MATCHES 17.13b.
 */
static const char vString[] = VSTRING;

static const struct Resident RomTag =
{
    RTC_MATCHWORD,
    (struct Resident *) &RomTag,
    (struct Resident *) &RomTag+1,
    RTW_NEVER,
    VERSION,
    NT_LIBRARY,
    LIB_PRIORITY,
    LIBNAME,
    (char *)vString,
    (APTR)&LibInit
};

/********************************************************************************************
*
*	Supported ATI cards and PPC chipsets
*
*********************************************************************************************/

static const ULONG cardList[] =
{
    DEVICE_MPC107<<16|VENDOR_MOTOROLA,
    DEVICE_HARRIER<<16|VENDOR_MOTOROLA,
    DEVICE_MPC8343E<<16|VENDOR_FREESCALE,
    DEVICE_MPC8314E<<16|VENDOR_FREESCALE,
    0
};

/* ENV:sonnet/AddRadeonMem (findRadeonMem, below getENVs) */
#define RADEON_MINBAT   0x4000000       /* BAT3's sizes: 64, 128 and 256 MB (setupppc.c) */
#define RADEON_MAXBAT   0x10000000
#define RADEON_WIN0     0x20000000      /* the FireStorm's window 0 spans PCI 0 to 512 MB (SetupKiller) */
#define RADEON_MINLEN   0x100000        /* less tested good than 1 MB is not added */
#define RADEON_MARK     0x5241444DUL    /* "RADM", the marker of the size test */
#define RADEON_HDR      64              /* the MemHeader and its name, before the free chunk */
#define RADEON_PRI      -15             /* 17.13b's priority for "pcidma memory" (powerpc.s:416) */
#define RADEON_NAME     "radeon memory"

/* an A1200 TX through openpci.library (findOpenPci) */
#define A1200_PCILOW    0x20000000      /* openpci.library puts the PCI memory at 512 MB or higher (0xfbc) */
#define A1200_PRI       -5              /* the PPC memory's priority there: after the Amiga's fast memory, before chip memory (-10) */

static const ULONG atiList[] =
{
    DEVICE_RV280PRO,
    DEVICE_RV280,
    DEVICE_RV280_2,
    DEVICE_RV280MOB,
    DEVICE_RV280SE,
    DEVICE_8500,                //No Warp3D
    DEVICE_7000,                //No Warp3D
    0
};

/********************************************************************************************
*
*	Debug routines. Use as D(("format",value1, ...));
*
*********************************************************************************************/

#ifdef DEBUG

#define DRawPutChar(MyChar) RawPutCharExec(SysBase, (MyChar))

void DPutChProc(UBYTE mychar __asm("d0"), APTR PutChData __asm("a3"))
{
    struct ExecBase* SysBase = (struct ExecBase*)PutChData;
    DRawPutChar(mychar);
    return;
}

void kprintf(STRPTR format, ...)
{
    if (format)
    {
        struct ExecBase* SysBase = mySysBase;
        va_list args;
        va_start(args, format);
        RawDoFmt(format, (APTR)args, &DPutChProc, (APTR)SysBase);
        va_end(args);
    }
    return;
}

#endif


/********************************************************************************************
*
*	Exiting and clean-up
*
*********************************************************************************************/

static void CleanUp(struct InternalConsts *myConsts)
{
    struct PciBase *MediatorPCIBase;
    struct DosLibrary *DOSBase;
    struct ExpansionBase *ExpansionBase;
    struct ExecBase *SysBase = myConsts->ic_SysBase;

#if 0
    if (nameSpace)
    {
        FreeVec(nameSpace);
    }
#endif
    /*
     * L2: EACH SLOT IS CLEARED AS IT IS CLOSED, so a second CleanUp closes
     * nothing. A Setup* function's PrintCrtErr ran it, and LibInit's own
     * PrintCrtErr ran it again: each library's open count dropped twice.
     */
    if (MediatorPCIBase = myConsts->ic_PciBase)
    {
        CloseLibrary((struct Library*)MediatorPCIBase);
        myConsts->ic_PciBase = NULL;
    }

    if (DOSBase = myConsts->ic_DOSBase)
    {
        CloseLibrary((struct Library*)DOSBase);
        myConsts->ic_DOSBase = NULL;
    }

    if (ExpansionBase = myConsts->ic_ExpansionBase)
    {
        CloseLibrary((struct Library*)ExpansionBase);
        myConsts->ic_ExpansionBase = NULL;
    }

    return;
}

/********************************************************************************************
*
*	Setting up our library
*
*********************************************************************************************/

struct PPCBase *mymakeLibrary(struct InternalConsts *myConsts, ULONG funPointer)
{
    ULONG funSize, funOffset;
    UBYTE *baseMem;
    APTR funMem, funAddr;

    struct PPCBase *PowerPCBase = NULL;
    struct ExecBase *SysBase = myConsts->ic_SysBase;

    funSize = *((ULONG*)(funPointer - 4));

    if (!(funMem = myAllocVec32(NULL, funSize, MEMF_PUBLIC|MEMF_PPC|MEMF_REVERSE|MEMF_CLEAR)))
    {
        return NULL;
    }

    funOffset = (ULONG)funMem - (funPointer + 4);

    CopyMem((APTR)(funPointer+4), funMem, funSize);

    if (!(baseMem = (char *)AllocVec((sizeof(struct PrivatePPCBase)) + (NEGSIZEALIGN), MEMF_PUBLIC|MEMF_PPC|MEMF_REVERSE|MEMF_CLEAR)))
    {
        return NULL;
    }

    PowerPCBase = (struct PPCBase*)(baseMem + (NEGSIZEALIGN));

    PowerPCBase->PPC_LibNode.lib_PosSize = sizeof(struct PrivatePPCBase);
    PowerPCBase->PPC_LibNode.lib_NegSize = NEGSIZEALIGN;

    baseMem = (UBYTE*)PowerPCBase;

    for (int n=0; n<(TOTAL_FUNCS); n++)
    {
        funAddr = LibVectors[n];
        if (n > (NUM_OF_68K_FUNCS-1))
        {
            funAddr = (UBYTE*)funAddr + funOffset;
        }
        *((ULONG*)(baseMem - 4)) = (ULONG)funAddr;
        *((UWORD*)(baseMem - 6)) = 0x4ef9;

        baseMem -= 6;
    }

    /*
     * WHERE Super() TRAPS, IN THE COPY THE PPC RUNS. The functions hunk was
     * copied to funMem above, so SuperLocation moves by funOffset exactly as
     * every PPC vector in the loop does. kernel.c's VEC_PROGRAM arm knows
     * Super() by this address alone, as WarpOS knows SuperLocation
     * (warp.p:4588-4602, patched into its stub at install, :5389) and 17.13b
     * ViolationAddress (setupppc.p:6302-6317). The first build stored the
     * unmoved address, and opening the library ended in a program exception
     * at the copy's mfpvr. FIXES.md "ITEM 3, Super()", 31 Oct 2026.
     */
    ((struct PrivatePPCBase*)PowerPCBase)->pp_SuperLocation = (ULONG)SuperLocation + funOffset;

    /*
     * THE NICE TABLE, IN THE COPY THE PPC READS (S3). It is a table of 41
     * longwords in supportppc.s's functions section, so it moved by funOffset
     * with the code, exactly as SuperLocation. setupppc.c used to store the
     * address of its own copy in the SETUP hunk: the address that hunk runs at,
     * which on a Harrier is the high alias (MSR[IP] is set at reset, ENRV maps
     * RAM at 0xFFF00000 and the reset branch is relative), 0xFFF13404, and it
     * stayed that after IP was cleared. User code reads the alias only through
     * the vector window's PTE (setupppc.c:238). 17.13b keeps the table in its
     * functions section and stores the pointer at set-up (ppcfunctions.p:472-483,
     * setupppc.p:580-581); WarpOS stores PPC_NICETAB at init (powerpc.p:911-912).
     */
    ((struct PrivatePPCBase*)PowerPCBase)->pp_NICETable = (ULONG)NiceTable + funOffset;

    CacheClearU();

    InitStruct(&LibInitData[0], PowerPCBase, 0);

    PowerPCBase->PPC_LibNode.lib_Node.ln_Name = LIBNAME;        //Initializer of ln_Name does not seem to work with vbcc
    PowerPCBase->PPC_LibNode.lib_IdString = (APTR)vString;

    AddLibrary((struct Library*)PowerPCBase);

    PowerPCBase->PPC_SysLib = SysBase;

    return PowerPCBase;
}

/********************************************************************************************
*
*	Measuring the bus clock of the PPC card
*
*********************************************************************************************/

/*
 * value * factor / divider with a 64 bit product, by shifting: a 68060 has no
 * 64 bit multiply and divide, and there is no C library here. 0 when the
 * result does not fit in 32 bits.
 */
static ULONG mulDiv(ULONG value, ULONG factor, ULONG divider)
{
    ULONG high = 0, low = 0, result = 0, carry;
    int i;

    for (i = 0; i < 32; i++)
    {
        high = (high << 1) | (low >> 31);
        low <<= 1;
        if (value & 0x80000000)
        {
            low += factor;
            if (low < factor)
            {
                high++;
            }
        }
        value <<= 1;
    }

    if (high >= divider)
    {
        return 0;
    }

    for (i = 0; i < 32; i++)
    {
        carry = high >> 31;
        high = (high << 1) | (low >> 31);
        low <<= 1;
        result <<= 1;
        if ((carry) || (high >= divider))
        {
            high -= divider;
            result |= 1;
        }
    }

    return result;
}

/* the bus clock from two readings of both clocks: the time base runs at a quarter of it */
static ULONG clockBetween(ULONG* eclock, ULONG* timebase, int first, int last, ULONG frequency)
{
    ULONG ticks = timebase[last] - timebase[first];

    if (ticks >= 0x40000000)
    {
        return 0;
    }

    return mulDiv(ticks << 2, frequency, eclock[last] - eclock[first]);
}

/*
 * THE BUS CLOCK, MEASURED. GetSysTimePPC, WaitTime and the time slice follow
 * pp_BusClock, which was a constant for each card: 1 % too high on a Harrier
 * whose bus runs at 98.99 MHz (31 Dec 2026). The PPC waits for STATUS_INIT and
 * writes its time base to page zero all the time (setupPPC); this reads that
 * word together with the E-clock, three times, about 50 ms apart. Returns 0,
 * and setupPPC then keeps its constant, when timer.device does not open, when
 * the two halves do not agree, or when the result is no possible bus clock.
 */
static ULONG measureBusClock(struct InternalConsts* myConsts, struct PPCZeroPage* zeroPage)
{
    static struct timerequest request;         /* zero at load (BSS) */
    struct ExecBase* SysBase = myConsts->ic_SysBase;
    struct DosLibrary* DOSBase = myConsts->ic_DOSBase;
    struct Device* TimerBase;
    struct EClockVal now;
    ULONG eclock[3], timebase[3];
    ULONG frequency = 0, half1, half2, clock, difference;
    int i;

    request.tr_node.io_Message.mn_Length = sizeof(struct timerequest);

    if (OpenDevice(TIMERNAME, UNIT_MICROHZ, (struct IORequest*)&request, 0))
    {
        D(("Bus clock not measured, no timer.device\n"));
        return 0;
    }

    TimerBase = request.tr_node.io_Device;

    for (i = 0; i < 3; i++)
    {
        if (i)
        {
            Delay(BUSCLOCK_TICKS);
        }

        Disable();
        frequency   = ReadEClock(&now);
        timebase[i] = zeroPage->zp_TimeBase;
        Enable();

        eclock[i] = now.ev_lo;
    }

    CloseDevice((struct IORequest*)&request);

    half1 = clockBetween(eclock, timebase, 0, 1, frequency);
    half2 = clockBetween(eclock, timebase, 1, 2, frequency);
    clock = clockBetween(eclock, timebase, 0, 2, frequency);
    difference = (half1 > half2) ? (half1 - half2) : (half2 - half1);

    D(("Bus clock measured: %ld, halves %ld and %ld\n", clock, half1, half2));

    if ((clock < BUSCLOCK_MIN) || (clock > BUSCLOCK_MAX) || (difference > (clock / BUSCLOCK_TOLERANCE)))
    {
        D(("Bus clock not usable, the fixed value stays\n"));
        return 0;
    }

    return clock;
}

/********************************************************************************************
*
*	openpci.library: the board, the PPC card and the graphics card through it.
*
*********************************************************************************************/

/*
 * OPENPCI FIRST (23 Dec 2026, the user: "first do openlibrary openpci.library.
 * if that fails, fall back to the findconfigdev", and "the openpci.library is a
 * third path which is put before the prometheus.library and pci.library
 * paths"). Those two paths are untouched: this one is a block of its own in
 * front of them, at every place where they part.
 *
 * NO FindConfigDev HERE, and nothing falls back once openpci.library is open.
 * It takes the ConfigDevs of the Mediator and the FireStorm off the system's
 * list (40.16, its code at 0xce8) and puts its own there (openpci.doc, PCI TO
 * EXPANSION MAPPING), so the other two paths no longer find a board. The one
 * look for a ConfigDev in this path is for openpci.library's own, on an A1200.
 *
 * It cannot set PCI memory aside for a card. The init tool PPCInit (ppcinit/,
 * the last line of ENVARC:PCI-Configuration) gives it the size of the card's
 * memory window, and this library takes the address and the size it then holds
 * (AllocPCIMem). The MPC107 cards (Rapture, Sonnet), the K1, the M1s and the
 * Harrier go this way. A Harrier's memory has to be measured before its size can
 * be given: PPCInit does that too (ppcinit/harrier.c).
 *
 * ic_pciType stays the BOARD (VENDOR_E3B or VENDOR_ELBOX), so what depends on
 * the board holds here too; ic_openPci says which library ic_PciBase is.
 * NO COUNTERPART in 17.13b, which opens only pci.library (powerpc.s:150-226).
 */
static ULONG openPciAttr(struct InternalConsts* myConsts, struct pci_dev* card, ULONG tag)
{
    struct Library* OpenPciBase = (struct Library*)myConsts->ic_PciBase;
    ULONG value = 0;
    struct TagItem attrTags[2];

    attrTags[0].ti_Tag  = tag;
    attrTags[0].ti_Data = (ULONG)&value;
    attrTags[1].ti_Tag  = TAG_DONE;
    attrTags[1].ti_Data = 0;

    GetBoardAttrsA(card, attrTags);

    return value;
}

/*
 * With openpci.library open: sets the board (ic_pciType), the PPC card's kind
 * (ic_deviceID) and where PCI address 0 is for the 68k (ic_bridgeBase), and
 * returns the PPC card, the first of cardList that is there. NULL after a message.
 *
 * AN A1200, ONLY WITH A MEDIATOR TX AND ONLY HERE (24 Dec 2026, the user: "The
 * a1200 support should only be there when running on openpci.library. As that
 * ties in directly with the mmu.library which is needed to move the windows").
 * openpci.library puts all PCI memory at 512 MB or higher and shows it to the 68k
 * through two windows of 4 MB, which mmu.library moves when an access misses
 * (40.16, its code at 0xf14, 0x26ba and 0x1482). The PPC sees its own memory and
 * the PCI bus without a window. The other A1200 Mediators have one window.
 *
 *  - The TX: openpci.library's own ConfigDev for the board carries the real
 *    manufacturer and product in er_SerialNumber (0xc62). pci_bus() only tells
 *    that it is some A1200 board. 17.13b: MATCHES, of the A1200 boards it takes
 *    the TX alone (powerpc.s:187-192).
 *  - Older than 40.10 "did not work reliably on 68040 based 1200 mediator boards"
 *    (openpci68k.readme, release 40.10).
 *  - Without mmu.library, or with VirtualMapping off, PCI memory is the board's
 *    own 8 MB at PCI address 0, too small for any PPC card.
 */
static struct pci_dev* findOpenPci(struct InternalConsts* myConsts)
{
    struct Library* OpenPciBase = (struct Library*)myConsts->ic_PciBase;
    struct ExpansionBase* ExpansionBase = myConsts->ic_ExpansionBase;
    struct ConfigDev* board;
    struct pci_dev* card;
    ULONG busses = pci_bus();
    ULONG n;

    if (busses & PrometheusBus)
    {
        myConsts->ic_pciType = VENDOR_E3B;
    }
    else if (busses & MediatorZ4Bus)
    {
        myConsts->ic_pciType = VENDOR_ELBOX;
    }
    else if (busses & MediatorA1200Bus)
    {
        if ((OpenPciBase->lib_Version == VERPCIO) && (OpenPciBase->lib_Revision < REVPCIO))
        {
            PrintCrtErr(myConsts, "An A1200 needs openpci.library V40.10+");
            return NULL;
        }

        board = FindConfigDev(NULL, OPENPCI_A1200, 0);

        if ((!(board)) || (board->cd_Rom.er_SerialNumber != (((ULONG)VENDOR_ELBOX << 16) | MEDIATOR_1200TX)))
        {
            PrintCrtErr(myConsts, "Of the A1200 Mediators only the TX is supported");
            return NULL;
        }

        myConsts->ic_pciType = VENDOR_ELBOX;
        a1200Mediator = 1;
    }
    else
    {
        PrintCrtErr(myConsts, "Could not find a supported PCI bridge");
        return NULL;
    }

    for (n = 0; cardList[n]; n++)
    {
        if (card = pci_find_device(cardList[n] & 0xffff, cardList[n] >> 16, NULL))
        {
            myConsts->ic_deviceID   = cardList[n] >> 16;
            myConsts->ic_bridgeBase = openPciAttr(myConsts, card, PRM_PCIToHostOffset);

            D(("openpci.library: busses %08lx, PPC card %08lx at %08lx, PCI address 0 at %08lx\n", busses, cardList[n], card, myConsts->ic_bridgeBase));

            if ((a1200Mediator) && (openPciAttr(myConsts, card, PRM_PCIMemWindowHigh) <= A1200_PCILOW))
            {
                PrintCrtErr(myConsts, "No PCI memory windows: mmu.library V46+ needed");
                return NULL;
            }

            return card;
        }
    }

    PrintCrtErr(myConsts, "No supported PPC PCI bridge detected");
    return NULL;
}

/*
 * The graphics card, in the order and with the BARs of LibInit's two branches:
 * a Voodoo (memory BAR1, registers BAR0) with the registers of a Radeon next to
 * it, else a Radeon (memory BAR0, registers BAR2), else a Permedia2.
 */
static BOOL findOpenPciGfx(struct InternalConsts* myConsts)
{
    struct Library* OpenPciBase = (struct Library*)myConsts->ic_PciBase;
    struct pci_dev* gfx;
    struct pci_dev* radeon = NULL;
    ULONG n;

    for (n = 0; atiList[n]; n++)
    {
        if (radeon = pci_find_device(VENDOR_ATI, atiList[n], NULL))
        {
            break;
        }
    }

    myConsts->ic_gfxSubType = DEVICE_VOODOO45;

    if (!(gfx = pci_find_device(VENDOR_3DFX, DEVICE_VOODOO45, NULL)))
    {
        myConsts->ic_gfxSubType = DEVICE_VOODOO3;

        if (!(gfx = pci_find_device(VENDOR_3DFX, DEVICE_VOODOO3, NULL)))
        {
            gfx = pci_find_device(VENDOR_3DFX, DEVICE_VBANSHEE, NULL);
        }
    }

    if (gfx)
    {
        myConsts->ic_gfxType   = VENDOR_3DFX;
        myConsts->ic_gfxMem    = openPciAttr(myConsts, gfx, PRM_MemoryAddr1);
        myConsts->ic_gfxSize   = openPciAttr(myConsts, gfx, PRM_MemorySize1);
        myConsts->ic_gfxConfig = openPciAttr(myConsts, gfx, PRM_MemoryAddr0);

        if (radeon)
        {
            myConsts->ic_gfx2Config = openPciAttr(myConsts, radeon, PRM_MemoryAddr2);
        }
    }
    else if (gfx = radeon)
    {
        myConsts->ic_gfxType    = VENDOR_ATI;
        myConsts->ic_gfxSubType = 0;
        myConsts->ic_gfxMem     = openPciAttr(myConsts, gfx, PRM_MemoryAddr0);
        myConsts->ic_gfxSize    = openPciAttr(myConsts, gfx, PRM_MemorySize0);
        myConsts->ic_gfxConfig  = openPciAttr(myConsts, gfx, PRM_MemoryAddr2);
    }
    else if (gfx = pci_find_device(VENDOR_TI, DEVICE_PERMEDIA2, NULL))
    {
        myConsts->ic_gfxType    = VENDOR_TI;
        myConsts->ic_gfxSubType = 0;
        myConsts->ic_gfxMem     = openPciAttr(myConsts, gfx, PRM_MemoryAddr1);
        myConsts->ic_gfxSize    = openPciAttr(myConsts, gfx, PRM_MemorySize1);
        myConsts->ic_gfxConfig  = openPciAttr(myConsts, gfx, PRM_MemoryAddr0);
    }

    D(("openpci.library: graphics card type %04lx, memory %08lx size %08lx, registers %08lx, second card's registers %08lx\n",
       (ULONG)myConsts->ic_gfxType, myConsts->ic_gfxMem, myConsts->ic_gfxSize, myConsts->ic_gfxConfig, myConsts->ic_gfx2Config));

    return (BOOL)((myConsts->ic_gfxMem) ? TRUE : FALSE);
}

/********************************************************************************************
*
*	the libinit routine. Called when the library is opened.
*
*********************************************************************************************/

LIBFUNC68K struct PPCBase *LibInit(struct PPCBase *ppcbase __asm("d0"),
              BPTR seglist __asm("a0"), struct ExecBase* __sys __asm("a6"))
{
    struct ExecBase *SysBase;
    struct DosLibrary *DOSBase;
    struct UtilityBase *UtilityBase;
    struct PciBase *MediatorPCIBase;
    struct Library *PrometheusBase;
    struct ExpansionBase *ExpansionBase;
    struct PPCBase *PowerPCBase;
    struct Process *myProc;
    ULONG deviceID = 0;
    struct ConfigDev *cd = NULL;
    struct PciDevice *ppcdevice = NULL;
    struct PciDevice *gfxdevice = NULL;
    struct PCIBoard *pppcdevice = NULL;
    struct PCIBoard *pgfxdevice = NULL;
    struct pci_dev *openPciCard = NULL;
    struct MemHeader *pcimemDMAnode;
    ULONG cardNumber = 0;
    BYTE memPrio;
    ULONG card, devfuncnum, res, i, n, testLen, offset;
    ULONG testSize, bytesFree, initPointer, kernelPointer, funPointer;
    volatile ULONG status;
    struct PPCZeroPage *myZeroPage;
    struct MemHeader *myPPCMemHeader;
    ULONG radeonBase = 0, radeonLen = 0;     /* ENV:sonnet/AddRadeonMem: findRadeonMem */
    struct InitData *cardData;
    APTR nameSpace = NULL;

    /*
     * ZEROED, so that an early exit's CleanUp closes only the bases already
     * opened. Only ic_SysBase and ic_SegList are set before the first exit,
     * and PrintCrtErr's CleanUp closes every base slot that is not 0: it
     * called CloseLibrary on stack garbage after the requester, a guru on any
     * refused start (REVIEW-LIB.md L1). 17.13b's slots are zeroed storage,
     * closed only when set (powerpc.s:4513-4520, :268-283): THIS MATCHES.
     */
    struct InternalConsts consts = { 0 };
    struct InternalConsts *myConsts = &consts;

    SysBase = __sys;
    mySysBase = __sys;

    myConsts->ic_SysBase = __sys;
    myConsts->ic_SegList = seglist;

    D(("Started Library Init routine\n"));
    D(("Version: %s\n", vString));

    if (!(SysBase->AttnFlags & (AFF_68040|AFF_68060)))
    {
        PrintCrtErr(myConsts, "This library requires a 68LC040 or better");
        return NULL;
    }

#if 1
    if ((FindName(&SysBase->MemList,"ppc memory")) || (FindName(&SysBase->LibList,LIBNAME)))
    {
        PrintCrtErr(myConsts, "Other PPC library already active (WarpOS/Sonnet");
        return NULL;
    }
#endif

    if (!(DOSBase = (struct DosLibrary*)OpenLibrary("dos.library",37L)))
    {
        PrintCrtErr(myConsts, "Could not open dos.library V37+");
        return NULL;
    }

    myConsts->ic_DOSBase = DOSBase;

    UtilityBase = (struct UtilityBase*)OpenLibrary("utility.library",0L);


    if (!(ExpansionBase = (struct ExpansionBase*)OpenLibrary("expansion.library",37L)))
    {
        PrintCrtErr(myConsts, "Could not open expansion.library V37+");;
        return NULL;
    }

    myConsts->ic_ExpansionBase = ExpansionBase;

    /* OPENPCI FIRST (above LibInit): the third path. The other two start at the else. */
    if (myConsts->ic_PciBase = (struct PciBase*)OpenLibrary("openpci.library",VERPCIO))
    {
        myConsts->ic_openPci = 1;

        if (!(openPciCard = findOpenPci(myConsts)))
        {
            return NULL;                            //it has shown why
        }
    }
    else

    /*
     * PROMETHEUS FIRST. The user, 3 Nov 2026: "prometheus.library is tested
     * first for existence before pci.library". If prometheus.library opens
     * and a Firestorm/Firebird board is there, that bridge is used. If it
     * opens without such a board, it is closed again and the Mediator is
     * looked for, as before; a Firestorm whose library will not open is
     * still refused with that library's name, below. 17.15 looked for a
     * Mediator first. NO COUNTERPART: WarpOS has no PCI bridge, and 17.13b
     * knows only the Mediator (powerpc.s:150-226).
     */
    if (PrometheusBase = OpenLibrary("prometheus.library",VERPCIP))
    {
        myConsts->ic_PciBase = (struct PciBase*)PrometheusBase;    //at once, so every exit closes it (L1)

        if (!(cd = FindConfigDev(NULL, VENDOR_E3B, PROMETHEUS_FIRESTORM)))
        {
            CloseLibrary(PrometheusBase);                           //no board: on to the Mediator
            PrometheusBase       = NULL;
            myConsts->ic_PciBase = NULL;
        }
    }

    if (openPciCard)
    {
        offset = myConsts->ic_bridgeBase;
    }

    else
    if (cd)
    {
        myConsts->ic_pciType = VENDOR_E3B;

        D(("Detected Firestorm/Firebird PCI bridge\n"));

        if (PrometheusBase->lib_Revision < REVPCIP)
        {
            PrintCrtErr(myConsts, "Could not open prometheus.library V4.5+");
            return NULL;
        }

        offset = (ULONG)cd->cd_BoardAddr;

        /*
         * THE BOARD'S BASE, KEPT FOR THE CARD SET-UPS (19 Nov 2026, the user: "go, bridgebase").
         * prometheus.library gives every card the Amiga address cd_BoardAddr + PCI address
         * (PromLib driver_2.c:1035), and it hands PCI addresses out from 0 upward with the
         * graphics card it finds first at the bottom (driver_2.c:680-683, 1176). The set-ups of the
         * K1/M1, the PCIe M1, the Harrier and the MPC107 took the graphics card's Amiga address as
         * that base, so with a Radeon at PCI 0 and the Voodoo at 0x0A000000 every PCI address they
         * wrote came out 0x0A000000 too low (the K1/M1's RAM window inside the Radeon's memory,
         * the Amiga frozen at the first write to the card's RAM). With the graphics card at 0 both
         * are the same value. NO COUNTERPART in 17.13b, which knows only the Mediator
         * (powerpc.s:150-226).
         */
        myConsts->ic_bridgeBase = offset;
    }

    else if ((FindConfigDev(NULL, VENDOR_ELBOX, MEDIATOR_MKII)) || (FindConfigDev(NULL, VENDOR_ELBOX, MEDIATOR_MKIII)))
    {
        if (!(cd = FindConfigDev(NULL, VENDOR_ELBOX, MEDIATOR_LOGIC)))
        {
            if (!(cd = FindConfigDev(NULL, VENDOR_ELBOX, MEDIATOR_LOGICIII)))
            {
                PrintCrtErr(myConsts, "Could not find a supported Mediator board");
                return NULL;
            }
        }

        D(("Detected supported Elbox Mediator PCI bridge\n"));

        myConsts->ic_pciType = VENDOR_ELBOX;

        if (!(MediatorPCIBase = (struct PciBase*)OpenLibrary("pci.library",VERPCI)))
        {
            PrintCrtErr(myConsts, "Could not open pci.library V13.8+");
            return NULL;
        }

        myConsts->ic_PciBase = MediatorPCIBase;
        offset = 0;

#if 1
        if ((MediatorPCIBase->pb_LibNode.lib_Version == VERPCI) && (MediatorPCIBase->pb_LibNode.lib_Revision < REVPCI))
        {
            PrintCrtErr(myConsts, "Could not open pci.library V13.8+");
            return NULL;
        }
#endif
        if (cd)
        {
            if (!(cd->cd_BoardSize == 0x20000000))
            {
                PrintCrtErr(myConsts, "Mediator WindowSize jumper incorrectly configured");
                return NULL;
            }
        }
    }

    else if (FindConfigDev(NULL, VENDOR_E3B, PROMETHEUS_FIRESTORM))
    {
        PrintCrtErr(myConsts, "Could not open prometheus.library V4+");    //a Firestorm without its library
        return NULL;
    }

    else
    {
        PrintCrtErr(myConsts, "Could not find a supported PCI bridge");
        return NULL;
    }

    D(("Opening of support libraries completed\n"));

    myConsts->ic_startBAT = 0;
    myConsts->ic_sizeBAT = 0;
    myConsts->ic_gfx2Config = 0;     /* radeonbar2: set on a FireStorm with a Voodoo and a Radeon */

    if (openPciCard)
    {
        deviceID = myConsts->ic_deviceID;           //findOpenPci has set it

        if (!(findOpenPciGfx(myConsts)))
        {
            PrintCrtErr(myConsts, "No supported VGA card detected");
            return NULL;
        }

        devfuncnum    = (ULONG)openPciCard;         //the card, whichever of the three a set-up reads
        ppcdevice     = (struct PciDevice*)openPciCard;
        pppcdevice    = (struct PCIBoard*)openPciCard;
        pcimemDMAnode = 0;
    }
    else
    if (myConsts->ic_pciType == VENDOR_ELBOX)
    {
        for (i=0; i<MAX_PCI_SLOTS; i++)
        {
            devfuncnum = i << DEVICENUMBER_SHIFT;
            res = ReadConfigurationLong((UWORD)devfuncnum, PCI_OFFSET_ID);

            while (card = cardList[cardNumber])
            {
                if (card == res)
                {
                    break;
                }
                cardNumber += 1;
            }
            if (card == res)
            {
                break;
            }
            cardNumber = 0;
        }

        if (!(card))
        {
            PrintCrtErr(myConsts, "No supported PPC PCI bridge detected");
            return NULL;
        }

        ppcdevice  = FindPciDevFunc(devfuncnum);
        deviceID   = ppcdevice->pd_DeviceID;
        myConsts->ic_deviceID = deviceID;
        cardNumber = 0;

        myConsts->ic_gfxSubType = DEVICE_VOODOO45;

        if (!(gfxdevice = FindPciDevice(VENDOR_3DFX, DEVICE_VOODOO45, 0)))
        {
            myConsts->ic_gfxSubType = DEVICE_VOODOO3;

            if (!(gfxdevice = FindPciDevice(VENDOR_3DFX, DEVICE_VOODOO3, 0)))
            {
                gfxdevice = FindPciDevice(VENDOR_3DFX, DEVICE_VBANSHEE, 0);
            }
        }
        if (gfxdevice)
        {
            myConsts->ic_gfxMem = gfxdevice->pd_ABaseAddress1;
            myConsts->ic_gfxSize = -((gfxdevice->pd_Size1)&-16L);
            myConsts->ic_gfxConfig = gfxdevice->pd_ABaseAddress0;
            myConsts->ic_gfxType = VENDOR_3DFX;

            D(("3DFX card detected, Gfx address at %08lx, config address at %08lx\n", myConsts->ic_gfxMem, myConsts->ic_gfxConfig));

            /*
             * THE SECOND GRAPHICS CARD'S REGISTERS BEHIND A MEDIATOR (23 Dec 2026,
             * "go, mediator windows"): as the Prometheus branch below (radeonbar2,
             * 19 Nov 2026), the first Radeon of atiList next to the Voodoo keeps its
             * BAR2, its 64 KB register window, in ic_gfx2Config, and mmuSetup maps it
             * (setupppc.c). Without it that Radeon's registers had no PPC mapping
             * here, the case that ended in a data exception on a FireStorm (DAR =
             * BAR2 + 0x9000). The K1/PCI M1's window 0 covers the whole
             * Mediator window (SetupKiller), as the Harrier's outbound window does
             * (SetupHarrier). NO COUNTERPART in 17.13b (powerpc.s:357-359: an ATI's
             * window only for an ATI main card).
             */
            {
                ULONG radeonNo;
                struct PciDevice* radeon;

                for (radeonNo = 0; atiList[radeonNo]; radeonNo++)
                {
                    if (radeon = FindPciDevice(VENDOR_ATI, atiList[radeonNo], 0))
                    {
                        myConsts->ic_gfx2Config = radeon->pd_ABaseAddress2;
                        D(("Second card, a Radeon: registers at %08lx\n", myConsts->ic_gfx2Config));
                        break;
                    }
                }
            }
        }
        else
        {
            while (atiList[cardNumber])
            {
                if (gfxdevice = FindPciDevice(VENDOR_ATI, atiList[cardNumber], 0))
                {
                    myConsts->ic_gfxMem = gfxdevice->pd_ABaseAddress0;
                    myConsts->ic_gfxSize = -((gfxdevice->pd_Size0)&-16L);
                    myConsts->ic_gfxConfig = gfxdevice->pd_ABaseAddress2;
                    myConsts->ic_gfxType = VENDOR_ATI;
                    myConsts->ic_gfxSubType = 0;
                    D(("ATI card detected. Gfx address at %08lx, config address at %08lx\n", myConsts->ic_gfxMem, myConsts->ic_gfxConfig));
                    break;
                }
            cardNumber++;
            }
        }

        if (!gfxdevice)
        {
            PrintCrtErr(myConsts, "No supported VGA card detected");
            return NULL;
        }

        D(("Size of Gfx card in PCI memory is %08lx\n", myConsts->ic_gfxSize));

        //Add ATI Radeon memory as extra memory for K1/M1
        //Need to have Voodoo as primary VGA output
        //As the list has twice the memory name, we search it twice
        //Findname only returns first in the list
        //Also moved pcidma memory to bottom of memory list

        for (i=0; i<2; i++)
        {
            if (!(pcimemDMAnode = (struct MemHeader *)FindName(&SysBase->MemList, "pcidma memory")))
            {
                break;
            }
            if (!(pcimemDMAnode->mh_Node.ln_Succ))
            {
                break;
            }
            if (pcimemDMAnode->mh_Node.ln_Pri == -20)
            {
                break;
            }

            memPrio = -20;

            if ((!(myConsts->ic_gfxType == VENDOR_ATI)) && (deviceID == DEVICE_MPC8343E))
            {
                testSize = 0x2000000;
                testLen = ((ULONG)pcimemDMAnode->mh_Upper)-((ULONG)pcimemDMAnode->mh_Lower);

                for (n=0; n<4; n++)
                {
                    if (testSize > testLen)
                    {
                        break;
                    }

                    testSize = (testSize<<1);
                }

                if ((n > 0) && (n < 4))
                {
                    memPrio = -15;
                    myConsts->ic_startBAT = (((ULONG)pcimemDMAnode->mh_Lower) & (-(testSize)));
                    myConsts->ic_sizeBAT = testSize;

                    D(("Detected usable pcidma memory at %08lx of size %08lx\n", myConsts->ic_startBAT, myConsts->ic_sizeBAT));
                }
            }
            Disable();
            Remove((struct Node *)pcimemDMAnode);
            pcimemDMAnode->mh_Node.ln_Pri = memPrio;
            Enqueue(&SysBase->MemList, (struct Node *)pcimemDMAnode);
            Enable();
        }

#if 0
        if (myConsts->ic_gfxMem >>31)
        {
            PrintCrtErr(myConsts, "PPCPCI environment not set in ENVARC:Mediator");
        }
#endif
    }
    else
    {
        while (card = cardList[cardNumber])
        {
            deviceID = card >> 16;
            if (pppcdevice = Prm_FindBoardTags(NULL,
                                           PRM_Vendor, card & 0xffff,
                                           PRM_Device, deviceID,
                                           TAG_DONE))
            {
                break;
            }
            cardNumber++;
        }

        if (!(pppcdevice))
        {
            PrintCrtErr(myConsts, "No supported PPC PCI bridge detected");
            return NULL;
        }

        myConsts->ic_deviceID = deviceID;
        myConsts->ic_gfxSubType = DEVICE_VOODOO45;

        if (!(pgfxdevice = Prm_FindBoardTags(NULL,
                                             PRM_Vendor, VENDOR_3DFX,
                                             PRM_Device, DEVICE_VOODOO45,
                                             TAG_DONE)))
        {
            pgfxdevice = Prm_FindBoardTags(NULL,
                                           PRM_Vendor, VENDOR_3DFX,
                                           PRM_Device, DEVICE_VOODOO3,
                                           TAG_DONE);
            myConsts->ic_gfxSubType = DEVICE_VOODOO3;
        }

        if (pgfxdevice)
        {
            Prm_GetBoardAttrsTags(pgfxdevice, PRM_MemoryAddr0, (ULONG)&myConsts->ic_gfxConfig,
                                              PRM_MemoryAddr1, (ULONG)&myConsts->ic_gfxMem,
                                              PRM_MemorySize1, (ULONG)&myConsts->ic_gfxSize,
                                              TAG_DONE);
            myConsts->ic_gfxType = VENDOR_3DFX;

            D(("3DFX card detected, Gfx address at %08lx, config address at %08lx\n", myConsts->ic_gfxMem, myConsts->ic_gfxConfig));

            /*
             * THE SECOND GRAPHICS CARD'S REGISTERS (19 Nov 2026, the user: "go,
             * radeonbar2"): with the Voodoo as the card the PPC maps, a Radeon
             * next to it had no mapping, and a PPC driver's access to its
             * registers was a data exception (DAR = BAR2 + 0x9000). The first
             * Radeon of atiList keeps its BAR2 (PRM_MemoryAddr2, its 64 KB
             * register window, as the ATI branch below reads it) in
             * ic_gfx2Config; mmuSetup maps it (setupppc.c). NO COUNTERPART in
             * 17.13b (powerpc.s:357-359: an ATI's window only for an ATI main card).
             */
            {
                ULONG radeonNo;
                struct PCIBoard* radeon;

                for (radeonNo = 0; atiList[radeonNo]; radeonNo++)
                {
                    if (radeon = Prm_FindBoardTags(NULL, PRM_Vendor, VENDOR_ATI, PRM_Device, atiList[radeonNo], TAG_DONE))
                    {
                        Prm_GetBoardAttrsTags(radeon, PRM_MemoryAddr2, (ULONG)&myConsts->ic_gfx2Config, TAG_DONE);
                        D(("Second card, a Radeon: registers at %08lx\n", myConsts->ic_gfx2Config));
                        break;
                    }
                }
            }
        }
        else
        {
            cardNumber = 0;
            while (atiList[cardNumber])
            {
                if (pgfxdevice = Prm_FindBoardTags(NULL,
                                                   PRM_Vendor, VENDOR_ATI,
                                                   PRM_Device, atiList[cardNumber],
                                                   TAG_DONE))
                {
                    Prm_GetBoardAttrsTags(pgfxdevice,
                          PRM_MemoryAddr0, (ULONG)&myConsts->ic_gfxMem,
                          PRM_MemorySize0, (ULONG)&myConsts->ic_gfxSize,
                          PRM_MemoryAddr2, (ULONG)&myConsts->ic_gfxConfig,
                          TAG_DONE);
                    myConsts->ic_gfxType = VENDOR_ATI;
                    myConsts->ic_gfxSubType = 0;
                    D(("ATI card detected. Gfx address at %08lx, config address at %08lx\n", myConsts->ic_gfxMem, myConsts->ic_gfxConfig));
                    break;
                }
            cardNumber++;
            }
        }

        if (!pgfxdevice)
        {
            if (pgfxdevice = Prm_FindBoardTags(NULL,
                                             PRM_Vendor, VENDOR_TI,
                                             PRM_Device, DEVICE_PERMEDIA2,
                                             TAG_DONE))
            {
                    Prm_GetBoardAttrsTags(pgfxdevice,
                          PRM_MemoryAddr1, (ULONG)&myConsts->ic_gfxMem,
                          PRM_MemorySize1, (ULONG)&myConsts->ic_gfxSize,
                          PRM_MemoryAddr0, (ULONG)&myConsts->ic_gfxConfig,
                          TAG_DONE);
                    myConsts->ic_gfxType = VENDOR_TI;
                    myConsts->ic_gfxSubType = 0;
                    D(("Permedia2 card detected. Gfx address at %08lx, config address at %08lx\n", myConsts->ic_gfxMem, myConsts->ic_gfxConfig));
            }
            else
            {
                PrintCrtErr(myConsts, "No supported VGA card detected");
                return NULL;
            }

        }

        D(("Size of Gfx card in PCI memory is %08lx\n", myConsts->ic_gfxSize));

        devfuncnum = 0;
        pcimemDMAnode = 0;
    }

    getENVs(myConsts);

    /*
     * ENV:sonnet/AddRadeonMem: on a FireStorm with a Voodoo as the screen and
     * a K1 or PCI M1, the memory of a Radeon becomes extra memory
     * (findRadeonMem, below getENVs). It goes into the memory list once the
     * library base is set up.
     */
    if ((myConsts->ic_pciType == VENDOR_E3B) && (deviceID == DEVICE_MPC8343E) && (myConsts->ic_gfxType == VENDOR_3DFX))
    {
        radeonBase = findRadeonMem(myConsts, &radeonLen);
    }

    initPointer   = (*((ULONG*)(seglist << 2)) << 2);                   //setup
    kernelPointer = (*((ULONG*)(initPointer)) << 2);                   //kernel
    funPointer    = (*((ULONG*)(kernelPointer)) << 2);                //functions

    switch (deviceID)
    {
        case DEVICE_HARRIER:
        {
            cardData = SetupHarrier(myConsts, devfuncnum, ppcdevice, pppcdevice, initPointer);
            break;
        }
        case DEVICE_MPC8343E:
        {
            cardData = SetupKiller(myConsts, devfuncnum, ppcdevice, pppcdevice, initPointer);
            break;
        }
        case DEVICE_MPC8314E:
        {
            cardData = SetupPKiller(myConsts, devfuncnum, ppcdevice, pppcdevice, initPointer);
            break;
        }
        case DEVICE_MPC107:
        {
            cardData = SetupMPC107(myConsts, devfuncnum, ppcdevice, pppcdevice, initPointer, (ULONG)pcimemDMAnode);
            break;
        }
        default:
        {
            cardData = 0;
            D(("Error in device ID. Detected %08lx which is not supported\n", deviceID));
            break;
        }
    }

    if (!(cardData))
    {
        /*
         * L2: ONE REQUESTER AND ONE CleanUp. SetupKiller, SetupHarrier and
         * SetupMPC107 show their own error through PrintCrtErr before they
         * return FALSE; this general one is for a card whose setup showed
         * none -- an unsupported device ID, for one.
         */
        if (!(myConsts->ic_ErrShown))
        {
            PrintCrtErr(myConsts, "Error setting up PPC card");
        }
        return NULL;
    }

    D(("Waiting on PPC card to respond\n"));

#ifdef DEBUG
    /*
     * THE DEBUG BUILD: every change of the status word during the wait, the
     * first 16 with their read count. The time-out message alone shows only
     * the last value read: a STATUS_INIT that was later cleared also ends as
     * "not responding".
     */
    ULONG dbgLast    = cardData->id_Status;
    ULONG dbgChanges = 0;

    D(("Status %08lx when the wait starts, t=%ld\n", dbgLast, dbgTicks(myConsts)));
#endif

    for (i=0; i<0xEC0000; i++)
    {
        status = cardData->id_Status;

#ifdef DEBUG
        if (status != dbgLast)
        {
            if (dbgChanges < 16)
            {
                D(("Status %08lx after %ld reads, t=%ld\n", status, i, dbgTicks(myConsts)));
            }
            dbgChanges++;
            dbgLast = status;
        }
#endif

        switch (status)
        {
            case ERR_PPCOK:
            {
                break;
            }
            case ERR_PPCMMU:
            {
                PrintCrtErr(myConsts, "Error during MMU setup of PPC");
                return NULL;
            }
            case ERR_PPCMEM:
            {
                PrintCrtErr(myConsts, "No memory detected on the PPC card");
                return NULL;
            }
            case ERR_PPCCORRUPT:
            {
                PrintCrtErr(myConsts, "Memory corruption detected during setup");
                return NULL;
            }
            case ERR_PPCSETUP:
            {
                PrintCrtErr(myConsts, "General PPC setup error");
                return NULL;
            }
        }
        if (status == ERR_PPCOK)
        {
            break;
        }
    }

    if (i == 0xEC0000)
    {
#ifdef DEBUG
        D(("Timed out after %ld reads, t=%ld: last status %08lx, %ld changes\n", i, dbgTicks(myConsts), status, dbgChanges));

        /* setupPPC's stage in this build (setupppc.c DBGMARK, 0x5043000n), in page zero of the card's RAM */
        ULONG dbgZpFirst = ((volatile struct PPCZeroPage*)cardData->id_MemBase)->zp_Status;

        D(("zp_Status at the time-out: %08lx (card RAM at %08lx)\n", dbgZpFirst, (ULONG)cardData->id_MemBase));

        if (deviceID == DEVICE_MPC8314E)
        {
            /*
             * THE DEBUG BUILD: the board after the wait. RAM 0xf0 keeps the
             * library's RSTE test word until the PPC setup code clears
             * 0x0-0xff (setupppc.c:947-951): RSTE with the jump still at
             * 0x900 means the jump never ran; all zero, that the board's
             * RAM was cleared; all ones, that the board no longer answers.
             * Then the status word once more after CINVL: a value other
             * than the plain read means the 68k data cache answered the
             * wait loop.
             */
            D(("PCIe board at the time-out: IMMRBAR %08lx RSR %08lx RMR %08lx SWCRR %08lx SWCNR %08lx\n",
               readmemL(dbgPexConfig, IMMR_IMMRBAR), readmemL(dbgPexConfig, IMMR_RSR),
               readmemL(dbgPexConfig, IMMR_RMR), readmemL(dbgPexConfig, IMMR_SWCRR),
               readmemL(dbgPexConfig, IMMR_SWCNR)));
            D(("PCIe board RAM at the time-out: 0xf0 %08lx 0x8f4 %08lx 0x900 %08lx 0x100000 %08lx 0x100004 %08lx\n",
               readmemL(dbgPexMem, 0xf0), readmemL(dbgPexMem, VEC_DECREMENTER - 12),
               readmemL(dbgPexMem, VEC_DECREMENTER), readmemL(dbgPexMem, 0x100000),
               readmemL(dbgPexMem, 0x100004)));

            APTR  dbgStack = SuperState();
            cinv(dbgPexMem + 0x100004);
            ULONG dbgWord  = readmemL(dbgPexMem, 0x100004);
            UserState(dbgStack);

            D(("Status word at 0x100004 after CINVL: %08lx\n", dbgWord));

            dbgPexWindows(dbgPexConfig, "PCIe windows at the time-out");

            /*
             * DEBUG-INIT 2: 60 more seconds, a reading every half second,
             * printed when a value changes, every 10 seconds, and at the
             * end: the card's register base and reset status through BAR0,
             * and the library's words in its RAM through BAR1. Memory reads
             * only: a config read to a card that is resetting can be
             * retried for ever.
             */
            {
                ULONG dbgPrev[6] = { 0, 0, 0, 0, 0, 0 };
                ULONG dbgNow[6];
                ULONG dbgStep, dbgK, dbgDiff;

                for (dbgStep = 0; dbgStep < 120; dbgStep++)
                {
                    Delay(TICKS_PER_SECOND / 2);

                    dbgNow[0] = readmemL(dbgPexConfig, IMMR_IMMRBAR);
                    dbgNow[1] = readmemL(dbgPexConfig, IMMR_RSR);
                    dbgNow[2] = readmemL(dbgPexMem, 0xf0);
                    dbgNow[3] = readmemL(dbgPexMem, VEC_DECREMENTER);
                    dbgNow[4] = readmemL(dbgPexMem, 0x100000);
                    dbgNow[5] = readmemL(dbgPexMem, 0x100004);

                    dbgDiff = 0;
                    for (dbgK = 0; dbgK < 6; dbgK++)
                    {
                        if (dbgNow[dbgK] != dbgPrev[dbgK])
                        {
                            dbgDiff = 1;
                        }
                        dbgPrev[dbgK] = dbgNow[dbgK];
                    }

                    if ((dbgDiff) || (!(dbgStep % 20)) || (dbgStep == 119))
                    {
                        D(("Watch %ld, t=%ld: [%08lx] IMMRBAR %08lx [%08lx] RSR %08lx; 0xf0 %08lx 0x900 %08lx 0x100000 %08lx 0x100004 %08lx\n",
                           dbgStep, dbgTicks(myConsts),
                           dbgPexConfig + IMMR_IMMRBAR, dbgNow[0], dbgPexConfig + IMMR_RSR, dbgNow[1],
                           dbgNow[2], dbgNow[3], dbgNow[4], dbgNow[5]));
                    }
                }
            }
        }
#endif
        switch (status)
        {
            case STATUS_INIT:
            case ERR_PPCOK:
            {
                PrintCrtErr(myConsts, "PowerPC CPU possibly crashed during setup");
#ifdef DEBUG
                dbgAfterCleanUp();
#endif
                return NULL;
            }
#if 0
            case 0xabcdabcd:
            {
                PrintCrtErr(myConsts, "PowerPC CPU not responding");
                return NULL;
            }
#endif
            default:
            {
                PrintCrtErr(myConsts, "PowerPC CPU not responding");
#ifdef DEBUG
                dbgAfterCleanUp();
#endif
                return NULL;
            }
        }
    }

    ULONG memAddress = cardData->id_MemBase + 0x80;
    APTR sysStack = SuperState();
    writememL(memAddress, 0, SUPERKEY);
    cinv(memAddress);
    ULONG checkV = readmemL(memAddress, 0);
    UserState(sysStack);

    if (!(checkV == SUPERKEY))
    {
        PrintCrtErr(myConsts, "PPC memory not set as being cache inhibited");
        return NULL;
    }

    writememL(memAddress, 0, 0);

    myZeroPage = (struct PPCZeroPage*)cardData->id_MemBase;
    myConsts->ic_MemBase = (ULONG)myZeroPage;

    ULONG busClock = measureBusClock(myConsts, myZeroPage);

    nameSpace = AllocVec(16L, MEMF_PUBLIC|MEMF_CLEAR|MEMF_REVERSE);

    if (!(nameSpace))
    {
        PrintCrtErr(myConsts, "General memory allocation error");
        return NULL;
    }

    CopyMemQuick("ppc memory", nameSpace, 16L);

    myPPCMemHeader = (struct MemHeader*)((ULONG)myZeroPage + MEM_GAP);

    D(("Accessible PPC memory set up with header at %08lx\n", myPPCMemHeader));

    /*
     * THE 831X (PCIe M1) RESERVES ITS PAGE TABLE FROM THE 68k POOL. Its table
     * is at the top of RAM (setupppc.c), so the pool's upper bound must sit
     * below it (mh_Upper = top - ptSize), the else branch -- otherwise
     * AllocVec(MEMF_REVERSE) hands out PowerPCBase inside the table (it did:
     * PA 0x7FF61F0 in the 0x7E00000 table) and the first NewListPPC write
     * corrupts a PTE, hanging the PPC in its exception handler. MATCHES 17.13b
     * (powerpc.s:604-605, MH_UPPER = memlen - PageTableSize) and the
     * Harrier/MPC107 branch. The 834X (K1) keeps the full top: its table
     * stays low.
     */
    if (deviceID == DEVICE_MPC8343E)
    {
        myPPCMemHeader->mh_Upper = (APTR)((ULONG)myZeroPage + (cardData->id_MemSize));
        bytesFree = (cardData->id_MemSize - MEM_GAP - sizeof(struct MemHeader));
    }
    else
    {
        myPPCMemHeader->mh_Upper = (APTR)((ULONG)myZeroPage + (cardData->id_MemSize) - (myZeroPage->zp_PageTableSize));
        bytesFree = (cardData->id_MemSize - myZeroPage->zp_PageTableSize - MEM_GAP - sizeof(struct MemHeader));
    }

    /*
     * ON AN A1200 TX the 68k reaches this memory through windows that have to be
     * moved, so what nobody asked PPC memory for comes from the Amiga's own fast
     * memory as long as there is any. MEMF_PPC requests are served from here
     * whatever the priority. 17.13b: DIVERGES, 1 on every board (powerpc.s:594).
     */
    myPPCMemHeader->mh_Node.ln_Type = NT_MEMORY;
    myPPCMemHeader->mh_Node.ln_Pri = (a1200Mediator) ? A1200_PRI : 1;
    myPPCMemHeader->mh_Node.ln_Name = nameSpace;
    myPPCMemHeader->mh_First = (struct MemChunk*)((ULONG)myPPCMemHeader + sizeof(struct MemHeader));

    myPPCMemHeader->mh_First->mc_Next = NULL;
    myPPCMemHeader->mh_First->mc_Bytes = bytesFree;

    myPPCMemHeader->mh_Free = bytesFree;
    myPPCMemHeader->mh_Lower = (APTR)((ULONG)myPPCMemHeader + sizeof(struct MemHeader));
    myPPCMemHeader->mh_Attributes = MEMF_PUBLIC|MEMF_FAST|MEMF_PPC;

    Disable();

    Enqueue(&SysBase->MemList, (struct Node*)myPPCMemHeader);

    PowerPCBase = mymakeLibrary(myConsts, funPointer);

    Enable();

    D(("Inserted PPC memory into Exec memory list\n"));

    if (!(PowerPCBase))
    {
        PrintCrtErr(myConsts, "Error during library function setup");
        return NULL;
    }

    D(("Library base set up at %08lx\n", PowerPCBase));

    /*
     * ENV:sonnet/AddRadeonMem: THE RADEON'S MEMORY IN THE MEMORY LIST. The
     * header and its name sit at the start of that memory, the free chunk
     * from RADEON_HDR on. Priority -15, as 17.13b gave the Mediator's
     * "pcidma memory" (powerpc.s:416, :422), so the M1's own memory
     * (priority 1) is used first; the attributes are the M1's (above), so
     * the PPC's MEMF_PPC requests reach it. The PPC maps it through BAT3
     * since its start (setupppc.c). DIVERGES from 17.13b, which only changed
     * the priority of a node the Mediator had made; it made none itself.
     */
    if (radeonBase)
    {
        struct MemHeader* radeonHeader = (struct MemHeader*)radeonBase;

        CopyMem((APTR)RADEON_NAME, (APTR)(radeonBase + sizeof(struct MemHeader)), sizeof(RADEON_NAME));

        radeonHeader->mh_Node.ln_Type    = NT_MEMORY;
        radeonHeader->mh_Node.ln_Pri     = RADEON_PRI;
        radeonHeader->mh_Node.ln_Name    = (char*)(radeonBase + sizeof(struct MemHeader));
        radeonHeader->mh_Attributes      = MEMF_PUBLIC|MEMF_FAST|MEMF_PPC;
        radeonHeader->mh_First           = (struct MemChunk*)(radeonBase + RADEON_HDR);
        radeonHeader->mh_Lower           = (APTR)(radeonBase + RADEON_HDR);
        radeonHeader->mh_Upper           = (APTR)(radeonBase + radeonLen);
        radeonHeader->mh_Free            = radeonLen - RADEON_HDR;
        radeonHeader->mh_First->mc_Next  = NULL;
        radeonHeader->mh_First->mc_Bytes = radeonLen - RADEON_HDR;

        CacheClearU();

        Disable();
        Enqueue(&SysBase->MemList, (struct Node*)radeonHeader);
        Enable();

        D(("AddRadeonMem: %08lx bytes of Radeon memory at %08lx in the memory list\n", radeonLen - RADEON_HDR, radeonBase + RADEON_HDR));
    }

    PowerPCBase->PPC_DosLib  = (APTR)DOSBase;
    PowerPCBase->PPC_SegList = (APTR)seglist;
    PowerPCBase->PPC_Flags   = (UBYTE)((myConsts->ic_env3 >> 21) | (myConsts->ic_env3 >> 14) | (myConsts->ic_env3 >> 7) | myConsts->ic_env3);

    /*
     * ENV:sonnet/ReportG4asG3: every G4 reported as a G3, AltiVec never
     * enabled. Unset, the library is as before: AltiVec switched on per task
     * through the AltiVec Unavailable exception. The PPC reads the flag in
     * setupPPC (setupppc.c, pp_EnAltivec) -- safe because it is set here,
     * before zp_PowerPCBase (below) and before MasterControl releases the
     * PPC (zp_Status = STATUS_INIT, support68k.c). The G4-as-G3 test build
     * forces it on.
     */
    if (myConsts->ic_env4 >> 24)
    {
        PowerPCBase->PPC_Flags |= LIB_FLAGPPC_RG3;
    }
#ifdef G4_AS_G3
    PowerPCBase->PPC_Flags |= LIB_FLAGPPC_RG3;
#endif

    myPPCBase = PowerPCBase;

    struct PrivatePPCBase* myBase = (struct PrivatePPCBase*)PowerPCBase;

    switch (deviceID)
    {
        case DEVICE_HARRIER:
		{
		    myBase->pp_BridgeConfig    = cardData->id_ConfigBase;
            myBase->pp_BridgeMsgs      = cardData->id_MsgsBase;
            myBase->pp_BridgeMPIC      = cardData->id_MPICBase;
            break;
		}
        case DEVICE_MPC8343E:
        case DEVICE_MPC8314E:
		{
		    myBase->pp_BridgeConfig    = cardData->id_ConfigBase;
            break;
		}
        case DEVICE_MPC107:
		{
		    myBase->pp_BridgeMsgs      = cardData->id_MsgsBase;
            break;
		}
    }

    myBase->pp_DeviceID                = deviceID;
    myBase->pp_BusClock                = busClock;     /* 0: not measured, setupPPC takes its constant */
    myBase->pp_MirrorList.mlh_Head     = (struct MinNode*)&myBase->pp_MirrorList.mlh_Tail;
    myBase->pp_MirrorList.mlh_TailPred = (struct MinNode*)&myBase->pp_MirrorList.mlh_Head;
    myBase->pp_UtilityBase             = UtilityBase;
    myBase->pp_PPCMemBase              = (ULONG)myZeroPage;
    /*
     * THE KERNEL'S EXCEPTION STACK, in ordinary cached PPC memory, as the
     * original takes its own from the memory powerpc.library hands
     * warp.library at Energize (warp.p:128, :164-172). A 68k address in PPC
     * memory is the PPC's effective address, so setupppc.c uses it as it
     * is. If the allocation fails the word stays 0 and the exception entry
     * keeps using the interrupted r1, as it did before 24 Oct 2026.
     * FIXES.md "THE PHASE SPLIT", 24 Oct 2026.
     */
    myBase->pp_ExcStackMem = AllocVec(EXCSTACK_SIZE, MEMF_PUBLIC|MEMF_PPC|MEMF_REVERSE|MEMF_CLEAR);
    /*
     * WHERE KSystemCall RUNS ON THE PPC, for an exception handler's SetCache and
     * message frames (REVIEW-LIB.md K1). The kernel hunk is copied from
     * kernelPointer + 4 to OFFSET_KERNEL (the CopyMem below) and runs there, so
     * a kernel symbol's PPC address is its offset in the hunk plus
     * OFFSET_KERNEL -- the vectors branch to OFFSET_KERNEL the same way
     * (setupppc.c:415).
     */
    myBase->pp_KSystemCall = OFFSET_KERNEL + ((ULONG)KSystemCall - (kernelPointer + 4));

    myZeroPage->zp_SysBase      = SysBase;
    myZeroPage->zp_PPCMemHeader = myPPCMemHeader;
    myZeroPage->zp_PowerPCBase  = PowerPCBase;
    myZeroPage->zp_PPCMemBase   = (ULONG)myZeroPage;

    /*
     * The dummy warp.library is built by hand rather than with MakeLibrary.
     *
     * MakeLibrary allocates with plain AllocMem, which puts the base and its
     * jump table in Amiga memory. That was harmless while the library was only
     * ever opened from the 68k side, but iFUSION reads its vectors from the
     * PPC -- "lwz r0,LVO+2(r3)" with WarpBase in r3 -- and the PPC is on the
     * PCI bus and cannot address Amiga memory at all. An unmapped read there
     * comes back as 0xFFFFFFFF, which lands in LR and branches to 0xFFFFFFFC.
     *
     * So it is allocated MEMF_PPC, exactly as PowerPCBase itself is above, and
     * the table is constructed the same way: six bytes per vector, a 0x4EF9
     * JMP opcode followed by the four-byte address, vector n at base-6*(n+1).
     */
    struct Library* WarpBase;

    {
        UBYTE* warpMem;
        UBYTE* warpVec;
        ULONG  warpNegSize = ((WARPVEC_COUNT * 6) + 3) & -4;

        /* funOffset is not kept anywhere, but it can be recovered exactly: the
         * first PPC function in PowerPCBase -- myRun68K, index
         * NUM_OF_68K_FUNCS, LVO -300 -- has its relocated address sitting at
         * PowerPCBase-298. The difference against the unrelocated pointer is
         * the offset the PPC half of the table was built with. */
        ULONG funOffset = *((ULONG*)((UBYTE*)PowerPCBase -
                                     (6 * (NUM_OF_68K_FUNCS + 1)) + 2))
                          - (ULONG)myRun68K;

        if (!(warpMem = (UBYTE*)AllocVec(sizeof(struct WarpBase) + warpNegSize,
                                         MEMF_PUBLIC|MEMF_PPC|MEMF_REVERSE|MEMF_CLEAR)))
        {
            PrintCrtErr(myConsts, "Could not set up dummy warp.library");
            return NULL;
        }

        WarpBase = (struct Library*)(warpMem + warpNegSize);
        warpVec  = (UBYTE*)WarpBase;

        for (int n = 0; n < WARPVEC_COUNT; n++)
        {
            APTR funAddr = WarpVectors[n];

            if ((n == WARPVEC_CALCTABLESIZE) || (n == WARPVEC_ADDADDRSPACE) ||
                (n == WARPVEC_REMOVEADDRSPACE) || (n == WARPVEC_READRC))
            {
                funAddr = (UBYTE*)funAddr + funOffset;      /* a PPC function */
            }

            *((ULONG*)(warpVec - 4)) = (ULONG)funAddr;
            *((UWORD*)(warpVec - 6)) = 0x4ef9;

            warpVec -= 6;
        }

        WarpBase->lib_NegSize = warpNegSize;
        WarpBase->lib_PosSize = sizeof(struct WarpBase);

        InitStruct(&WarpInitData[0], WarpBase, 0);

        WarpBase->lib_Node.ln_Name = "warp.library";        //Initializer of ln_Name does not seem to work with vbcc
        WarpBase->lib_IdString =     "$VER: warp.library 5.2 (6.10.26)\r\n";

        ((struct WarpBase*)WarpBase)->wb_PowerPCBase = (APTR)PowerPCBase;

        CacheClearU();
    }

    AddLibrary(WarpBase);

    CopyMem((APTR)(kernelPointer + 4), (APTR)(cardData->id_MemBase + OFFSET_KERNEL), *((ULONG*)(kernelPointer - 4)));

    CacheClearU();

    D(("Copied PPC kernel code into place\n"));

    struct Interrupt* myInt = &gortNode;       /* L8, static */
    myInt->is_Code = (APTR)&GortEntry;
    myInt->is_Data = NULL;
    myInt->is_Node.ln_Pri = 110;
    myInt->is_Node.ln_Name = "Gort\0";
    myInt->is_Node.ln_Type = NT_INTERRUPT;


    if (openPciCard)
    {
        struct Library* OpenPciBase = (struct Library*)myConsts->ic_PciBase;
        struct TagItem ownerTags[] =
        {
            PRM_BoardOwner, (ULONG)PowerPCBase,
            TAG_DONE
        };

        if (!(pci_add_intserver(myInt, openPciCard)))
        {
            PrintCrtErr(myConsts, "openpci.library has no interrupt for the PPC card");
            return NULL;
        }

        SetBoardAttrsA(openPciCard, (struct TagItem*)&ownerTags);
    }
    else
    if (myConsts->ic_pciType == VENDOR_ELBOX)
    {
        AddInterrupt(ppcdevice, myInt);
        SetInterrupt(ppcdevice);
    }
    else
    {
        Prm_AddIntServer(pppcdevice, myInt);
        Prm_SetBoardAttrsTags(pppcdevice, PRM_BoardOwner,
                             (ULONG)PowerPCBase, TAG_END);
    }

    D(("Gort 68K interrupt now running at %08lx\n", myInt));

    if(!(myProc = CreateNewProcTags(
                           NP_Entry, (ULONG)&MasterControl,
                           NP_Name, "MasterControl",
                           NP_Priority, 1,
                           NP_StackSize, 0x20000,
                           TAG_DONE)))
    {
        PrintCrtErr(myConsts, "Error setting up 68K MasterControl process");
        return NULL;
    }

    D(("MasterControl now running at %08lx\n", myProc));

    myProc->pr_Task.tc_UserData = (APTR)myConsts;
    Signal((struct Task*)myProc, SIGBREAKF_CTRL_F);

#ifdef DEBUG
    /*
     * THE DEBUG BUILD: the zero-page status during the wait for STATUS_READY.
     * setupPPC writes its stage there in this build (setupppc.c DBGMARK,
     * 0x5043000n), so the last value read is the stage the PPC reached. The
     * extra read in the loop makes the debug build's time-out longer.
     */
    ULONG dbgZpLast    = myZeroPage->zp_Status;
    ULONG dbgZpChanges = 0;

    D(("Waiting for STATUS_READY: zp_Status %08lx, zp_DECCounter %08lx, t=%ld\n",
       dbgZpLast, myZeroPage->zp_DECCounter, dbgTicks(myConsts)));
#endif

    for (i=0; i<0xEC0000; i++)
    {
#ifdef DEBUG
        ULONG dbgZpNow = myZeroPage->zp_Status;

        if (dbgZpNow != dbgZpLast)
        {
            if (dbgZpChanges < 16)
            {
                D(("zp_Status %08lx after %ld reads, t=%ld\n", dbgZpNow, i, dbgTicks(myConsts)));
            }
            dbgZpChanges++;
            dbgZpLast = dbgZpNow;
        }
#endif
        if (myZeroPage->zp_Status == STATUS_READY)
        {
            break;
        }
    }
    if (i == 0xEC0000)
    {
#ifdef DEBUG
        ULONG dbgZpEnd  = myZeroPage->zp_Status;
        ULONG dbgDecEnd = myZeroPage->zp_DECCounter;

        D(("Timed out waiting for STATUS_READY after %ld reads, t=%ld: zp_Status %08lx, zp_DECCounter %08lx, %ld changes\n",
           i, dbgTicks(myConsts), dbgZpEnd, dbgDecEnd, dbgZpChanges));
#endif
        PrintCrtErr(myConsts, "PowerPC CPU possibly crashed during setup");
        return NULL;
    }
#ifdef DEBUG
    D(("STATUS_READY after %ld reads, t=%ld\n", i, dbgTicks(myConsts)));
#endif

    /*
     * L6: THE MPC107's WAIT FOR THE PPC'S FIRST EXCEPTION IS BOUNDED, as the wait
     * for STATUS_READY above it. zp_DECCounter is raised only at exception entry
     * (kernel.s, the longword at 0x24 of page zero), so a PPC that stopped after
     * STATUS_READY left the unbounded loop that stood in the switch below spinning
     * for good, and ramlib with it. The wait is here, before the Exec patches, and
     * not in the switch where it was: a failure now leaves the machine as the
     * STATUS_READY failure does, and not with patches installed that point into a
     * segment ramlib then frees. 17.13b has no such wait, 17.15 had it unbounded
     * (REVIEW-LIB.md L6); WarpOS has no MPC107 code (a search of warpos/ for
     * MPC107 and DECCounter finds no line, 12 Nov 2026).
     */
    if (deviceID == DEVICE_MPC107)
    {
        for (i=0; i<0xEC0000; i++)
        {
            if (myZeroPage->zp_DECCounter)
            {
                break;
            }
        }
        if (i == 0xEC0000)
        {
            PrintCrtErr(myConsts, "PowerPC CPU stopped after setup");
            return NULL;
        }
    }

    Disable();

    /*
     * L4: A FAILED RAMLIB STACK INCREASE IS PASSED OVER, as 17.13b does --
     * it does not read the result (powerpc.s:749-755). This showed a
     * requester with interrupts off and returned with them still off, so
     * the machine hung, and with the library half installed (REVIEW-LIB.md
     * L3). ChangeStackRamLib fails only when AllocVec(0x4000) does
     * (functions68k.s:76-81).
     */
    if (!(ChangeStackRamLib(0x4000, SysBase)))
    {
        D(("Could not increase the ramlib stack size; going on\n"));
    }

    OldLoadSeg    = SetFunction((struct Library*)DOSBase, _LVOLoadSeg,    (ULONG (*)())patchLoadSeg);
    OldNewLoadSeg = SetFunction((struct Library*)DOSBase, _LVONewLoadSeg, (ULONG (*)())patchNewLoadSeg);
    OldAddTask    = SetFunction((struct Library*)SysBase, _LVOAddTask,    (ULONG (*)())patchAddTask);
    OldRemTask    = SetFunction((struct Library*)SysBase, _LVORemTask,    (ULONG (*)())patchRemTask);
    OldAllocMem   = SetFunction((struct Library*)SysBase, _LVOAllocMem,   (ULONG (*)())patchAllocMem);

    if (a1200Mediator)      //stacks and task structures in Amiga memory (support68k.c)
    {
        OldCreateProc    = SetFunction((struct Library*)DOSBase, _LVOCreateProc,    (ULONG (*)())patchCreateProc);
        OldCreateNewProc = SetFunction((struct Library*)DOSBase, _LVOCreateNewProc, (ULONG (*)())patchCreateNewProc);
        OldRunCommand    = SetFunction((struct Library*)DOSBase, _LVORunCommand,    (ULONG (*)())patchRunCommand);
        OldSystemTagList = SetFunction((struct Library*)DOSBase, _LVOSystemTagList, (ULONG (*)())patchSystemTagList);
    }

    Enable();

    D(("Completed adding various patches to Exec library\n"));

    switch (myBase->pp_DeviceID)
    {
        case DEVICE_MPC8343E:
        case DEVICE_MPC8314E:
        {
            struct Interrupt* myInt2 = &zenNode;   /* L8, static */
            myInt2->is_Code = (APTR)&ZenEntry;
            myInt2->is_Data = NULL;
            myInt2->is_Node.ln_Pri = -50;
            myInt2->is_Node.ln_Name = "Zen\0";
            myInt2->is_Node.ln_Type = NT_INTERRUPT;
            AddIntServer(INTB_VERTB, myInt2);
            D(("Zen support interrupt now running at %08lx\n", myInt2));

            break;
        }
        case DEVICE_MPC107:
        {
            /* the wait for zp_DECCounter is bounded above, before the Exec patches (L6) */
            if (openPciCard)
            {
                /* no ConfigDev here: the 512 MB that hold the card's own memory window */
                ULONG pciWindow = (openPciAttr(myConsts, openPciCard, PRM_MemoryAddr0) - offset) & 0xE0000000;
                pciWindow = (swap32(pciWindow | MPC107_TWR_512MB)) & -2;
                writememL(myBase->pp_BridgeMsgs, MPC107_OTWR, pciWindow);
                writememL(myBase->pp_BridgeMsgs, MPC107_OMBAR, pciWindow + ((OFFSET_PCIMEM + offset) >> 24));
                break;
            }
            ULONG otwrValue = (swap32(((ULONG)(cd->cd_BoardAddr) - offset) | MPC107_TWR_512MB)) & -2;
            writememL(myBase->pp_BridgeMsgs, MPC107_OTWR, otwrValue);
            writememL(myBase->pp_BridgeMsgs, MPC107_OMBAR, otwrValue + ((OFFSET_PCIMEM + offset) >> 24));
            break;
        }
    }

    struct TagItem myTags[] =
    {
        TASKATTR_CODE,   *((ULONG*)(((ULONG)PowerPCBase + _LVOSystemStart + 2))),
        TASKATTR_NAME,   (ULONG)"Kryten",
        TASKATTR_R3,     (ULONG)PowerPCBase,
        TASKATTR_SYSTEM, TRUE,
        TAG_DONE
    };

    if (!(myCreatePPCTask((struct PrivatePPCBase*)PowerPCBase, (struct TagItem*)&myTags)))
    {
        PrintError(SysBase, "Error setting up Kryten PPC process");
        return NULL;
    }
    D(("Started Kryten PPC cleanup task\n"));

    struct Library* ppcemu;

    if (ppcemu = OpenLibrary("ppc.library", 46L))
    {
        if (ppcemu->lib_Revision < 41)
        {
            PrintError(SysBase, "Phase 5 ppc.library detected. Please remove it");
            return NULL;
        }
    D(("Opened ppc.library emulator for PowerUP support\n"));
    }

    D(("Done!\n"));
    return PowerPCBase;
}

/********************************************************************************************
*
*	All the different functions of this library
*
*********************************************************************************************/

/*
 * The dummy warp.library's jump table.
 *
 * Vector n sits at LVO -(6 + 6n), so the table has to run as far as the
 * highest function anything calls. iFUSION calls four of them -- the offsets
 * are from warpos/hal/warp_lib.i -- and the table must therefore reach index
 * 68, which is LVO -414, the last warp.library vector:
 *
 *     index 45   LVO -276   CalcTableSize
 *     index 46   LVO -282   AddAddrSpace
 *     index 63   LVO -384   RemoveAddrSpace
 *     index 66   LVO -402   ReadRC
 *
 * The four are PPC functions, so their entries are patched with funOffset
 * after MakeLibrary has built the table; see fixWarpPPCVector below.
 */
static const APTR WarpVectors[] =
{
	(APTR)warpOpen,				   //for WarpDT          index 0,  LVO -6
	(APTR)warpClose,			   //                    index 1,  LVO -12
	(APTR)myReserved,			   //Expunge             index 2,  LVO -18
	(APTR)myReserved,			   //Reserved            index 3,  LVO -24

	(APTR)myReserved, (APTR)myReserved, (APTR)myReserved, (APTR)myReserved,  //  4.. 7
	(APTR)myReserved, (APTR)myReserved, (APTR)myReserved, (APTR)myReserved,  //  8..11
	(APTR)myReserved, (APTR)myReserved, (APTR)myReserved, (APTR)myReserved,  // 12..15
	(APTR)myReserved, (APTR)myReserved, (APTR)myReserved, (APTR)myReserved,  // 16..19
	(APTR)myReserved, (APTR)myReserved, (APTR)myReserved, (APTR)myReserved,  // 20..23
	(APTR)myReserved, (APTR)myReserved, (APTR)myReserved, (APTR)myReserved,  // 24..27
	(APTR)myReserved, (APTR)myReserved, (APTR)myReserved, (APTR)myReserved,  // 28..31
	(APTR)myReserved, (APTR)myReserved, (APTR)myReserved, (APTR)myReserved,  // 32..35
	(APTR)myReserved, (APTR)myReserved, (APTR)myReserved, (APTR)myReserved,  // 36..39
	(APTR)myReserved, (APTR)myReserved, (APTR)myReserved, (APTR)myReserved,  // 40..43
	(APTR)myReserved,														 // 44

	(APTR)myCalcTableSize,		   //                    index 45, LVO -276
	(APTR)myAddAddrSpace,		   //                    index 46, LVO -282

	(APTR)myReserved, (APTR)myReserved, (APTR)myReserved, (APTR)myReserved,  // 47..50
	(APTR)myReserved, (APTR)myReserved, (APTR)myReserved, (APTR)myReserved,  // 51..54
	(APTR)myReserved, (APTR)myReserved, (APTR)myReserved, (APTR)myReserved,  // 55..58
	(APTR)myReserved, (APTR)myReserved, (APTR)myReserved, (APTR)myReserved,  // 59..62

	(APTR)myRemoveAddrSpace,	   //                    index 63, LVO -384

	(APTR)myReserved, (APTR)myReserved,										 // 64..65

	(APTR)myReadRC,				   //                    index 66, LVO -402

	(APTR)myReserved, (APTR)myReserved,										 // 67..68

    (APTR) -1
};


static const APTR LibVectors[] =
{
    (APTR)myOpen,                 //Table of 68k functions
    (APTR)myClose,
    (APTR)myExpunge,
    (APTR)myReserved,
    (APTR)myRunPPC,
	(APTR)myWaitForPPC,
	(APTR)myGetCPU,
	(APTR)myPowerDebugMode,
	(APTR)myAllocVec32,
	(APTR)myFreeVec32,
	(APTR)mySPrintF68K,
	(APTR)myAllocXMsg,
	(APTR)myFreeXMsg,
	(APTR)myPutXMsg,
	(APTR)myGetPPCState,
	(APTR)mySetCache68K,
	(APTR)myCreatePPCTask,
	(APTR)myCausePPCInterrupt,

    (APTR)myReserved,            //Table of reserved 68k functions
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,
    (APTR)myReserved,


    (APTR)myRun68K,              //Table of PPC functions
	(APTR)myWaitFor68KLVO,       //Q1: the library call; Run68K and Run68KLowLevel use myWaitFor68K
	(APTR)mySPrintF,
	(APTR)myRun68KLowLevel,
	(APTR)myAllocVecPPC,
	(APTR)myFreeVecPPC,
	(APTR)myCreateTaskPPC,
	(APTR)myDeleteTaskPPC,
	(APTR)myFindTaskPPC,
	(APTR)myInitSemaphorePPC,
	(APTR)myFreeSemaphorePPC,
	(APTR)myAddSemaphorePPC,
	(APTR)myRemSemaphorePPC,
	(APTR)myObtainSemaphorePPC,
	(APTR)myAttemptSemaphorePPC,
	(APTR)myReleaseSemaphorePPC,
	(APTR)myFindSemaphorePPC,
	(APTR)myInsertPPC,
	(APTR)myAddHeadPPC,
	(APTR)myAddTailPPC,
	(APTR)myRemovePPC,
	(APTR)myRemHeadPPC,
	(APTR)myRemTailPPC,
	(APTR)myEnqueuePPC,
	(APTR)myFindNamePPC,
	(APTR)myFindTagItemPPC,
	(APTR)myGetTagDataPPC,
	(APTR)myNextTagItemPPC,
	(APTR)myAllocSignalPPC,
	(APTR)myFreeSignalPPC,
	(APTR)mySetSignalPPC,
	(APTR)mySignalPPC,
	(APTR)myWaitPPC,
	(APTR)mySetTaskPriPPC,
	(APTR)mySignal68K,
	(APTR)mySetCache,
	(APTR)mySetExcHandler,
	(APTR)myRemExcHandler,
	(APTR)mySuper,
	(APTR)myUser,
	(APTR)mySetHardware,
	(APTR)myModifyFPExc,
	(APTR)myWaitTime,
	(APTR)myChangeStack,
	(APTR)myLockTaskList,
	(APTR)myUnLockTaskList,
	(APTR)mySetExcMMU,
	(APTR)myClearExcMMU,
	(APTR)myChangeMMU,
	(APTR)myGetInfo,
	(APTR)myCreateMsgPortPPC,
	(APTR)myDeleteMsgPortPPC,
	(APTR)myAddPortPPC,
	(APTR)myRemPortPPC,
	(APTR)myFindPortPPC,
	(APTR)myWaitPortPPC,
	(APTR)myPutMsgPPC,
	(APTR)myGetMsgPPC,
	(APTR)myReplyMsgPPC,
	(APTR)myFreeAllMem,
	(APTR)myCopyMemPPC,
	(APTR)myAllocXMsgPPC,
	(APTR)myFreeXMsgPPC,
	(APTR)myPutXMsgPPC,
	(APTR)myGetSysTimePPC,
	(APTR)myAddTimePPC,
	(APTR)mySubTimePPC,
	(APTR)myCmpTimePPC,
	(APTR)mySetReplyPortPPC,
	(APTR)mySnoopTask,
	(APTR)myEndSnoopTask,
	(APTR)myGetHALInfo,
	(APTR)mySetScheduling,
	(APTR)myFindTaskByID,
	(APTR)mySetNiceValue,
	(APTR)myTrySemaphorePPC,
	(APTR)myAllocPrivateMem,
	(APTR)myFreePrivateMem,
	(APTR)myResetPPC,
	(APTR)myNewListPPC,
	(APTR)mySetExceptPPC,
	(APTR)myObtainSemaphoreSharedPPC,
	(APTR)myAttemptSemaphoreSharedPPC,
	(APTR)myProcurePPC,
	(APTR)myVacatePPC,
	(APTR)myCauseInterrupt,
	(APTR)myCreatePoolPPC,
	(APTR)myDeletePoolPPC,
	(APTR)myAllocPooledPPC,
	(APTR)myFreePooledPPC,
	(APTR)myRawDoFmtPPC,
	(APTR)myPutPublicMsgPPC,
	(APTR)myAddUniquePortPPC,
	(APTR)myAddUniqueSemaphorePPC,
	(APTR)myIsExceptionMode,

    (APTR)SystemStart,           //PRIVATE
    (APTR)StartTask,             //PRIVATE Should not be jumped to, just a holder for the address
    (APTR)EndTask,               //PRIVATE

    (APTR) -1
};

/********************************************************************************************
*
*	Reading and handling of environment variables
*
*********************************************************************************************/

ULONG doENV(struct InternalConsts* myConsts, UBYTE* envstring)
{
    LONG res;
    ULONG buffer;
    struct DosLibrary *DOSBase = myConsts->ic_DOSBase;

    res = GetVar((CONST_STRPTR)envstring, (STRPTR)&buffer, sizeof(ULONG), GVF_GLOBAL_ONLY);

    if ((res < 0) || (res > 1))
    {
        buffer = 0;
    }
    else
    {
        buffer = (buffer >> 24) & 0x7;
    }
    return buffer;
}

void getENVs(struct InternalConsts* myConsts)
{
    ULONG memExc;

    myConsts->ic_env1 = 0;
    myConsts->ic_env2 = 0;
    myConsts->ic_env3 = 0;
    myConsts->ic_env4 = 0;

    /* ONE SWITCH FOR BOTH MEMORY-ACCESS EXCEPTIONS, the user's (31 Oct 2026).
     * sonnet/EnMemExc replaces sonnet/EnAlignExc and sonnet/EnDAccessExc, and
     * the powerpc/EnAlignExc this also read until today; nothing in this
     * library reads ENV:powerpc/ any more. It fills both bytes the two used,
     * so setupppc.c still unpacks pp_EnAlignExc from env1 and pp_EnDAccessExc
     * from env2. 1 hands alignment and data access exceptions to the
     * registered handlers first, as WarpOS does (whose own switch is
     * env:powerpc/EnAlignExc, warpos/warpos/powerpc.s:6684); 0, the default,
     * lets the library emulate the access and the 68k proxy serve it first.
     * kernel.c VEC_ALIGNMENT and VEC_DATASTORAGE; FIXES.md "EnMemExc". */
    memExc = doENV(myConsts,"sonnet/EnMemExc");

    myConsts->ic_env1 |= (doENV(myConsts,"sonnet/EnEDOMem") << 24);
    myConsts->ic_env1 |= (doENV(myConsts,"sonnet/Debug") << 16);
    myConsts->ic_env1 |= (memExc << 8);
    myConsts->ic_env1 |= doENV(myConsts,"sonnet/DisL2Cache");

    myConsts->ic_env2 |= (doENV(myConsts,"sonnet/DisL2Flush") <<24);
    myConsts->ic_env2 |= (doENV(myConsts,"sonnet/EnPageSetup") << 16);
    myConsts->ic_env2 |= (memExc << 8);
    myConsts->ic_env2 |= doENV(myConsts,"sonnet/SetCMemDiv");

    myConsts->ic_env3 |= (doENV(myConsts,"sonnet/DisHunkPatch") <<24);
    myConsts->ic_env3 |= (doENV(myConsts,"sonnet/SetCPUComm") << 16);
    myConsts->ic_env3 |= (doENV(myConsts,"sonnet/EnStackPatch") << 8);
    myConsts->ic_env3 |= doENV(myConsts,"sonnet/NoZeroGuard");

    /* 31 Oct 2026: the twelve bytes above are all taken. This one reaches
     * both CPUs as LIB_FLAGPPC_RG3 in PPC_Flags, not through InitData. */
    myConsts->ic_env4 |= (doENV(myConsts,"sonnet/ReportG4asG3") << 24);
    return;
}

/*
 * ENV:sonnet/AddRadeonMem (the user, 19 Nov 2026: "add Radeon memory as PPC
 * memory when there is a voodoo and PCI K1/M1 present", "Put it behind an ENV
 * called AddRadeonMem"). Called on a FireStorm with a Voodoo as the screen and
 * a K1 or PCI M1. With the variable set to 1, the memory of the first Radeon of
 * atiList becomes memory for both CPUs, as 17.13b made the Mediator's "pcidma
 * memory" (powerpc.s:384-425). No graphics driver may use that Radeon.
 *
 * THE PATH. The PPC reaches it through BAT3 (setupppc.c: EA = the Amiga
 * address, PA = EA + OFFSET_PCIMEM, cache-inhibited) and outbound window 0,
 * which on a FireStorm carries PCI 0 to 512 MB from ic_bridgeBase +
 * OFFSET_PCIMEM (SetupKiller). prometheus.library gives a card the board's
 * base plus its PCI address (PromLib driver_2.c:1035), so the Radeon's PCI
 * address is its Amiga address minus ic_bridgeBase; it must lie in window 0's
 * 512 MB, and BAT3 holds 64, 128 or 256 MB aligned to its size.
 *
 * THE TEST, from the 68k, before the PPC starts: two data patterns at the
 * start, then a marker at every power-of-two offset from 4 bytes to half the
 * BAR, written from the highest down and offset 0 last. Memory that ends or
 * wraps at an offset gives that offset back the marker of offset 0, so the
 * first offset that does not hold its own marker is the size. (A Radeon's BAR
 * can hold its memory twice, the second half for byte swapping.) The writes
 * go out of the 68k's caches (CacheClearU) before the reads.
 *
 * Returns the Amiga address and puts the tested size in *usable, or returns
 * 0. Sets ic_startBAT and ic_sizeBAT for BAT3 (SetupKiller passes them on).
 * NO COUNTERPART in 17.13b on a FireStorm: a grep for firestorm and
 * prometheus over src_173b finds nothing.
 */
ULONG findRadeonMem(struct InternalConsts* myConsts, ULONG* usable)
{
    struct ExecBase* SysBase = myConsts->ic_SysBase;
    struct Library* PrometheusBase = (struct Library*)myConsts->ic_PciBase;
    struct PCIBoard* board = NULL;
    volatile ULONG* mem;
    ULONG addr = 0, size = 0, pciAddr, len, batSize, i;

    *usable = 0;

    if (!(doENV(myConsts, "sonnet/AddRadeonMem")))
    {
        return 0;
    }

    if (myConsts->ic_openPci)
    {
        struct Library* OpenPciBase = (struct Library*)myConsts->ic_PciBase;

        for (i = 0; atiList[i]; i++)
        {
            if (board = (struct PCIBoard*)pci_find_device(VENDOR_ATI, atiList[i], NULL))
            {
                break;
            }
        }
    }
    else
    for (i = 0; atiList[i]; i++)
    {
        if (board = Prm_FindBoardTags(NULL, PRM_Vendor, VENDOR_ATI, PRM_Device, atiList[i], TAG_DONE))
        {
            break;
        }
    }

    if (!(board))
    {
        D(("AddRadeonMem: no Radeon found\n"));
        return 0;
    }

    if (myConsts->ic_openPci)
    {
        addr = openPciAttr(myConsts, (struct pci_dev*)board, PRM_MemoryAddr0);
        size = openPciAttr(myConsts, (struct pci_dev*)board, PRM_MemorySize0);
    }
    else
    Prm_GetBoardAttrsTags(board, PRM_MemoryAddr0, (ULONG)&addr,
                                 PRM_MemorySize0, (ULONG)&size,
                                 TAG_DONE);

    D(("AddRadeonMem: Radeon memory at %08lx, BAR size %08lx\n", addr, size));

    if (size > RADEON_MAXBAT)
    {
        size = RADEON_MAXBAT;
    }

    pciAddr = addr - myConsts->ic_bridgeBase;

    if ((size < RADEON_MINBAT) || (addr & (size - 1)) || (pciAddr >= RADEON_WIN0) || ((RADEON_WIN0 - pciAddr) < size))
    {
        D(("AddRadeonMem: refused, size %08lx at PCI address %08lx\n", size, pciAddr));
        return 0;
    }

    mem = (volatile ULONG*)addr;

    mem[0] = 0x55555555;
    mem[1] = 0xAAAAAAAA;
    CacheClearU();

    if ((mem[0] != 0x55555555) || (mem[1] != 0xAAAAAAAA))
    {
        D(("AddRadeonMem: data test 1 read %08lx %08lx\n", mem[0], mem[1]));
        return 0;
    }

    mem[0] = 0xAAAAAAAA;
    mem[1] = 0x55555555;
    CacheClearU();

    if ((mem[0] != 0xAAAAAAAA) || (mem[1] != 0x55555555))
    {
        D(("AddRadeonMem: data test 2 read %08lx %08lx\n", mem[0], mem[1]));
        return 0;
    }

    for (len = (size >> 1); len >= 4; len >>= 1)
    {
        mem[len >> 2] = RADEON_MARK ^ len;
    }
    mem[0] = RADEON_MARK;
    CacheClearU();

    if (mem[0] != RADEON_MARK)
    {
        D(("AddRadeonMem: offset 0 read %08lx\n", mem[0]));
        return 0;
    }

    for (len = 4; len < size; len <<= 1)
    {
        if (mem[len >> 2] != (RADEON_MARK ^ len))
        {
            break;
        }
    }

    D(("AddRadeonMem: %08lx bytes tested good\n", len));

    if (len < RADEON_MINLEN)
    {
        return 0;
    }

    for (batSize = RADEON_MINBAT; batSize < len; batSize <<= 1)
    {
    }

    myConsts->ic_startBAT = addr;
    myConsts->ic_sizeBAT  = batSize;
    *usable = len;

    return addr;
}
/********************************************************************************************
*
*	Various support routines for PPC set-up.
*
*********************************************************************************************/

void WriteConfigLong(struct InternalConsts* myConsts, ULONG devfuncnum, UBYTE offset, ULONG value)
{
    if (myConsts->ic_openPci)
    {
        struct Library* OpenPciBase = (struct Library*)myConsts->ic_PciBase;
        pci_write_config_long(offset, value, (struct pci_dev*)devfuncnum);
    }
    else
    if (myConsts->ic_pciType == VENDOR_ELBOX)
    {
        struct PciBase* MediatorPCIBase = myConsts->ic_PciBase;
        WriteConfigurationLong(devfuncnum, offset, value);
    }
    else
    {
        struct Library* PrometheusBase = (struct Library*)myConsts->ic_PciBase;
        struct PCIBoard* board = (struct PCIBoard*)devfuncnum;
        Prm_WriteConfigLong(board, value, offset);
    }
    return;
}

void WriteConfigWord(struct InternalConsts* myConsts, ULONG devfuncnum, UBYTE offset, UWORD value)
{
    if (myConsts->ic_openPci)
    {
        struct Library* OpenPciBase = (struct Library*)myConsts->ic_PciBase;
        pci_write_config_word(offset, value, (struct pci_dev*)devfuncnum);
    }
    else
    if (myConsts->ic_pciType == VENDOR_ELBOX)
    {
        struct PciBase* MediatorPCIBase = myConsts->ic_PciBase;
        WriteConfigurationWord(devfuncnum, offset, value);
    }
    else
    {
        struct Library* PrometheusBase = (struct Library*)myConsts->ic_PciBase;
        struct PCIBoard* board = (struct PCIBoard*)devfuncnum;
        Prm_WriteConfigWord(board, value, offset);
    }
    return;
}

void WriteConfigByte(struct InternalConsts* myConsts, ULONG devfuncnum, UBYTE offset, UBYTE value)
{
    if (myConsts->ic_openPci)
    {
        struct Library* OpenPciBase = (struct Library*)myConsts->ic_PciBase;
        pci_write_config_byte(offset, value, (struct pci_dev*)devfuncnum);
    }
    else
    if (myConsts->ic_pciType == VENDOR_ELBOX)
    {
        struct PciBase* MediatorPCIBase = myConsts->ic_PciBase;
        WriteConfigurationByte(devfuncnum, offset, value);
    }
    else
    {
        struct Library* PrometheusBase = (struct Library*)myConsts->ic_PciBase;
        struct PCIBoard* board = (struct PCIBoard*)devfuncnum;
        Prm_WriteConfigByte(board, value, offset);
    }
    return;
}

ULONG ReadConfigLong(struct InternalConsts* myConsts, ULONG devfuncnum, UBYTE offset)
{
    ULONG result;
    if (myConsts->ic_openPci)
    {
        struct Library* OpenPciBase = (struct Library*)myConsts->ic_PciBase;
        result = pci_read_config_long(offset, (struct pci_dev*)devfuncnum);
    }
    else
    if (myConsts->ic_pciType == VENDOR_ELBOX)
    {
        struct PciBase* MediatorPCIBase = myConsts->ic_PciBase;
        result = ReadConfigurationLong(devfuncnum, offset);
    }
    else
    {
        struct Library* PrometheusBase = (struct Library*)myConsts->ic_PciBase;
        struct PCIBoard* board = (struct PCIBoard*)devfuncnum;
        result = Prm_ReadConfigLong(board, offset);
    }
    return result;
}

UWORD ReadConfigWord(struct InternalConsts* myConsts, ULONG devfuncnum, UBYTE offset)
{
    UWORD result;
    if (myConsts->ic_openPci)
    {
        struct Library* OpenPciBase = (struct Library*)myConsts->ic_PciBase;
        result = pci_read_config_word(offset, (struct pci_dev*)devfuncnum);
    }
    else
    if (myConsts->ic_pciType == VENDOR_ELBOX)
    {
        struct PciBase* MediatorPCIBase = myConsts->ic_PciBase;
        result = ReadConfigurationWord(devfuncnum, offset);
    }
    else
    {
        struct Library* PrometheusBase = (struct Library*)myConsts->ic_PciBase;
        struct PCIBoard* board = (struct PCIBoard*)devfuncnum;
        result = Prm_ReadConfigWord(board, offset);
    }
    return result;
}

UBYTE ReadConfigByte(struct InternalConsts* myConsts, ULONG devfuncnum, UBYTE offset)
{
    UBYTE result;
    if (myConsts->ic_openPci)
    {
        struct Library* OpenPciBase = (struct Library*)myConsts->ic_PciBase;
        result = pci_read_config_byte(offset, (struct pci_dev*)devfuncnum);
    }
    else
    if (myConsts->ic_pciType == VENDOR_ELBOX)
    {
        struct PciBase* MediatorPCIBase = myConsts->ic_PciBase;
        result = ReadConfigurationByte(devfuncnum, offset);
    }
    else
    {
        struct Library* PrometheusBase = (struct Library*)myConsts->ic_PciBase;
        struct PCIBoard* board = (struct PCIBoard*)devfuncnum;
        result = Prm_ReadConfigByte(board, offset);
    }
    return result;
}

/********************************************************************************************/

ULONG AllocPCIMem(struct InternalConsts* myConsts, ULONG ppcdevice, ULONG size, ULONG bar)
{
    ULONG result;
    if (myConsts->ic_openPci)
    {
        /*
         * PPCInit has set the window aside and openpci.library has given it
         * its address (OPENPCI FIRST, above LibInit). It is taken when it is
         * at least as large as what is asked for.
         */
        struct pci_dev* card = (struct pci_dev*)ppcdevice;
        size   = -(swap32(size));
        result = 0;
        if (openPciAttr(myConsts, card, PRM_MemorySize0 + bar) >= size)
        {
            result = openPciAttr(myConsts, card, PRM_MemoryAddr0 + bar);
        }
    }
    else
    if (myConsts->ic_pciType == VENDOR_ELBOX)
    {
        struct PciBase* MediatorPCIBase = myConsts->ic_PciBase;
        result = AllocPCIBAR(size, bar, (struct PciDevice*)ppcdevice);
    }
    else
    {
        struct Library* PrometheusBase = (struct Library*)myConsts->ic_PciBase;
        size = -(swap32(size));
        result = (ULONG)Prm_AllocPCIAddressSpace((struct PCIBoard*)ppcdevice, size, bar);
    }
    return result;
}

void FreePCIMem(struct InternalConsts* myConsts, ULONG ppcdevice, ULONG bar)
{
    if (myConsts->ic_openPci)
    {
        /* nothing to give back: PPCInit set the window aside for good */
    }
    else
    if (myConsts->ic_pciType == VENDOR_ELBOX)
    {
        struct PciBase* MediatorPCIBase = myConsts->ic_PciBase;
        FreePCIBAR(bar, (struct PciDevice*)ppcdevice);
    }
    else
    {
        struct Library* PrometheusBase = (struct Library*)myConsts->ic_PciBase;
        Prm_FreePCIAddressSpace((struct PCIBoard*)ppcdevice, bar);
    }
    return;
}

/********************************************************************************************
*
*	Various support routines for the K1/M1/2100 set-up.
*
*********************************************************************************************/

#if 0
void writememL(ULONG Base, ULONG offset, ULONG value)
{
    *((ULONG*)(Base + offset)) = value;
    return;
}

/********************************************************************************************/

volatile ULONG readmemL(ULONG Base, ULONG offset)
{
    volatile ULONG res;
    res = *((ULONG*)(Base + offset));
    return res;
}
#endif
/********************************************************************************************/

void resetKiller(struct InternalConsts* myConsts, ULONG configBase, ULONG ppcmemBase)
{
    ULONG res;

    struct ExecBase* SysBase = myConsts->ic_SysBase;

    CacheClearU();

    writememL(configBase, IMMR_RPR, KILLER_RESET);

    res = readmemL(configBase, IMMR_RCER);

    writememL(configBase, IMMR_RCR, res);

    for (res=0; res<0x10000; res++)
    {
        keepOrder();                 //the wait is the loop itself
    }

    writememL(ppcmemBase, 0x1e0, 0); //force a PCI write cycle.

    res = readmemL(configBase, IMMR_RSR);

    writememL(configBase, IMMR_RSR, res);

    return;
}

/********************************************************************************************/

/*
 * THE K1 AND THE M1s THROUGH openpci.library (23 Dec 2026, the user: "Do the M1 and K1
 * now", and "The init tool should reserve space which the powerpc.library picks up (in the
 * 68k init)"). BAR 0 is the card's register block, which openpci.library sizes itself.
 * BAR 1 is the window on the card's memory: PPCInit reserved it (64 MB for the K1 and the
 * PCI M1, 128 MB for the PCIe M1). It is on Ignore in PCI-Configuration, so its address is
 * written to the card here. Puts the register block's address in *configBase and returns
 * the window's, both as the 68k sees them; 0 after a message.
 * NO COUNTERPART in 17.13b (powerpc.s:150-226).
 */
static ULONG openPciKiller(struct InternalConsts* myConsts, ULONG card, ULONG size, ULONG* configBase)
{
    ULONG ppcmemBase;
    UWORD command;

    if (!(*configBase = openPciAttr(myConsts, (struct pci_dev*)card, PRM_MemoryAddr0)))
    {
        PrintCrtErr(myConsts, "The PPC card's registers have no PCI address.\nTake its BAR 0 off Ignore in ENVARC:PCI-Configuration");
        return 0;
    }

    if (!(ppcmemBase = AllocPCIMem(myConsts, card, size, PCIBAR_1)))
    {
        PrintCrtErr(myConsts, "No PCI memory was set aside for the PPC card.\nPPCInit must be the last line of ENVARC:PCI-Configuration");
        return 0;
    }

    WriteConfigLong(myConsts, card, PCI_OFFSET_BAR1, ppcmemBase - myConsts->ic_bridgeBase);

    command = ReadConfigWord(myConsts, card, PCI_OFFSET_COMMAND) | MEMORYSPACE_ENABLE | BUSMASTER_ENABLE;
    WriteConfigWord(myConsts, card, PCI_OFFSET_COMMAND, command);

    return ppcmemBase;
}

/********************************************************************************************
*
*	Setting up the 2100 card
*
*********************************************************************************************/

struct InitData* SetupPKiller(struct InternalConsts* myConsts, ULONG devfuncnum,
                             struct PciDevice* ppcdevice, PCIBoard* pppcdevice, ULONG initPointer)
{
    UWORD res;
    ULONG ppcmemBase, configBase, fakememBase, vgamemBase, startAddress;
    ULONG segSize, offset, memsize;
    struct InitData* killerData;

    D(("Detected e300 based PPC PCIe card\n"));

    if (myConsts->ic_pciType != VENDOR_E3B)
    {
        D(("Incorrect/non-working firmware detected\n"));
        return NULL;
    }

    struct ExecBase* SysBase = myConsts->ic_SysBase;

    devfuncnum = (ULONG)pppcdevice;
    memsize   = 0x8000000;

    struct Library* PrometheusBase = (struct Library*)myConsts->ic_PciBase;

    struct TagItem cfgTags[] =
    {
        PRM_MemoryAddr0,  (ULONG)&configBase,
        PRM_MemoryAddr1,  (ULONG)&ppcmemBase,
        TAG_DONE
    };

    if (myConsts->ic_openPci)
    {
        if (!(ppcmemBase = openPciKiller(myConsts, devfuncnum, PCIMEM_128MB, &configBase)))
        {
            return NULL;                            //it has shown why
        }
    }
    else
    Prm_GetBoardAttrsTagList(pppcdevice, (struct TagItem*)&cfgTags);

    offset       = myConsts->ic_bridgeBase;
    startAddress = offset + OFFSET_PCIMEM;
    vgamemBase   = 0; //PCI address 0 is the board's base, ic_bridgeBase

    D(("Setting up %08lx of PPC memory at %08lx\n", memsize, ppcmemBase));

    D(("Setting up PPC card config base at %08lx\n",configBase));

#ifdef DEBUG
    /*
     * THE DEBUG BUILD: the board's registers as its firmware left them.
     * IMMRBAR is where the firmware put the IMMR (the PPC side expects
     * IMMR_ADDR_DEFAULT); RCWHR holds the reset-time boot vector and
     * watchdog bits; RSR the cause of the last reset; RMR whether a
     * checkstop resets the board; SWCRR and SWCNR the watchdog now. Offsets
     * and fields from the MPC8314E's own manual, MPC8315ERM (Table 4-28,
     * Figure 4-4, Table 5-38).
     */
    dbgPexConfig = configBase;
    dbgPexMem    = ppcmemBase;

    D(("PCIe board before set-up: IMMRBAR %08lx RCWLR %08lx RCWHR %08lx RSR %08lx RMR %08lx\n",
       readmemL(configBase, IMMR_IMMRBAR), readmemL(configBase, IMMR_RCWLR),
       readmemL(configBase, IMMR_RCWHR), readmemL(configBase, IMMR_RSR),
       readmemL(configBase, IMMR_RMR)));
    D(("PCIe board watchdog before set-up: SWCRR %08lx SWCNR %08lx\n",
       readmemL(configBase, IMMR_SWCRR), readmemL(configBase, IMMR_SWCNR)));

    /*
     * DEBUG-INIT 2: BAR1 and command/status as the host's config space has
     * them (as prometheus.library returns them), then the card's address
     * windows before the library writes its own.
     */
    D(("PCIe board config space from the host: BAR1 %08lx command/status %08lx\n",
       ReadConfigLong(myConsts, (ULONG)pppcdevice, PCI_OFFSET_BAR1),
       ReadConfigLong(myConsts, (ULONG)pppcdevice, PCI_OFFSET_COMMAND)));

    dbgPexWindows(configBase, "PCIe windows before set-up");
#endif

    writememL(configBase, IMMR_PEX_EPIWTAR1, (swap32(0 | PEX_EPIWTAR_EN)));
    writememL(configBase, IMMR_PEX_BAR_SEL, (swap32(PEX_BAR_SEL_1)));
    writememL(configBase, IMMR_PEX_BAR_SIZEL, (swap32(PEX_BAR_SIZEL_128MB)));

    if (myConsts->ic_openPci)
    {
        /* BAR 1 again, now its size is set: before that a bit of its address may have been
         * masked (MPC8315ERM Table 14-90) */
        WriteConfigLong(myConsts, devfuncnum, PCI_OFFSET_BAR1, ppcmemBase - offset);
    }

    writememL(configBase, IMMR_PCIEXP1LAWAR, (LAWAR_EN | LAWAR_256MB));
    writememL(configBase, IMMR_PCIEXP1LAWBAR, startAddress);

    D(("Setting up VGA PCIe window at %08lx located from %08lx\n",startAddress, vgamemBase));

    writememL(configBase, IMMR_PEX_OWAR0, (swap32(PEX_OWAR_SIZE_256MB | PEX_OWAR_TYPE_MEM | PEX_OWAR_EN)));
    writememL(configBase, IMMR_PEX_OWBAR0, (swap32(startAddress)));
    writememL(configBase, IMMR_PEX_OWTARL0, (swap32(vgamemBase)));
    writememL(configBase, IMMR_PEX_OWTARH0, 0); //high address for 64 bit addressing. Unused here

#ifdef DEBUG
    dbgPexWindows(configBase, "PCIe windows after set-up");

    /*
     * THE DEBUG BUILD: the board's RAM before the library writes any of it,
     * through the inbound window just set. Code at 0x100 (system reset) and
     * 0x900 (decrementer) means the firmware runs with its exception
     * vectors in RAM at 0, which the jump written at VEC_DECREMENTER needs.
     */
    D(("PCIe board RAM before set-up: 0x0 %08lx 0x100 %08lx 0x104 %08lx 0x900 %08lx 0x904 %08lx\n",
       readmemL(ppcmemBase, 0), readmemL(ppcmemBase, VEC_SYSTEMRESET),
       readmemL(ppcmemBase, VEC_SYSTEMRESET + 4), readmemL(ppcmemBase, VEC_DECREMENTER),
       readmemL(ppcmemBase, VEC_DECREMENTER + 4)));
    D(("PCIe board RAM before set-up: 0xf0 %08lx 0x100000 %08lx 0x100004 %08lx\n",
       readmemL(ppcmemBase, 0xf0), readmemL(ppcmemBase, 0x100000),
       readmemL(ppcmemBase, 0x100004)));

    /*
     * DEBUG-INIT 2: is the card's own software changing its RAM? One long
     * every 4 KB over the 128 MB, in 128 groups of 1 MB, summed twice half a
     * second apart. The library has written none of it yet.
     */
    {
        struct DosLibrary* DOSBase = myConsts->ic_DOSBase;
        ULONG dbgSum[128];
        ULONG dbgGroup, dbgN, dbgVal;
        ULONG dbgChanged = 0, dbgFirst = 0xffffffff;

        for (dbgGroup = 0; dbgGroup < 128; dbgGroup++)
        {
            dbgVal = 0;
            for (dbgN = 0; dbgN < 256; dbgN++)
            {
                dbgVal = ((dbgVal << 1) | (dbgVal >> 31)) ^ readmemL(ppcmemBase, ((dbgGroup << 8) + dbgN) << 12);
            }
            dbgSum[dbgGroup] = dbgVal;
        }

        Delay(TICKS_PER_SECOND / 2);

        for (dbgGroup = 0; dbgGroup < 128; dbgGroup++)
        {
            dbgVal = 0;
            for (dbgN = 0; dbgN < 256; dbgN++)
            {
                dbgVal = ((dbgVal << 1) | (dbgVal >> 31)) ^ readmemL(ppcmemBase, ((dbgGroup << 8) + dbgN) << 12);
            }
            if (dbgVal != dbgSum[dbgGroup])
            {
                if (!(dbgChanged))
                {
                    dbgFirst = dbgGroup << 20;
                }
                dbgChanged++;
            }
        }

        D(("Card RAM, one long per 4 KB over 128 MB: %ld of 128 1 MB groups changed in half a second (first at %08lx), t=%ld\n",
           dbgChanged, dbgFirst, dbgTicks(myConsts)));
    }
#endif

    writememL(ppcmemBase, 0xf0, 0);
    writememL(ppcmemBase, 0xf0, KILLER_RESET);

    D(("Memory write check PCIe card "));

    if (!(readmemL(ppcmemBase, 0xf0)))
    {
        D(("failed\n"));
        return NULL;
    }

    D(("passed\n"));

    //Disabling most of the external interrupts to the e300 core
    writememL(configBase, IMMR_PEX_OMBCR, 0);
    writememL(configBase, IMMR_SIMSR_H, SIMSR_H_PEX1CNT | SIMSR_H_DMAC | SIMSR_H_I2C);

    //Inject code
    writememL(ppcmemBase, VEC_DECREMENTER - 12, 0x3c000010);
    writememL(ppcmemBase, VEC_DECREMENTER - 8,  0x7c0803a6);
    writememL(ppcmemBase, VEC_DECREMENTER - 4,  0x4e800020);

    killerData = ((struct InitData*)(ppcmemBase + 0x100000));

    segSize = *((ULONG*)(initPointer - 4));
    CopyMemQuick((APTR)(initPointer+4), (APTR)(killerData), segSize);

    killerData->id_Status        = 0xabcdabcd;
    killerData->id_MemBase       = ppcmemBase;
    killerData->id_MemSize       = memsize;
    killerData->id_GfxMemBase    = myConsts->ic_gfxMem;
    killerData->id_GfxMemSize    = myConsts->ic_gfxSize;
    killerData->id_GfxType       = myConsts->ic_gfxType;
    killerData->id_GfxSubType    = myConsts->ic_gfxSubType;
    killerData->id_GfxConfigBase = myConsts->ic_gfxConfig;
    killerData->id_Gfx2ConfigBase = myConsts->ic_gfx2Config;
    killerData->id_Environment1  = myConsts->ic_env1;
    killerData->id_Environment2  = myConsts->ic_env2;
    killerData->id_Environment3  = myConsts->ic_env3;
    killerData->id_DeviceID      = myConsts->ic_deviceID;
    killerData->id_ConfigBase    = configBase;
    killerData->id_StartBat      = myConsts->ic_startBAT;
    killerData->id_SizeBat       = myConsts->ic_sizeBAT;

    D(("Data copy to PCIe card check "));

    if (killerData->id_Status != 0xabcdabcd)
    {
        D(("failed\n"));
        return NULL;
    }

    D(("passed\n"));

    writememL(ppcmemBase, VEC_DECREMENTER, OPCODE_BBRANCH - 12);

    /*
     * THE PCIe M1 ENTRY (proven 6 Nov 2026). The card runs its own Linux from
     * flash, and the e300 instruction cache is not snooped, so the patched
     * decrementer vector at 0x900 is never re-fetched -- the core keeps
     * running Linux's cached handler and the jump there never fires. So also
     * patch the external-interrupt vector 0x500 to the same stub at 0x8f4
     * (-> 0x100000) and raise the PCIe inbound mailbox (the library's own
     * run-time signal, support68k.c; these PEX registers are little-endian,
     * hence swap32), so the core takes an external interrupt into the setup
     * code. NO WarpOS counterpart (warp.p:3455-3459 switches no MMU); 17.13b
     * has no MPC8314E path.
     */
    writememL(ppcmemBase, VEC_EXTERNAL, OPCODE_FBRANCH + (VEC_DECREMENTER - 12) - VEC_EXTERNAL);
    writememL(configBase, IMMR_PEX_CSMIER, swap32(PEX_CSMIER_IMBIE));
    writememL(configBase, IMMR_PEX_IMBDR, KILLER_RESET);
    writememL(configBase, IMMR_PEX_IMBCR, swap32(PEX_IMBCR_READY));

#ifdef DEBUG
    D(("Setup code: %08lx bytes copied to %08lx\n", segSize, (ULONG)killerData));
    D(("Jump written: 0x8f4 %08lx %08lx %08lx 0x900 %08lx; 0x100000 %08lx %08lx\n",
       readmemL(ppcmemBase, VEC_DECREMENTER - 12), readmemL(ppcmemBase, VEC_DECREMENTER - 8),
       readmemL(ppcmemBase, VEC_DECREMENTER - 4), readmemL(ppcmemBase, VEC_DECREMENTER),
       readmemL(ppcmemBase, 0x100000), readmemL(ppcmemBase, 0x100004)));
    D(("Entered setup through 0x500 and poked the mailbox, t=%ld\n", dbgTicks(myConsts)));

    {
        struct DosLibrary* DOSBase = myConsts->ic_DOSBase;
        ULONG dbgProbe, dbgStatus, dbgLast = 0xabcdabcd;

        for (dbgProbe = 0; dbgProbe < 200; dbgProbe++)
        {
            dbgStatus = readmemL(ppcmemBase, 0x100004);

            if (dbgStatus != dbgLast)
            {
                D(("Status -> %08lx, probe %ld, t=%ld\n", dbgStatus, dbgProbe, dbgTicks(myConsts)));
                dbgLast = dbgStatus;

                if (dbgStatus == ERR_PPCOK)
                {
                    break;
                }
            }

            Delay(1);
        }
    }
#endif

    return killerData;

}

/********************************************************************************************
*
*	Setting up the K1/M1 card
*
*********************************************************************************************/

struct InitData* SetupKiller(struct InternalConsts* myConsts, ULONG devfuncnum,
                             struct PciDevice* ppcdevice, PCIBoard* pppcdevice, ULONG initPointer)
{
    UWORD res;
    ULONG ppcmemBase, ppcmBx, configBase, fakememBase, vgamemBase, startAddress;
    ULONG segSize, offset, memsize, barsize, piwarsize;
    struct InitData* killerData;

    D(("Detected e300 based PPC PCI card\n"));

    if (myConsts->ic_pciType == VENDOR_E3B)
    {
        devfuncnum = (ULONG)pppcdevice;
    }

    struct PciBase* MediatorPCIBase = myConsts->ic_PciBase;
    struct ExecBase* SysBase = myConsts->ic_SysBase;

    memsize   = 0x4000000;
    piwarsize = PIWAR_IWS_64MB;
    barsize   = PCIMEM_64MB;

    res = (ReadConfigWord(myConsts, devfuncnum, PCI_OFFSET_COMMAND)
          | BUSMASTER_ENABLE);

    WriteConfigWord(myConsts, devfuncnum, PCI_OFFSET_COMMAND, res);

    if (myConsts->ic_openPci)
    {
        if (!(ppcmemBase = openPciKiller(myConsts, devfuncnum, barsize, &configBase)))
        {
            return FALSE;                           //it has shown why
        }

        /* the 512 MB of PCI space that hold the card's own window: on either board all of it */
        offset       = myConsts->ic_bridgeBase;
        ppcmBx       = ppcmemBase - offset;
        vgamemBase   = ppcmBx & 0xE0000000;
        startAddress = offset + vgamemBase + OFFSET_PCIMEM;
    }
    else
    if (myConsts->ic_pciType == VENDOR_ELBOX)
    {
        if (!(ppcmemBase = AllocPCIBAR(barsize, PCIBAR_1, ppcdevice)))
        {
            PrintCrtErr(myConsts, "Could not allocate sufficient PCI memory");
            return FALSE;
        }

        /*
         * THE WHOLE MEDIATOR WINDOW (23 Dec 2026, the user: "the mediator only has
         * 512MB of space. so everything is in that 512mb window", then "go, mediator
         * windows"). Window 0 and its local access window took the primary card's
         * address (17.15), so PCILAWBAR1 was not aligned to the window's 512 MB
         * unless that card sat at the start of the Mediator window (MPC8349EA RM
         * Table 5-11, PDF 204: "should be aligned to the window size"). POBAR0 and
         * POTAR0 are used by their top 3 bits only (POCMR0's mask, Table 11-4, PDF
         * 543): for them it is the same 512 MB as before. Now both start at
         * pb_MemAddress, as SetupHarrier's outbound window behind a Mediator. Not
         * run on a K1 or a PCI M1 yet. A memory BAR's Amiga address is its
         * PCI address there (mediatorpci.h:62-63), so the window is local
         * pb_MemAddress + OFFSET_PCIMEM -> PCI pb_MemAddress. 17.13b: its local
         * access window MATCHES (pcibase_MemWindow + 0x60000000, powerpc.s:1292-1310);
         * its outbound windows were the card's memory and window 2 for an ATI's
         * register block (:1326-1350), which this one window covers: DIVERGES in shape.
         */
        configBase   = ppcdevice->pd_ABaseAddress0;
        ppcmBx       = ppcmemBase;
        startAddress = MediatorPCIBase->pb_MemAddress + OFFSET_PCIMEM;
        offset       = 0;
        vgamemBase   = MediatorPCIBase->pb_MemAddress;
    }
    else
    {
        struct Library* PrometheusBase = (struct Library*)myConsts->ic_PciBase;

        struct TagItem cfgTags[] =
        {
            PRM_MemoryAddr0,  (ULONG)&configBase,
            PRM_MemoryAddr1,  (ULONG)&ppcmemBase,
            TAG_DONE
        };

        Prm_GetBoardAttrsTagList(pppcdevice, (struct TagItem*)&cfgTags);

        offset       = myConsts->ic_bridgeBase;
        startAddress = offset + OFFSET_PCIMEM;
        ppcmBx       = ppcmemBase - offset;
        vgamemBase   = 0; //PCI address 0 is the board's base, ic_bridgeBase
    }

    D(("Setting up %08lx of PPC memory at %08lx\n", memsize, ppcmemBase));

    D(("Setting up PPC card config base at %08lx\n",configBase));

    writememL(configBase, IMMR_PIBAR0, (ppcmBx >> 12));
    writememL(configBase, IMMR_PITAR0, 0);
    writememL(configBase, IMMR_PIWAR0, piwarsize|PIWAR_EN|PIWAR_PF|PIWAR_RTT_SNOOP|PIWAR_WTT_SNOOP);
    writememL(configBase, IMMR_POCMR0, 0);
    writememL(configBase, IMMR_POCMR1, 0);
    writememL(configBase, IMMR_POCMR2, 0);
    writememL(configBase, IMMR_POCMR3, 0);
    writememL(configBase, IMMR_POCMR4, 0);
    writememL(configBase, IMMR_POCMR5, 0);
    writememL(configBase, IMMR_PCILAWAR1, (LAWAR_EN|LAWAR_512MB));
    writememL(configBase, IMMR_PCILAWBAR1, startAddress);

    D(("Setting up VGA PCI window at %08lx located from %08lx\n",startAddress, vgamemBase));

    writememL(configBase, IMMR_POBAR0, (startAddress >> 12));
    writememL(configBase, IMMR_POTAR0, (vgamemBase >> 12));
    writememL(configBase, IMMR_POCMR0, POCMR_EN|POCMR_CM_512MB);

    /*
     * NO WINDOW 1 (23 Dec 2026, "go, mediator windows"). It carried the second
     * card's memory, the Mediator's "pcidma memory" (ic_startBAT, ic_sizeBAT;
     * BAT3 on the PPC side, setupppc.c), as 17.13b's DoSecWin
     * (powerpc.s:1352-1374), from 1 Nov 2026 (FIXES.md "#3: RESTORE 17.13b's
     * MAPPING"). Window 0 covers the 512 MB of the Mediator window, and on a
     * FireStorm PCI 0 to 512 MB from the board's base, so that memory lies in
     * window 0 on both bridges: window 1 overlapped it, and outbound source
     * windows must not overlap (MPC8349EA RM p. 546, PDF 546). Window 1 stays
     * switched off (POCMR1 = 0 above), as it already did on a FireStorm. 17.13b:
     * DIVERGES (one window where it opened two).
     */

    /*
     * TSEC1 DISARMED BEFORE THE KERNEL STARTS (17.17, for killernic.device). IMASK is the
     * driver's to set, after its INT2 server is in the chain: a TSEC left armed by a driver
     * before a warm reset would otherwise have the new kernel ring the doorbell with no server
     * to clear it. A doorbell bit left set is cleared as well (a 1 from PCI clears it, MPC8349EA
     * RM Table 12-7, p. 554). NO COUNTERPART in 17.13b (below, at SIMSR_H).
     */
    writememL(configBase, IMMR_TSEC1_IMASK, 0);
    writememL(configBase, IMMR_ODR, IMMR_ODR_TSEC1_68K);

    writememL(ppcmemBase, VEC_SYSTEMRESET - 4, OPCODE_FBRANCH);
    writememL(ppcmemBase, VEC_SYSTEMRESET, OPCODE_BBRANCH - 4);

    resetKiller(myConsts, configBase, ppcmemBase);

    fakememBase = ppcmemBase + OFFSET_ZEROPAGE;
    killerData = ((struct InitData*)(fakememBase + OFFSET_KERNEL));

    segSize = *((ULONG*)(initPointer - 4));

    CopyMemQuick((APTR)(initPointer+4), (APTR)(killerData), segSize);

    killerData->id_Status        = 0xabcdabcd;
    killerData->id_MemBase       = ppcmemBase;
    killerData->id_MemSize       = memsize;
    killerData->id_GfxMemBase    = myConsts->ic_gfxMem;
    killerData->id_GfxMemSize    = myConsts->ic_gfxSize;
    killerData->id_GfxType       = myConsts->ic_gfxType;
    killerData->id_GfxSubType    = myConsts->ic_gfxSubType;
    killerData->id_GfxConfigBase = myConsts->ic_gfxConfig;
    killerData->id_Gfx2ConfigBase = myConsts->ic_gfx2Config;
    killerData->id_Environment1  = myConsts->ic_env1;
    killerData->id_Environment2  = myConsts->ic_env2;
    killerData->id_Environment3  = myConsts->ic_env3;
    killerData->id_DeviceID      = myConsts->ic_deviceID;
    killerData->id_ConfigBase    = configBase;
    killerData->id_StartBat      = myConsts->ic_startBAT;
    killerData->id_SizeBat       = myConsts->ic_sizeBAT;
    /*
     * ENV:sonnet/AddRadeonMem: on a FireStorm, BAT3's instruction side cached
     * (setupppc.c, id_BatICache). The Mediator's "pcidma memory" keeps 17.13b's
     * cache-inhibited IBAT3. The other set-ups leave the 0 of the copied
     * segment (setupppc.s, #BatICache).
     */
    killerData->id_BatICache     = ((myConsts->ic_sizeBAT) && (myConsts->ic_pciType == VENDOR_E3B));

    writememL(ppcmemBase, VEC_SYSTEMRESET, OPCODE_FBRANCH + OFFSET_ZEROPAGE + OFFSET_KERNEL - VEC_SYSTEMRESET);

    resetKiller(myConsts, configBase, ppcmemBase);

    /*
     * TSEC1'S INTERRUPTS TO THE CORE (17.17, 18 Nov 2026, the user: "go, interrupts"). With
     * the core enabled they can reach the core alone (MPC8349EA RM 8.3.1, p. 330); the kernel's
     * MPC8343E arm passes each one to the 68k through the outbound doorbell (kernel.c), for
     * killernic.device's INT2 server. A TSEC whose IMASK is 0 raises none (p. 757), so this
     * changes nothing until a driver arms it. 17.13b unmasks the message unit alone
     * (powerpc.s:1412) and has no TSEC code: a search of src_173b's .s, .p and .i files for
     * TSEC, IEVENT, IMASK, ODR and SIMSR finds that line and its two defines
     * (68kdefines.i:204-205). NO COUNTERPART.
     */
    writememL(configBase, IMMR_SIMSR_H, SIMSR_H_TSEC1);
    writememL(configBase, IMMR_SIMSR_L, SIMSR_L_MU);

    return killerData;
}


/********************************************************************************************
*
*   The PPC memory of a Harrier card -- REVIEW-LIB.md L5, the user's rule of 11 Nov 2026.
*
*   There are two sizes. The PPC memory is the RAM on the card: 64, 128, 256 or 512 MB. The
*   PCI memory is the part of it the Amiga can reach, through pieces of PCI space of 64, 128
*   and 256 MB that pci.library hands out; it can be smaller than the RAM, because that space
*   is shared with the graphics card. The controller's setting (SDBAA, SIZE) has to say the
*   RAM's real size, whatever the PCI memory is: a setting larger than the RAM makes the upper
*   part of the bank a mirror of the lower part, and the setting keeps its value through a
*   warm reset (Harrier programmer's guide, SDBA, p. 3-30: power-up reset alone changes SIZE).
*   The library therefore measures the RAM, as far as the PCI memory reaches, and maps the
*   largest PCI memory the measurement proves:
*
*       PPC memory   PCI memory, in the order tried
*       512 MB       256+128, 256+64, 256, 192 (128+64), 128, 64
*       256 MB       256, 192, 128, 64
*       128 MB       128, 64
*        64 MB       64
*
*   Through openpci.library PPCInit chooses the pieces instead, up to three of them, and
*   openpci.library the places (harrierReserved).
*
*   Before this, a bank that announced its size was mapped in that order without a test, 64 MB
*   was not known at all, and a bank that announced nothing was tested only when it got 256 MB
*   (17.15's code, which dropped 17.13b's ENV Harrier256MB and its wrap test of every size
*   but 16M8, powerpc.s:1183-1202). A 128 MB board that got 192 MB of PCI memory was left
*   with its top 64 MB mirroring its bottom 64 MB, page table and library base included.
*
*********************************************************************************************/

/*
 * Table 3-14 of the programmer's guide (PDF 205): the codes of SDBA's SIZE field. A code names a bank's
 * size and the width of its chips: 4, 8 or 16 bits. The library supports banks of 64 to 512 MB. Code 15
 * (256M4) is a 128 MB bank here, as it has been since 17.15 (the source calls it debugdebug); the codes
 * for 32 MB and for 1 GB or more are not supported.
 */
static ULONG harrierBankMB(ULONG code)
{
    switch (code)
    {
        case 2:
        case 3:
        {
            return 64;
        }
        case 4:
        case 5:
        case 6:
        case 15:
        {
            return 128;
        }
        case 7:
        case 8:
        case 9:
        {
            return 256;
        }
        case 10:
        case 11:
        case 12:
        {
            return 512;
        }
    }
    return 0;
}

static ULONG harrierBankWidth(ULONG code)
{
    switch (code)
    {
        case 4:
        case 7:
        case 10:
        case 15:
        {
            return 4;
        }
        case 2:
        case 5:
        case 8:
        case 11:
        {
            return 8;
        }
        case 3:
        case 6:
        case 9:
        case 12:
        {
            return 16;
        }
    }
    return 0;
}

/* the code for a bank of mb MB in chips of this width, 0 when Table 3-14 has none */
static ULONG harrierBankCode(ULONG mb, ULONG width)
{
    ULONG code;

    for (code = 2; code <= 12; code++)
    {
        if ((harrierBankMB(code) == mb) && (harrierBankWidth(code) == width))
        {
            return code;
        }
    }
    return 0;
}

static ULONG harrierPciCode(ULONG size)
{
    switch (size)
    {
        case 0x10000000:
        {
            return PCIMEM_256MB;
        }
        case 0x8000000:
        {
            return PCIMEM_128MB;
        }
    }
    return PCIMEM_64MB;
}

/* A piece of PCI memory for the RAM. The pieces of a layout follow each other without a gap, the lowest first. */
struct HarrierPiece
{
    ULONG hp_Base;
    ULONG hp_Size;
};

#define HARRIER_PIECES  3               /* inbound windows 1 to 3; window 0 has the registers */
#define HARRIER_SMALL   0x4000000       /* 64 MB, the smallest piece */
#define HARRIER_LARGE   0x10000000      /* 256 MB, the largest one */

/*
 * THE SAME THROUGH openpci.library (24 Dec 2026, the user: "go, three windows"). PPCInit reserved the pieces, in
 * BAR 2, BAR 4 and BAR 5, and openpci.library placed them, in any order. Taken is what follows each other without
 * a gap and gives the most memory, bank bytes at the most; with the same size the layout of fewer pieces.
 *
 * On a FireStorm openpci.library hands out PCI addresses below 0x1FC00000 only (40.16, its code at 0x18cc), so a
 * piece of 256 MB goes to PCI address 0 and nothing can go below it. Beside a 128 MB Radeon a 512 MB card got 256 MB
 * there (the user, 24 Dec 2026), and gets 320 MB in pieces of 128, 128 and 64 MB. prometheus.library lets a piece
 * reach the end of the 512 MB (PromLib, driver_2.c:2863-2869).
 *
 * BAR 5 is no register of the Harrier (programmer's guide, 3-22): it only keeps the addresses free.
 * NO COUNTERPART in 17.13b, which has one window for the RAM (powerpc.s:1001-1084).
 */
static ULONG harrierReserved(struct InternalConsts* myConsts, struct pci_dev* card, ULONG bank,
                             struct HarrierPiece* piece, ULONG* pieces)
{
    struct HarrierPiece found[HARRIER_PIECES];
    ULONG bars[HARRIER_PIECES];
    ULONG base, size, total, n, i, first;
    ULONG count = 0;
    ULONG best  = 0;
    ULONG start = 0;

    bars[0] = PCIBAR_2;
    bars[1] = PCIBAR_4;
    bars[2] = PCIBAR_5;

    for (n = 0; n < HARRIER_PIECES; n++)
    {
        size = openPciAttr(myConsts, card, PRM_MemorySize0 + bars[n]);
        base = openPciAttr(myConsts, card, PRM_MemoryAddr0 + bars[n]);

        if ((!(base)) || (size < HARRIER_SMALL))
        {
            continue;
        }

        for (i = count; (i > 0) && (found[i - 1].hp_Base > base); i--)
        {
            found[i] = found[i - 1];
        }
        found[i].hp_Base = base;
        found[i].hp_Size = size;
        count++;
    }

    *pieces = 0;

    for (first = 0; first < count; first++)
    {
        total = 0;

        for (n = first; (n < count) && (total < bank); n++)
        {
            if ((n > first) && (found[n].hp_Base != found[n - 1].hp_Base + found[n - 1].hp_Size))
            {
                break;
            }

            /* a piece that is larger than the rest of the RAM is used in part, and is the last one */
            size = found[n].hp_Size;
            while ((size > HARRIER_LARGE) || (total + size > bank))
            {
                size >>= 1;
            }
            if (size < HARRIER_SMALL)
            {
                break;
            }
            total += size;

            if (size < found[n].hp_Size)
            {
                n++;
                break;
            }
        }

        if ((total > best) || ((total) && (total == best) && (n - first <= *pieces)))
        {
            best    = total;
            start   = first;
            *pieces = n - first;
        }
    }

    for (n = 0, total = best; n < *pieces; n++)
    {
        piece[n] = found[start + n];
        if (piece[n].hp_Size > total)
        {
            piece[n].hp_Size = total;
        }
        total -= piece[n].hp_Size;
    }

    return best;
}

/*
 * The PCI memory for a PPC memory of bank bytes: the largest layout pci.library gives, in the order of the
 * table above. A main piece is taken for BAR 2; a second piece, for BAR 4, is kept only when it ends where
 * the main piece begins. Returns the layout's size (0 when not even 64 MB can be had), its pieces from the
 * lowest PCI address up, and in *pieces how many they are.
 */
static ULONG harrierPciMemory(struct InternalConsts* myConsts, ULONG ppcdevice, ULONG bank,
                              struct HarrierPiece* piece, ULONG* pieces)
{
    ULONG mainSize, extraSize, mainBase, extraBase;

    if (myConsts->ic_openPci)
    {
        return harrierReserved(myConsts, (struct pci_dev*)ppcdevice, bank, piece, pieces);
    }

    for (mainSize = 0x10000000; mainSize >= 0x4000000; mainSize >>= 1)
    {
        if (mainSize > bank)
        {
            continue;
        }
        if (!(mainBase = AllocPCIMem(myConsts, ppcdevice, harrierPciCode(mainSize), PCIBAR_2)))
        {
            continue;
        }
        for (extraSize = (mainSize >> 1); extraSize >= 0x4000000; extraSize >>= 1)
        {
            if ((mainSize + extraSize) > bank)
            {
                continue;
            }
            if (extraBase = AllocPCIMem(myConsts, ppcdevice, harrierPciCode(extraSize), PCIBAR_4))
            {
                if ((extraBase + extraSize) == mainBase)
                {
                    piece[0].hp_Base = extraBase;
                    piece[0].hp_Size = extraSize;
                    piece[1].hp_Base = mainBase;
                    piece[1].hp_Size = mainSize;
                    *pieces = 2;
                    return (mainSize + extraSize);
                }
                FreePCIMem(myConsts, ppcdevice, PCIBAR_4);
            }
        }
        piece[0].hp_Base = mainBase;
        piece[0].hp_Size = mainSize;
        *pieces = 1;
        return mainSize;
    }
    return 0;
}

/*
 * The inbound windows for a layout: one for each piece, from window 1 up, on the RAM from its first byte.
 * windowsWere says how many an earlier layout had on, 0 for the first one; the ones that are left over are
 * switched off.
 *
 * THE ORDER: 4 KB, the address, the size. A base address's writable bits follow the size in force (Harrier
 * programmer's guide, Table 3-24, PDF 238). Under 256 MB bit 27 is fixed at zero, so 0x08000000 written first
 * became address 0, and the 128 MB window then lay on top of a Voodoo at PCI address 0: a frozen Amiga on a cold
 * boot of a 128 MB card (18 Nov 2026). At 4 KB every bit can be written. 17.13b maps its one window once, and
 * stops with an error instead of moving it (powerpc.s:1183-1202).
 *
 * THE CARD ANSWERS TO NO PCI ADDRESS MEANWHILE. An address can only be written to a window that is on (3-64), so
 * every window lies at PCI address 0 until it has its own, and on a FireStorm a graphics card can be there. PPCInit
 * sets its temporary windows the same way. DIVERGES from 17.13b and 17.15, which leave the memory space on.
 */
static void harrierWindows(struct InternalConsts* myConsts, ULONG devfuncnum, ULONG offset,
                           struct HarrierPiece* piece, ULONG pieces, ULONG windowsWere)
{
    ULONG n, resl, size;
    ULONG ram     = PPC_RAM_BASE;
    UWORD command = ReadConfigWord(myConsts, devfuncnum, PCI_OFFSET_COMMAND);

    WriteConfigWord(myConsts, devfuncnum, PCI_OFFSET_COMMAND, command & ~MEMORYSPACE_ENABLE);

    for (n = 0; n < pieces; n++)
    {
        size = PCFS_ITSZ_64MB;
        if (piece[n].hp_Size == 0x10000000)
        {
            size = PCFS_ITSZ_256MB;
        }
        else if (piece[n].hp_Size == 0x8000000)
        {
            size = PCFS_ITSZ_128MB;
        }

        WriteConfigLong(myConsts, devfuncnum, PCFS_ITOFSZ1 + 8 * n, PCFS_ITSZ_4K);
        resl = ReadConfigLong(myConsts, devfuncnum, PCFS_ITAT1 + 8 * n);
        WriteConfigLong(myConsts, devfuncnum, PCFS_ITAT1 + 8 * n, resl | (PCFS_ITAT_GBL | PCFS_ITAT_ENA
                       | PCFS_ITAT_WPE | PCFS_ITAT_RAE));
        WriteConfigLong(myConsts, devfuncnum, PCFS_ITBAR1 + 4 * n, (piece[n].hp_Base - offset));
        WriteConfigLong(myConsts, devfuncnum, PCFS_ITOFSZ1 + 8 * n, (ram | size));

        ram += piece[n].hp_Size;
    }

    for (; n < windowsWere; n++)
    {
        resl = ReadConfigLong(myConsts, devfuncnum, PCFS_ITAT1 + 8 * n);
        WriteConfigLong(myConsts, devfuncnum, PCFS_ITAT1 + 8 * n, (resl & ~PCFS_ITAT_ENA));
    }

    WriteConfigWord(myConsts, devfuncnum, PCI_OFFSET_COMMAND, command | MEMORYSPACE_ENABLE);
}

/*
 * THE MIRROR TEST. A bank set larger than its RAM answers every address from the RAM's size up with the RAM
 * again, so a word written b bytes up lands on the first word when b is a multiple of the RAM's size. The first
 * word gets a value of its own and then a different marker goes to each of 64, 128 and 256 MB that the PCI
 * memory reaches (below size); the caches are cleared, and every place is read back. A place that reads the same
 * as the first word is a mirror of it, and the smallest such offset is the RAM's size. Returns that offset, or 0
 * when none of them repeats the first word -- also when the first word reads as something that was not written,
 * which proves nothing. The markers differ with the size so that a word left by an earlier pass cannot pass for
 * this one, and the caches are cleared because the 68k may keep the region in its data cache.
 */
static ULONG harrierMirror(struct InternalConsts* myConsts, ULONG base, ULONG size)
{
    struct ExecBase* SysBase = myConsts->ic_SysBase;
    ULONG key = SUPERKEY ^ size;
    ULONG first, tag, b;

    writememL(base, 0, ~key);

    for (b = 0x4000000; b < size; b <<= 1)
    {
        writememL(base, b, key ^ (b >> 20));
    }

    CacheClearU();

    first = readmemL(base, 0);
    tag   = first ^ key;

    if ((tag != 0x40) && (tag != 0x80) && (tag != 0x100))
    {
        return 0;
    }

    for (b = 0x4000000; b < size; b <<= 1)
    {
        if (readmemL(base, b) == first)
        {
            return b;
        }
    }
    return 0;
}

/*
 * A HARRIER THROUGH openpci.library (24 Dec 2026, the user: "yes, do the Harrier now", and
 * "so ppcinit reserves and powerpc.library takes those addresses and reservations"). PPCInit
 * reserved them: BAR 0 (4 KB) for the message registers, BAR 1 (4 KB) for the Harrier's own
 * registers, BAR 3 (256 KB) for its interrupt controller, and BAR 2 and, when they help, BAR 4 and
 * BAR 5 for the RAM, which it measured first (harrierReserved).
 * The bus master bit is set here, because openpci.library switches on memory and I/O and
 * nothing else (40.16, its code at 0x2ec2).
 * NO COUNTERPART in 17.13b (powerpc.s:150-226).
 */
static ULONG openPciHarrier(struct InternalConsts* myConsts, ULONG card, ULONG* pmepBase, ULONG* configBase,
                            ULONG* mpicBase)
{
    UWORD command;

    *pmepBase   = AllocPCIMem(myConsts, card, PCIMEM_4K, PCIBAR_0);
    *configBase = AllocPCIMem(myConsts, card, PCIMEM_4K, PCIBAR_1);
    *mpicBase   = AllocPCIMem(myConsts, card, PCIMEM_256KB, PCIBAR_3);

    if ((!(*pmepBase)) || (!(*configBase)) || (!(*mpicBase)) ||
        (!(AllocPCIMem(myConsts, card, PCIMEM_64MB, PCIBAR_2))))
    {
        PrintCrtErr(myConsts, "No PCI memory was set aside for the PPC card.\nPPCInit must be the last line of ENVARC:PCI-Configuration");
        return FALSE;
    }

    command = ReadConfigWord(myConsts, card, PCI_OFFSET_COMMAND) | MEMORYSPACE_ENABLE | BUSMASTER_ENABLE;
    WriteConfigWord(myConsts, card, PCI_OFFSET_COMMAND, command);

    return TRUE;
}

/********************************************************************************************
*
*   Setting up cards based on the Harrier chipset (PowerPlus III).
*
*********************************************************************************************/

struct InitData* SetupHarrier(struct InternalConsts* myConsts, ULONG devfuncnum,
                              struct PciDevice* ppcdevice, PCIBoard* pppcdevice, ULONG initPointer)
{
    ULONG pmepBase, configBase, ppcmemBase, mpicBase, fakememBase, offset;
    struct InitData* harrierData;
    struct Library* PrometheusBase;
    struct PciBase* MediatorPCIBase;

    D(("Detected Harrier based PPC PCI card\n"));

    struct ExecBase* SysBase = myConsts->ic_SysBase;

    if (myConsts->ic_openPci)
    {
        offset = myConsts->ic_bridgeBase;

        if (!(openPciHarrier(myConsts, devfuncnum, &pmepBase, &configBase, &mpicBase)))
        {
            return FALSE;
        }
    }
    else
    if (myConsts->ic_pciType == VENDOR_E3B)
    {
        devfuncnum = (ULONG)pppcdevice;
        ppcdevice = (struct PciDevice*)pppcdevice;

        PrometheusBase = (struct Library*)myConsts->ic_PciBase;

        struct TagItem cfgTags[] =
        {
            PRM_MemoryAddr0,  (ULONG)&pmepBase,
            PRM_MemoryAddr1,  (ULONG)&configBase,
            PRM_MemoryAddr3,  (ULONG)&mpicBase,
            TAG_DONE
        };

        Prm_GetBoardAttrsTagList(pppcdevice, (struct TagItem*)&cfgTags);
        offset = myConsts->ic_bridgeBase;
    }
    else
    {
        MediatorPCIBase = myConsts->ic_PciBase;
        offset = 0;

        if (!(pmepBase = AllocPCIBAR(PCIMEM_4K, PCIBAR_0, ppcdevice)))
        {
            PrintCrtErr(myConsts, "Could not allocate sufficient PCI memory");
            return FALSE;
        }
        if (!(configBase = AllocPCIBAR(PCIMEM_4K, PCIBAR_1, ppcdevice)))
        {
            PrintCrtErr(myConsts, "Could not allocate sufficient PCI memory");
            return FALSE;
        }
        if (!(mpicBase = AllocPCIBAR(PCIMEM_256KB, PCIBAR_3, ppcdevice)))
        {
            PrintCrtErr(myConsts, "Could not allocate sufficient PCI memory");
            return FALSE;
        }
    }

    D(("Setting PMEP base at %08lx\n", pmepBase));
    D(("Setting up Harrier config base at %08lx\n", configBase));
    D(("Setting up Harrier PIC base at %08lx\n", mpicBase));

    UWORD resw = (ReadConfigWord(myConsts, devfuncnum, PCI_OFFSET_COMMAND));

    /* off until the message registers and window 0 have their addresses, see harrierWindows */
    WriteConfigWord(myConsts, devfuncnum, PCI_OFFSET_COMMAND, resw & ~MEMORYSPACE_ENABLE);

    ULONG resl = ReadConfigLong(myConsts, devfuncnum, PCFS_MPAT);

    WriteConfigLong(myConsts, devfuncnum, PCFS_MPAT, resl | (PCFS_MPAT_GBL | PCFS_MPAT_ENA));


    WriteConfigLong(myConsts, devfuncnum, PCFS_MBAR, (pmepBase - offset)); //debugdebug

    resl = ReadConfigLong(myConsts, devfuncnum, PCFS_ITAT0);

    WriteConfigLong(myConsts, devfuncnum, PCFS_ITAT0, resl | (PCFS_ITAT_GBL | PCFS_ITAT_ENA));

    WriteConfigLong(myConsts, devfuncnum, PCFS_ITBAR0, (configBase - offset)); //debugdebug

    WriteConfigLong(myConsts, devfuncnum, PCFS_ITOFSZ0, (PPC_XCSR_BASE | PCFS_ITSZ_4K));

    WriteConfigWord(myConsts, devfuncnum, PCI_OFFSET_COMMAND, resw | MEMORYSPACE_ENABLE);

    writememL(configBase, XCSR_MBAR, (mpicBase | XCSR_MBAR_ENA));

    ULONG XPatSetting = (XCSR_XPAT_BAM_ENA | XCSR_XPAT_AD_DELAY15);
    writememL(configBase, XCSR_XPAT0, XPatSetting);
    writememL(configBase, XCSR_XPAT1, XPatSetting);
    writememL(configBase, XCSR_XPAT2, XPatSetting);
    writememL(configBase, XCSR_XPAT3, XPatSetting);

    ULONG valueSDBAA = readmemL(configBase, XCSR_SDBAA);
    ULONG sizeCode   = (valueSDBAA & XCSR_SDBA_SIZE) >> 16;
    ULONG cpuStat    = readmemL(configBase, XCSR_BXCS);
    ULONG ppcmemSize = 0;
    ULONG pieces     = 0;
    ULONG windowsOn  = 0;
    struct HarrierPiece piece[HARRIER_PIECES];
    ULONG unset      = (sizeCode == 0);
    ULONG bankMB     = 256;
    ULONG width      = 8;
    ULONG code;
    ULONG mirrorAt;

    if (!(cpuStat & XCSR_BXCS_BP0H))
    {
        writememL(configBase, XCSR_BXCS, (cpuStat | XCSR_BXCS_BP0H));
    }

    /*
     * WHAT THE SETTING ANNOUNCES is the most the RAM can be: 64, 128, 256 or 512 MB, in the chip width the
     * board's firmware chose, or nothing at all (SIZE 0), for which the library starts from 256 MB as 17.15
     * does and writes its own setting, in the 8-bit organization 17.13b assumes (powerpc.s:997-1000). The
     * mirror test below then proves the size, or finds the RAM smaller; a code the library does not know ends
     * in the error 17.15 gave for it.
     */
    if (!(unset))
    {
        if (!(bankMB = harrierBankMB(sizeCode)))
        {
            D(("Detected unsupported size of %08lx\n", (valueSDBAA & XCSR_SDBA_SIZE)));
            PrintCrtErr(myConsts, "Could not determine size of PPC memory");
            return FALSE;
        }
        width = harrierBankWidth(sizeCode);
    }

    if (!(ppcmemSize = harrierPciMemory(myConsts, (ULONG)ppcdevice, (bankMB << 20), piece, &pieces)))
    {
        PrintCrtErr(myConsts, "Could not allocate sufficient PCI memory");
        return FALSE;
    }
    ppcmemBase = piece[0].hp_Base;

    if (unset)
    {
        /* the smallest bank that covers what was mapped: 64, 128 or 256 MB */
        for (bankMB = 64; ((bankMB << 20) < ppcmemSize); bankMB <<= 1)
        {
        }
        valueSDBAA = (valueSDBAA & ~XCSR_SDBA_SIZE) | (harrierBankCode(bankMB, 8) << 16);

        writememL(configBase, XCSR_SDTC, XCSR_SDTC_DEFAULT);
        writememL(configBase, XCSR_SDGC, XCSR_SDGC_MXRR_7 | XCSR_SDGC_DERC);
    }

    writememL(configBase, XCSR_SDBAA, (valueSDBAA | XCSR_SDBA_ENA));

    harrierWindows(myConsts, devfuncnum, offset, piece, pieces, 0);
    windowsOn = pieces;

    ULONG valueSDGC = readmemL(configBase, XCSR_SDGC);
    writememL(configBase, XCSR_SDGC, valueSDGC | XCSR_SDGC_ENRV_ENA);
    writememL(configBase, XCSR_XARB, XCSR_XARB_PRKCPU0 | XCSR_XARB_ENA);

    ULONG value, value2;

    if (myConsts->ic_openPci)
    {
        /*
         * Both boards: the 512 MB of PCI memory the card is in, which the PPC sees at
         * their Amiga address + OFFSET_PCIMEM. The same values as the two branches below:
         * a FireStorm's 512 MB begin at PCI address 0, and offset is the board's address; a
         * Mediator's begin at the board's address, and offset is 0. In both the board can be at
         * 0x40000000 or 0x60000000 (the user, 24 Dec 2026); on an A1200 TX at 0x20000000 too.
         */
        value = ((pmepBase - offset) & 0xE0000000) + offset;
        value2 = ((-(offset + OFFSET_PCIMEM)) | XCSR_OTAT_ENA | XCSR_OTAT_WPE | XCSR_OTAT_SGE | XCSR_OTAT_RAE | XCSR_OTAT_MEM);
    }
    else
    if (myConsts->ic_pciType == VENDOR_E3B)
    {
        /*
         * THE BOARD'S BASE, NOT THE GRAPHICS CARD'S ADDRESS (19 Nov 2026, the
         * user: "go harrierbase"). The Harrier adds OTOF0 to the upper 16 bits
         * of the PPC's address (Harrier programmer's guide p. 3-45), and the PPC
         * reaches a card at its Amiga address + OFFSET_PCIMEM (BAT1, setupppc.c),
         * so the window must take ic_bridgeBase + OFFSET_PCIMEM to PCI 0:
         * prometheus.library gives a card the board's base plus its PCI address
         * (PromLib driver_2.c:1035). ic_gfxMem, used here up to now as in 17.15
         * (src_175/libinit.c:1955-1958), is that base only when the graphics
         * card sits at PCI 0; with a Radeon there and the Voodoo above it the
         * PPC's Voodoo accesses went to the Radeon. NO COUNTERPART in 17.13b.
         */
        value = myConsts->ic_bridgeBase;
        value2 = ((-(value + OFFSET_PCIMEM)) | XCSR_OTAT_ENA | XCSR_OTAT_WPE | XCSR_OTAT_SGE | XCSR_OTAT_RAE | XCSR_OTAT_MEM);
    }
    else
    {
        value = MediatorPCIBase->pb_MemAddress;
        value2 = ((-OFFSET_PCIMEM) | XCSR_OTAT_ENA | XCSR_OTAT_WPE | XCSR_OTAT_SGE | XCSR_OTAT_RAE | XCSR_OTAT_MEM);
    }

    value += OFFSET_PCIMEM;
    value |= (value >> 16) + 0x2000;

    writememL(configBase, XCSR_OTAD0, value);
    writememL(configBase, XCSR_OTAT0, value2);

    /*
     * THE MIRROR TEST AND ITS DOWNSIZING -- L5. The layout is tested as far as it reaches. When the RAM turns out
     * smaller than the bank assumed, its size is the offset of the first mirror: the pieces of PCI memory go back,
     * the setting is rewritten to that size (in the width the board announced, or the library's 8 bits for a bank
     * that announced nothing; when Table 3-14 has no code of that width the announced one stays, and the part
     * above the RAM is simply not mapped), the largest layout for the smaller size is taken, and the test is made
     * again on it. 17.15 made this test for a 256 MB layout of an unset bank alone, and stopped at 128 MB;
     * 17.13b wrap-tested every size but 16M8 and stopped with an error (powerpc.s:1183-1202).
     */
    while ((mirrorAt = harrierMirror(myConsts, ppcmemBase, ppcmemSize)))
    {
        D(("PPC memory mirrors at %08lx\n", mirrorAt));

        if (pieces > 1)
        {
            FreePCIMem(myConsts, (ULONG)ppcdevice, PCIBAR_4);
        }
        FreePCIMem(myConsts, (ULONG)ppcdevice, PCIBAR_2);

        bankMB = (mirrorAt >> 20);
        if (code = harrierBankCode(bankMB, width))
        {
            valueSDBAA = (valueSDBAA & ~XCSR_SDBA_SIZE) | (code << 16);
        }

        if (!(ppcmemSize = harrierPciMemory(myConsts, (ULONG)ppcdevice, mirrorAt, piece, &pieces)))
        {
            PrintCrtErr(myConsts, "Could not allocate sufficient PCI memory");
            return FALSE;
        }
        ppcmemBase = piece[0].hp_Base;

        writememL(configBase, XCSR_SDBAA, (valueSDBAA | XCSR_SDBA_ENA));

        harrierWindows(myConsts, devfuncnum, offset, piece, pieces, windowsOn);
        windowsOn = pieces;
    }

    if (myConsts->ic_pciType == VENDOR_E3B)
    {
        /* the end of the board's 512 MB from its base, as the window above (17.15: ic_gfxMem, src_175/libinit.c:1985) */
        if (ppcmemBase + ppcmemSize == myConsts->ic_bridgeBase + 0x20000000)
        {
            ppcmemSize -= 0x1000000;
        }
    }

    D(("Done setting up PPC memory at address %08lx with size %08lx\n", ppcmemBase, ppcmemSize));

    fakememBase = ppcmemBase + OFFSET_ZEROPAGE;
    harrierData = ((struct InitData*)(fakememBase + OFFSET_KERNEL));

    ULONG segSize = *((ULONG*)(initPointer - 4));

    writememL(ppcmemBase, VEC_SYSTEMRESET, OPCODE_FBRANCH + OFFSET_ZEROPAGE + OFFSET_KERNEL - VEC_SYSTEMRESET);

    CopyMemQuick((APTR)(initPointer+4), (APTR)(harrierData), segSize);

    harrierData->id_Status        = 0xabcdabcd;
    harrierData->id_MemBase       = ppcmemBase;
    harrierData->id_MemSize       = ppcmemSize;
    harrierData->id_GfxMemBase    = myConsts->ic_gfxMem;
    harrierData->id_GfxMemSize    = myConsts->ic_gfxSize;
    harrierData->id_GfxType       = myConsts->ic_gfxType;
    harrierData->id_GfxSubType    = myConsts->ic_gfxSubType;
    harrierData->id_GfxConfigBase = myConsts->ic_gfxConfig;
    harrierData->id_Gfx2ConfigBase = myConsts->ic_gfx2Config;
    harrierData->id_Environment1  = myConsts->ic_env1;
    harrierData->id_Environment2  = myConsts->ic_env2;
    harrierData->id_Environment3  = myConsts->ic_env3;
    harrierData->id_DeviceID      = DEVICE_HARRIER;
    harrierData->id_ConfigBase    = configBase;
    harrierData->id_MsgsBase      = pmepBase;
    harrierData->id_MPICBase      = mpicBase;
    harrierData->id_StartBat      = myConsts->ic_startBAT;
    harrierData->id_SizeBat       = myConsts->ic_sizeBAT;

    CacheClearU();

    /* RELEASE THE CPU: clear P0H, processor 0 hold-off, and nothing else.
     * BXCS is the Harrier's Bridge PowerPC Control and Status Register
     * (Harrier programmer's guide, 3-41..3-43). The one writable bit below
     * P0H is CSE, copy-back snarfing, which resets to 1. Until 31 Oct 2026
     * the bare mask 1<<20 made this line clear bits 0-20, so it switched
     * snarfing off, and a G4 (7410) on a Harrier board then hung in ScummVM
     * and GLQuake where a G3 did not. 17.13b cleared bit 20 alone (bclr,
     * src_173b/powerpc.s:1224). FIXES.md "THE BIT IS CSE". */
    value = readmemL(configBase, XCSR_BXCS);
    value &= ~XCSR_BXCS_BP0H;
    writememL(configBase, XCSR_BXCS, value);

    writememL(pmepBase, PMEP_MIMS, 0);

    return harrierData;
}

/********************************************************************************************
*
*	Setting up cards based on the MPC107 chipset.
*
*********************************************************************************************/

struct InitData* SetupMPC107(struct InternalConsts* myConsts, ULONG devfuncnum,
                             struct PciDevice* ppcdevice, PCIBoard* pppcdevice, ULONG initPointer, ULONG vgamem)
{
    struct InitData* mpc107Data;
    struct Library* PrometheusBase;
    struct PciBase* MediatorPCIBase;
    ULONG romMem, EUMBAddr, fakememBase, romMemValue, segSize, offset, memBase, itwrSize, revision;
    UWORD res;
    
    struct ExecBase* SysBase = myConsts->ic_SysBase;

    D(("Detected MPC107 based PPC PCI card\n"));

    if (myConsts->ic_openPci)
    {
        struct pci_dev* card = (struct pci_dev*)devfuncnum;

        ppcdevice = (struct PciDevice*)card;        /* AllocPCIMem's card */
        EUMBAddr  = openPciAttr(myConsts, card, PRM_MemoryAddr1);
        revision  = openPciAttr(myConsts, card, PRM_Revision);
        offset    = myConsts->ic_bridgeBase;

        if (!(EUMBAddr))
        {
            PrintCrtErr(myConsts, "The PPC card's registers have no PCI address.\nTake its BAR 1 off Ignore in ENVARC:PCI-Configuration");
            return FALSE;
        }

        if (openPciAttr(myConsts, card, PRM_MemorySize0) < 0x4000000)
        {
            PrintCrtErr(myConsts, "No PCI memory was set aside for the PPC card.\nPPCInit must be the last line of ENVARC:PCI-Configuration");
            return FALSE;
        }

        /*
         * THE START-UP CODE'S PLACE. openpci.library has no "pcidma memory", so
         * it goes into the graphics memory: with a Radeon 7 MB below the end of
         * its BAR, on either board, as the FireStorm branch below has it; with
         * another card behind a Mediator at 6 MB, as the Mediator branch.
         */
        if ((myConsts->ic_gfxType == VENDOR_ATI) || (myConsts->ic_pciType == VENDOR_E3B))
        {
            romMem = myConsts->ic_gfxMem + myConsts->ic_gfxSize - 0x700000;
        }
        else
        {
            romMem = myConsts->ic_gfxMem + 0x600000;
        }

        /* the card must answer to its BARs before the first write to its registers, below */
        res = ReadConfigWord(myConsts, devfuncnum, PCI_OFFSET_COMMAND) | MEMORYSPACE_ENABLE;
        WriteConfigWord(myConsts, devfuncnum, PCI_OFFSET_COMMAND, res);
    }
    else
    if (myConsts->ic_pciType == VENDOR_E3B)
    {
        devfuncnum = (ULONG)pppcdevice;
        ppcdevice = (struct PciDevice*)pppcdevice;

        PrometheusBase = (struct Library*)myConsts->ic_PciBase;

        struct TagItem cfgTags[] =
        {
            PRM_MemoryAddr1,  (ULONG)&EUMBAddr,
            PRM_Revision,     (ULONG)&revision,
            TAG_DONE
        };

        Prm_GetBoardAttrsTagList(pppcdevice, (struct TagItem*)&cfgTags);
        offset = myConsts->ic_bridgeBase;

#if 0
        if (!(romMem = (ULONG)Prm_AllocDMABuffer(0x20000)))
        {
            if (myConsts->ic_gfxType == VENDOR_ATI)
            {
                romMem = myConsts->ic_gfxMem + myConsts->ic_gfxSize - 0x700000;   //this is soo wrong
            }
            else
            {
                romMem = myConsts->ic_gfxMem + 0x700000;
            }
        }
#else

        romMem = myConsts->ic_gfxMem + myConsts->ic_gfxSize - 0x700000;
#endif

    }
    else
    {
        if (vgamem)
        {
            if (!(romMem = (ULONG)AllocVec(0x20000, MEMF_PUBLIC | MEMF_PPC)))
            {
                PrintCrtErr(myConsts, "Could not allocate VGA memory");
                return FALSE;
            }

        }
        else
        {
            if (!(myConsts->ic_gfxMem))
            {
                PrintCrtErr(myConsts, "Could not allocate VGA memory");
                return FALSE;
            }
            romMem = myConsts->ic_gfxMem + 0x600000;   //this is soo wrong
        }
        MediatorPCIBase = myConsts->ic_PciBase;
        EUMBAddr = ppcdevice->pd_ABaseAddress1;
        offset = 0;
        revision = ppcdevice->pd_RevisionID;
    }

    romMem = (romMem + 0x10000) & 0xffff0000;

    D(("Fake ROM address located at %08lx\n", romMem));

    D(("Confguration base of MPC107 located at %08lx\n", EUMBAddr));

    writememL(EUMBAddr, MPC107_OTWR, swap32((romMem - offset) | MPC107_TWR_64KB));
    writememL(EUMBAddr, MPC107_OMBAR, 0x0000f0ff);

    mpc107Data = ((struct InitData*)(romMem + OFFSET_KERNEL));

    segSize = *((ULONG*)(initPointer - 4));

    writememL(romMem, VEC_SYSTEMRESET, OPCODE_FBRANCH + OFFSET_KERNEL - VEC_SYSTEMRESET);

    CopyMemQuick((APTR)(initPointer+4), (APTR)(mpc107Data), segSize);

    mpc107Data->id_Status        = 0xabcdabcd;
    mpc107Data->id_MemBase       = 0xabcdabcd;
    mpc107Data->id_MemSize       = 0xabcdabcd;
    mpc107Data->id_GfxMemBase    = myConsts->ic_gfxMem;
    mpc107Data->id_GfxMemSize    = myConsts->ic_gfxSize;
    mpc107Data->id_GfxType       = myConsts->ic_gfxType;
    mpc107Data->id_GfxSubType    = myConsts->ic_gfxSubType;
    mpc107Data->id_GfxConfigBase = myConsts->ic_gfxConfig;
    mpc107Data->id_Gfx2ConfigBase = myConsts->ic_gfx2Config;
    mpc107Data->id_Environment1  = myConsts->ic_env1;
    mpc107Data->id_Environment2  = myConsts->ic_env2;
    mpc107Data->id_Environment3  = myConsts->ic_env3;
    mpc107Data->id_DeviceID      = DEVICE_MPC107;
    mpc107Data->id_ConfigBase    = revision;
    mpc107Data->id_MsgsBase      = EUMBAddr;

    CacheClearU();

    res = (ReadConfigWord(myConsts, devfuncnum, PCI_OFFSET_COMMAND)
          | BUSMASTER_ENABLE);

    WriteConfigWord(myConsts, devfuncnum, PCI_OFFSET_COMMAND, res);

    writememL(EUMBAddr, MPC107_WP_CONTROL, MPC107_WP_TRIG01);

    D(("Waiting on MPC107 PPC card to respond with memory size\n"));

    ULONG timer = 0xEC0000;
    while (timer)
    {
        if (mpc107Data->id_Status == STATUS_INIT)
        {
            break;
        }
        timer--;
    }
    if (!(timer))
    {
        PrintCrtErr(myConsts, "PowerPC CPU not responding");
        return FALSE;
    }

    if (!(mpc107Data->id_MemSize))
    {
        PrintCrtErr(myConsts, "No PPC memory detected");
        return FALSE;
    }

    itwrSize = MPC107_TWR_256MB;

    if (mpc107Data->id_MemSize > 0x8000000)
    {
        if (!(memBase = AllocPCIMem(myConsts, (ULONG)ppcdevice, PCIMEM_256MB, PCIBAR_0)))
        {
            itwrSize = MPC107_TWR_128MB;
            if (!(memBase = AllocPCIMem(myConsts, (ULONG)ppcdevice, PCIMEM_128MB, PCIBAR_0)))
            {
                itwrSize = MPC107_TWR_64MB;
                if (!(memBase = AllocPCIMem(myConsts, (ULONG)ppcdevice, PCIMEM_64MB, PCIBAR_0)))
                {
                    PrintCrtErr(myConsts, "Could not allocate sufficient PCI memory");
                    return FALSE;
                }
            }
        }
    }
    else if (mpc107Data->id_MemSize > 0x4000000)
    {
        itwrSize = MPC107_TWR_128MB;
        if (!(memBase = AllocPCIMem(myConsts, (ULONG)ppcdevice, PCIMEM_128MB, PCIBAR_0)))
        {
            itwrSize = MPC107_TWR_64MB;
            if (!(memBase = AllocPCIMem(myConsts, (ULONG)ppcdevice, PCIMEM_64MB, PCIBAR_0)))
            {
                PrintCrtErr(myConsts, "Could not allocate sufficient PCI memory");
                return FALSE;
            }
         }
    }
    else
    {
        itwrSize = MPC107_TWR_64MB;
        if (!(memBase = AllocPCIMem(myConsts, (ULONG)ppcdevice, PCIMEM_64MB, PCIBAR_0)))
        {
            PrintCrtErr(myConsts, "Could not allocate sufficient PCI memory");
            return FALSE;
        }
    }

    if (myConsts->ic_pciType == VENDOR_E3B)
    {
        /* the end of the board's 512 MB from its base, as SetupHarrier (17.15: ic_gfxMem, src_175/libinit.c:2218) */
        if (memBase + mpc107Data->id_MemSize == myConsts->ic_bridgeBase + 0x20000000)
        {
            mpc107Data->id_MemSize -= 0x1000000;
            CacheClearU();
        }
    }

    ULONG memAvail = 1 << (itwrSize + 1);

    if (mpc107Data->id_MemSize > memAvail)
    {
        mpc107Data->id_MemSize = memAvail;
    }

    mpc107Data->id_MemBase = memBase;

    D(("Done setting up PPC memory at address %08lx with size %08lx\n", memBase, mpc107Data->id_MemSize));

    mpc107Data->id_Status = STATUS_MEM;

    writememL(EUMBAddr, MPC107_ITWR, swap32(itwrSize));

    WriteConfigLong(myConsts, devfuncnum, MPC107_LMBAR, (memBase - offset));

    return mpc107Data;
}

/********************************************************************************************
*
*	Routines for ouputting error messages.
*
*********************************************************************************************/

void PrintCrtErr(struct InternalConsts* myConsts, UBYTE* crterrtext)
{
    PrintError(myConsts->ic_SysBase, crterrtext);
    CleanUp(myConsts);
    myConsts->ic_ErrShown = 1;      //L2: LibInit's general card error is not shown on top of this one
    return;
}

void PrintError(struct ExecBase* SysBase, UBYTE* errortext)
{
    PrintErrorArgs(SysBase, errortext, NULL);
    return;
}

void PrintErrorArgs(struct ExecBase* SysBase, UBYTE* errortext, APTR args)
{
    struct IntuitionBase* IntuitionBase;
    struct EasyStruct MyReq =
        {
        (ULONG)sizeof(struct EasyStruct),
        (ULONG)0,
        (UBYTE*)LIBNAME,
        errortext,
        (UBYTE*)"Continue",
        };

    if (!(IntuitionBase = (struct IntuitionBase*)OpenLibrary("intuition.library",33L)))
    {
        Alert(0x84010000);
        return;
    }

    EasyRequestArgs(NULL, &MyReq, NULL, args);

    CloseLibrary((struct Library*)IntuitionBase);

    return;
}

