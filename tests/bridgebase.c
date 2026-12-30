/*
 * bridgebase.c -- are the PCI windows of a K1, a PCI M1 or a Harrier where the cards really are?
 */

#include <exec/types.h>
#include <exec/libraries.h>
#include <libraries/configvars.h>
#include <utility/tagitem.h>
#include <libraries/mediatorpci.h>
#include <libraries/prometheus.h>
#include <proto/exec.h>
#include <proto/mediatorpci.h>
#include <proto/expansion.h>
#include <proto/prometheus.h>

#include <stdio.h>

struct Library *PowerPCBase = NULL;
struct Library *PrometheusBase = NULL;
struct PciBase *MediatorPCIBase = NULL;         /* the name proto/mediatorpci.h declares */
struct ExpansionBase *ExpansionBase = NULL;     /* the type proto/expansion.h declares */

#define OFFS_DEVICEID   0x40UL
#define OFFS_BRIDGECFG  0x44UL
#define DEVICE_MPC8343E 0x0086UL

#define VENDOR_E3B          0x0E3B
#define PROMETHEUS_FIRESTORM 0xC8
#define VENDOR_ELBOX        0x089E
#define MEDIATOR_LOGIC      161
#define MEDIATOR_LOGICIII   191
#define VENDOR_FREESCALE    0x1957
#define VENDOR_ATI          0x1002
#define VENDOR_3DFX         0x121A
#define DEVICE_VOODOO45     0x0009
#define DEVICE_VOODOO3      0x0005
#define DEVICE_VBANSHEE     0x0003
#define OFFSET_PCIMEM       0x60000000UL

#define IMMR_PCILAWBAR1     0x0068UL
#define IMMR_PCILAWAR1      0x006CUL
#define IMMR_POTAR0         0x8400UL
#define IMMR_POBAR0         0x8408UL
#define IMMR_POCMR0         0x8410UL
#define IMMR_PIBAR0         0x8570UL

/* lib/libinit.c atiList, in its order */
static const ULONG atiList[] = { 0x5960, 0x5961, 0x5962, 0x5C63, 0x5964, 0x514C, 0x5159, 0 };

#define DEVICE_HARRIER      0x480BUL
#define XCSR_OTAD0          0x0220UL
#define XCSR_OTAT0          0x0224UL
#define XCSR_OTAT_ENA       0x80UL

static ULONG immr;

static ULONG rd32(ULONG off)
{
    return *(volatile ULONG *)(immr + off);
}

/* where a PPC address goes out through the Harrier's outbound window 0; 0xFFFFFFFF if it is outside */
static ULONG harrierOut(ULONG otad, ULONG otat, ULONG local)
{
    if (!(otat & XCSR_OTAT_ENA) || ((local >> 16) < (otad >> 16)) || ((local >> 16) > (otad & 0xFFFFUL)))
    {
        return 0xFFFFFFFFUL;
    }
    return local + (otat & 0xFFFF0000UL);
}

/* winSize 0: no window check (FireStorm) */
static int runHarrier(const char* bridge, ULONG base, ULONG gfxAmiga, ULONG winStart, ULONG winSize)
{
    ULONG gfxPci, otad, otat, local, through, ends[2], i;
    int fails = 0;

    gfxPci = gfxAmiga - base;
    otad = rd32(XCSR_OTAD0);
    otat = rd32(XCSR_OTAT0);
    local = gfxAmiga + OFFSET_PCIMEM;
    printf("  %s base 0x%08lx; graphics card memory at Amiga 0x%08lx = PCI 0x%08lx\n", bridge, base, gfxAmiga, gfxPci);
    if (winSize)
    {
        printf("  Mediator window 0x%08lx, 0x%08lx bytes (pci.library)\n", winStart, winSize);
    }
    printf("  OTAD0 0x%08lx  OTOF0/OTAT0 0x%08lx\n\n", otad, otat);

    through = harrierOut(otad, otat, local);
    if (through == 0xFFFFFFFFUL)
    {
        printf("  4. 0x%08lx, where the PPC sends its graphics card accesses, is outside outbound window 0: WRONG\n", local);
        fails++;
    }
    else if (through != gfxPci)
    {
        printf("  4. the PPC's graphics card accesses go to PCI 0x%08lx, the card is at 0x%08lx: WRONG\n", through, gfxPci);
        fails++;
    }
    else
    {
        printf("  4. the PPC's graphics card accesses reach the card at PCI 0x%08lx: ok\n", through);
    }

    if (winSize)
    {
        ends[0] = winStart;
        ends[1] = winStart + winSize - 1;
        for (i = 0; i < 2; i++)
        {
            through = harrierOut(otad, otat, ends[i] + OFFSET_PCIMEM);
            if (through == ends[i])
            {
                printf("  5. the Mediator window's %s byte, 0x%08lx, goes out at its own address: ok\n",
                       i ? "last" : "first", ends[i]);
            }
            else if (through == 0xFFFFFFFFUL)
            {
                printf("  5. the Mediator window's %s byte, 0x%08lx, is outside outbound window 0: WRONG\n",
                       i ? "last" : "first", ends[i]);
                fails++;
            }
            else
            {
                printf("  5. the Mediator window's %s byte, 0x%08lx, goes out at PCI 0x%08lx: WRONG\n",
                       i ? "last" : "first", ends[i], through);
                fails++;
            }
        }
    }

    if (fails)
    {
        printf("\nFAIL\n");
        return 20;
    }
    printf("\nPASS\n");
    return 0;
}

