/*
 * radeonregs.c -- can the PPC read the Radeon's registers when the Voodoo is the card the library maps?
 */

#include <exec/types.h>
#include <exec/memory.h>
#include <exec/libraries.h>
#include <libraries/configvars.h>
#include <utility/tagitem.h>
#include <libraries/mediatorpci.h>
#include <libraries/prometheus.h>
#include <powerpc/powerpc.h>
#include <proto/exec.h>
#include <proto/mediatorpci.h>
#include <proto/expansion.h>
#include <proto/prometheus.h>
#include <proto/powerpc.h>

#include <stdio.h>

struct PPCBase *PowerPCBase = NULL;
struct Library *PrometheusBase = NULL;
struct PciBase *MediatorPCIBase = NULL;         /* the name proto/mediatorpci.h declares */
struct ExpansionBase *ExpansionBase = NULL;     /* the type proto/expansion.h declares */

#define VENDOR_E3B              0x0E3B
#define PROMETHEUS_FIRESTORM    0xC8
#define VENDOR_ELBOX            0x089E
#define MEDIATOR_LOGIC          161
#define MEDIATOR_LOGICIII       191
#define VENDOR_ATI              0x1002
#define VENDOR_3DFX             0x121A
#define DEVICE_VOODOO45         0x0009
#define DEVICE_VOODOO3          0x0005
#define DEVICE_VBANSHEE         0x0003

#define REG_APER_SIZE           0x0110
#define REG_CRASH               0x9000
#define TRIES                   4

/* lib/libinit.c atiList, in its order */
static const ULONG atiList[] = { 0x5960, 0x5961, 0x5962, 0x5C63, 0x5964, 0x514C, 0x5159, 0 };

/* mftb r5 / lwz r3,0(r3) / sync / mftb r6 / subf r4,r5,r6 / blr */
static const ULONG readCode[] = { 0x7CAC42E6UL, 0x80630000UL, 0x7C0004ACUL, 0x7CCC42E6UL, 0x7C853050UL, 0x4E800020UL };

static ULONG proxyTicks;

/* the shortest of TRIES timed PPC loads; the value of the last */
static ULONG ppcRead(ULONG* fn, ULONG address, ULONG* ticks, LONG* err)
{
    struct PPCArgs pa;
    ULONG value = 0, best = 0xFFFFFFFFUL;
    LONG i, t;

    *err = PPERR_SUCCESS;
    for (t = 0; t < TRIES; t++)
    {
        for (i = 0; i < (LONG)(sizeof(pa) / 4); i++)
        {
            ((ULONG*)&pa)[i] = 0;
        }
        pa.PP_Code    = (APTR)fn;
        pa.PP_Regs[0] = address;
        if ((*err = RunPPC(&pa)) != PPERR_SUCCESS)
        {
            break;
        }
        value = pa.PP_Regs[0];
        if (pa.PP_Regs[1] < best)
        {
            best = pa.PP_Regs[1];
        }
    }
    *ticks = best;
    return value;
}

static const char* how(ULONG ticks)
{
    return ((ticks << 2) < proxyTicks) ? "direct" : "THROUGH THE 68k (no PPC mapping)";
}

/* the Voodoo's register BAR (the one the library maps) and the first Radeon's BAR2, by either bridge */
static int findCards(ULONG* vcfg, ULONG* bar2, ULONG* dev)
{
    ULONG i;

    if (PrometheusBase)
    {
        PCIBoard *voodoo, *radeon = NULL;

        if (!(voodoo = Prm_FindBoardTags(NULL, PRM_Vendor, VENDOR_3DFX, PRM_Device, DEVICE_VOODOO45, TAG_END)))
        {
            voodoo = Prm_FindBoardTags(NULL, PRM_Vendor, VENDOR_3DFX, PRM_Device, DEVICE_VOODOO3, TAG_END);
        }
        for (i = 0; atiList[i]; i++)
        {
            if ((radeon = Prm_FindBoardTags(NULL, PRM_Vendor, VENDOR_ATI, PRM_Device, atiList[i], TAG_END)))
            {
                break;
            }
        }
        if (!voodoo || !radeon)
        {
            return 0;
        }
        Prm_GetBoardAttrsTags(voodoo, PRM_MemoryAddr0, (ULONG)vcfg, TAG_END);
        Prm_GetBoardAttrsTags(radeon, PRM_MemoryAddr2, (ULONG)bar2, TAG_END);
    }
    else
    {
        struct PciDevice *voodoo, *radeon = NULL;

        if (!(voodoo = FindPciDevice(VENDOR_3DFX, DEVICE_VOODOO45, 0)))
        {
            if (!(voodoo = FindPciDevice(VENDOR_3DFX, DEVICE_VOODOO3, 0)))
            {
                voodoo = FindPciDevice(VENDOR_3DFX, DEVICE_VBANSHEE, 0);
            }
        }
        for (i = 0; atiList[i]; i++)
        {
            if ((radeon = FindPciDevice(VENDOR_ATI, atiList[i], 0)))
            {
                break;
            }
        }
        if (!voodoo || !radeon)
        {
            return 0;
        }
        *vcfg = voodoo->pd_ABaseAddress0;   /* as libinit.c's Mediator branch */
        *bar2 = radeon->pd_ABaseAddress2;
    }
    *dev = atiList[i];
    return 1;
}