/* the graphics card libinit.c's Mediator branch maps, and the Amiga address of its memory */
static ULONG mediatorGfx(void)
{
    struct PciDevice* d;
    ULONG i;

    if ((d = FindPciDevice(VENDOR_3DFX, DEVICE_VOODOO45, 0)) || (d = FindPciDevice(VENDOR_3DFX, DEVICE_VOODOO3, 0))
        || (d = FindPciDevice(VENDOR_3DFX, DEVICE_VBANSHEE, 0)))
    {
        return d->pd_ABaseAddress1;
    }
    for (i = 0; atiList[i]; i++)
    {
        if ((d = FindPciDevice(VENDOR_ATI, atiList[i], 0)))
        {
            return d->pd_ABaseAddress0;
        }
    }
    return 0;
}

static int run(void)
{
    struct ConfigDev *cd;
    PCIBoard *m1, *voodoo;
    ULONG base, dev, m1Amiga = 0, voodooAmiga = 0, m1Pci, voodooPci, pibar, pobar, potar, pocmr, lawbar, lawar;
    ULONG mask, local, through, lawSize, fails = 0, size;

    dev = *(volatile ULONG *)((ULONG)PowerPCBase + OFFS_DEVICEID);
    immr = *(volatile ULONG *)((ULONG)PowerPCBase + OFFS_BRIDGECFG);
    if (((dev != DEVICE_MPC8343E) && (dev != DEVICE_HARRIER)) || !immr)
    {
        printf("  this check is for the K1, the PCI M1 and the Harrier (device id 0x%04lx)\n\nINCONCLUSIVE\n", dev);
        return 5;
    }
    if (MediatorPCIBase)
    {
        if (dev != DEVICE_HARRIER)
        {
            printf("  behind a Mediator this check covers the Harrier only\n\nINCONCLUSIVE\n");
            return 5;
        }
        if (!(voodooAmiga = mediatorGfx()))
        {
            printf("  no Voodoo or Radeon found through pci.library\n\nINCONCLUSIVE\n");
            return 5;
        }
        size = MediatorPCIBase->pb_MemSize;
        if (!size)
        {
            printf("  pci.library gives no window size: 512 MB taken \n");
            size = 0x20000000UL;
        }
        return runHarrier("Mediator", 0, voodooAmiga, MediatorPCIBase->pb_MemAddress, size);
    }
    if (dev == DEVICE_HARRIER)
    {
        if (!(cd = FindConfigDev(NULL, VENDOR_E3B, PROMETHEUS_FIRESTORM)))
        {
            printf("  no FireStorm board found\n\nINCONCLUSIVE\n");
            return 5;
        }
        if (!(voodoo = Prm_FindBoardTags(NULL, PRM_Vendor, VENDOR_3DFX, PRM_Device, DEVICE_VOODOO45, TAG_END)))
        {
            voodoo = Prm_FindBoardTags(NULL, PRM_Vendor, VENDOR_3DFX, PRM_Device, DEVICE_VOODOO3, TAG_END);
        }
        if (!voodoo)
        {
            printf("  the Voodoo was not found through prometheus.library\n\nINCONCLUSIVE\n");
            return 5;
        }
        Prm_GetBoardAttrsTags(voodoo, PRM_MemoryAddr1, (ULONG)&voodooAmiga, TAG_END);
        return runHarrier("FireStorm", (ULONG)cd->cd_BoardAddr, voodooAmiga, 0, 0);
    }
    if (!(cd = FindConfigDev(NULL, VENDOR_E3B, PROMETHEUS_FIRESTORM)))
    {
        printf("  no FireStorm board found\n\nINCONCLUSIVE\n");
        return 5;
    }
    base = (ULONG)cd->cd_BoardAddr;
    m1 = Prm_FindBoardTags(NULL, PRM_Vendor, VENDOR_FREESCALE, PRM_Device, DEVICE_MPC8343E, TAG_END);
    if (!(voodoo = Prm_FindBoardTags(NULL, PRM_Vendor, VENDOR_3DFX, PRM_Device, DEVICE_VOODOO45, TAG_END)))
    {
        voodoo = Prm_FindBoardTags(NULL, PRM_Vendor, VENDOR_3DFX, PRM_Device, DEVICE_VOODOO3, TAG_END);
    }
    if (!m1 || !voodoo)
    {
        printf("  the M1 or the Voodoo was not found through prometheus.library\n\nINCONCLUSIVE\n");
        return 5;
    }
    Prm_GetBoardAttrsTags(m1, PRM_MemoryAddr1, (ULONG)&m1Amiga, TAG_END);
    Prm_GetBoardAttrsTags(voodoo, PRM_MemoryAddr1, (ULONG)&voodooAmiga, TAG_END);
    m1Pci = m1Amiga - base;
    voodooPci = voodooAmiga - base;
    printf("  FireStorm base 0x%08lx; M1 RAM at Amiga 0x%08lx = PCI 0x%08lx; Voodoo memory at Amiga 0x%08lx = PCI 0x%08lx\n",
           base, m1Amiga, m1Pci, voodooAmiga, voodooPci);

    pibar = rd32(IMMR_PIBAR0);
    pobar = rd32(IMMR_POBAR0);
    potar = rd32(IMMR_POTAR0);
    pocmr = rd32(IMMR_POCMR0);
    lawbar = rd32(IMMR_PCILAWBAR1);
    lawar = rd32(IMMR_PCILAWAR1);
    printf("  PIBAR0 0x%08lx  POBAR0 0x%08lx  POTAR0 0x%08lx  POCMR0 0x%08lx  PCILAWBAR1 0x%08lx  PCILAWAR1 0x%08lx\n\n",
           pibar, pobar, potar, pocmr, lawbar, lawar);

    /* 1. the RAM window */
    if ((pibar << 12) == m1Pci)
    {
        printf("  1. the M1's RAM window is at its real PCI address: ok\n");
    }
    else
    {
        printf("  1. the M1's RAM window is at PCI 0x%08lx, the RAM is at 0x%08lx: WRONG\n", pibar << 12, m1Pci);
        fails++;
    }

    /* 2. the way to the Voodoo through outbound window 0 */
    local = voodooAmiga + OFFSET_PCIMEM;
    mask = (pocmr & 0x000FFFFFUL) << 12;
    if (!(pocmr & 0x80000000UL) || ((local & mask) != ((pobar << 12) & mask)))
    {
        printf("  2. 0x%08lx, where the PPC sends its Voodoo accesses, is outside outbound window 0: WRONG\n", local);
        fails++;
    }
    else
    {
        through = ((potar << 12) & mask) | (local & ~mask);
        if (through == voodooPci)
        {
            printf("  2. the PPC's Voodoo accesses reach the Voodoo at PCI 0x%08lx: ok\n", through);
        }
        else
        {
            printf("  2. the PPC's Voodoo accesses go to PCI 0x%08lx, the Voodoo is at 0x%08lx: WRONG\n", through, voodooPci);
            fails++;
        }
    }

    /* 3. the local access window that sends them to PCI */
    lawSize = 2UL << (lawar & 0x3F);
    if ((lawar & 0x80000000UL) && (local >= (lawbar & ~(lawSize - 1))) && ((local - (lawbar & ~(lawSize - 1))) < lawSize))
    {
        printf("  3. the local access window covers it: ok\n");
    }
    else
    {
        printf("  3. the local access window does not cover 0x%08lx: WRONG\n", local);
        fails++;
    }

    if (fails)
    {
        printf("\nFAIL\n");
        return 20;
    }
    printf("\nPASS\n");
    return 0;
}