static int run(void)
{
    ULONG vcfg = 0, bar2 = 0, dev = 0, v68, vppc, ticks, directTicks, i;
    ULONG* fn;
    LONG err;
    int fails = 0;
    const char* word;

    if (!findCards(&vcfg, &bar2, &dev))
    {
        printf("  this check needs a Voodoo and a Radeon\n\nINCONCLUSIVE\n");
        return 5;
    }
    printf("  Voodoo registers at 0x%08lx; Radeon (device 0x%04lx) registers (BAR2) at 0x%08lx\n\n", vcfg, dev, bar2);
    if (!bar2 || !vcfg)
    {
        printf("  the bridge's library gave no address\n\nINCONCLUSIVE\n");
        return 5;
    }

    if (!(fn = (ULONG*)AllocVec32(32, MEMF_PUBLIC | MEMF_CLEAR)))
    {
        printf("  AllocVec32 failed\n\nINCONCLUSIVE\n");
        return 5;
    }
    for (i = 0; i < 6; i++)
    {
        fn[i] = readCode[i];
    }
    CacheClearU();

    /* R0: the two references */
    v68  = *(volatile ULONG*)4;
    printf("  the PPC reads address 4 now (through the 68k)\n");
    vppc = ppcRead(fn, 4, &proxyTicks, &err);
    printf("  R0 address 4: 68k 0x%08lx, PPC 0x%08lx, RunPPC %ld, %lu ticks\n", v68, vppc, err, proxyTicks);
    if ((err != PPERR_SUCCESS) || (vppc != v68))
    {
        printf("  HARNESS FAIL: the proxied reference is wrong; R1 and R2 say nothing\n\nINCONCLUSIVE\n");
        FreeVec32(fn);
        return 5;
    }
    v68  = *(volatile ULONG*)vcfg;
    printf("  the PPC reads the Voodoo's registers now (mapped by the library)\n");
    vppc = ppcRead(fn, vcfg, &directTicks, &err);
    printf("  R0 Voodoo + 0: 68k 0x%08lx, PPC 0x%08lx, RunPPC %ld, %lu ticks\n", v68, vppc, err, directTicks);
    if ((err != PPERR_SUCCESS) || ((directTicks << 2) >= proxyTicks))
    {
        printf("  HARNESS FAIL: the mapped read is not under a quarter of the proxied one; R1 and R2 say nothing\n\nINCONCLUSIVE\n");
        FreeVec32(fn);
        return 5;
    }

    /* R1 */
    v68 = *(volatile ULONG*)(bar2 + REG_APER_SIZE);
    printf("  the PPC reads BAR2 + 0x%03lx now; a data exception here means it has no mapping for the Radeon's registers\n",
           (ULONG)REG_APER_SIZE);
    vppc = ppcRead(fn, bar2 + REG_APER_SIZE, &ticks, &err);
    word = "ok";
    if ((err != PPERR_SUCCESS) || (vppc != v68) || ((ticks << 2) >= proxyTicks))
    {
        word = "FAIL";
        fails++;
    }
    printf("  R1 CONFIG_REG_APER_SIZE: 68k 0x%08lx, PPC 0x%08lx, RunPPC %ld, %lu ticks, %s  %s\n",
           v68, vppc, err, ticks, how(ticks), word);

    /* R2 */
    v68 = *(volatile ULONG*)(bar2 + REG_CRASH);
    printf("  the PPC reads BAR2 + 0x%04lx now, where GLQuake's driver faulted\n", (ULONG)REG_CRASH);
    vppc = ppcRead(fn, bar2 + REG_CRASH, &ticks, &err);
    word = "ok";
    if ((err != PPERR_SUCCESS) || ((ticks << 2) >= proxyTicks))
    {
        word = "FAIL";
        fails++;
    }
    printf("  R2 BAR2 + 0x9000: 68k 0x%08lx, PPC 0x%08lx, RunPPC %ld, %lu ticks, %s  %s\n",
           v68, vppc, err, ticks, how(ticks), word);
    if ((err == PPERR_SUCCESS) && (vppc != v68))
    {
        printf("     the two reads differ: a register that changes, or another register -- R1 says which\n");
    }

    FreeVec32(fn);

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

    printf("radeonregs -- the Radeon's registers from the PPC with the Voodoo as the mapped card\n\n");
    if (!(PowerPCBase = (struct PPCBase*)OpenLibrary("powerpc.library", 17)))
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
                printf("  bridge: FireStorm (prometheus.library)\n");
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
                printf("  bridge: Mediator (pci.library)\n");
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
    CloseLibrary((struct Library*)PowerPCBase);
    return rc;
}