int main(void)
{
    int rc = 5;

    printf("bridgebase -- the PPC card's PCI windows against the cards' real PCI addresses\n\n");
    if (!(PowerPCBase = OpenLibrary("powerpc.library", 17)))
    {
        printf("  powerpc.library 17 would not open\n\nINCONCLUSIVE\n");
        return 5;
    }
    if ((ExpansionBase = (struct ExpansionBase*)OpenLibrary("expansion.library", 37)))
    {
        if (FindConfigDev(NULL, VENDOR_E3B, PROMETHEUS_FIRESTORM))
        {
            if ((PrometheusBase = OpenLibrary("prometheus.library", 4)))
            {
                rc = run();
                CloseLibrary(PrometheusBase);
            }
            else
            {
                printf("  a FireStorm but no prometheus.library\n\nINCONCLUSIVE\n");
            }
        }
        else if (FindConfigDev(NULL, VENDOR_ELBOX, MEDIATOR_LOGIC) || FindConfigDev(NULL, VENDOR_ELBOX, MEDIATOR_LOGICIII))
        {
            if ((MediatorPCIBase = (struct PciBase*)OpenLibrary("pci.library", 13)))
            {
                rc = run();
                CloseLibrary((struct Library*)MediatorPCIBase);
            }
            else
            {
                printf("  a Mediator but no pci.library\n\nINCONCLUSIVE\n");
            }
        }
        else
        {
            printf("  no FireStorm or Mediator board found\n\nINCONCLUSIVE\n");
        }
        CloseLibrary((struct Library*)ExpansionBase);
    }
    CloseLibrary(PowerPCBase);
    return rc;
}
