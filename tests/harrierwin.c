/*
 * harrierwin.c -- a 68k program: the windows through which the 68k sees the RAM of a Harrier, behind openpci.library.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <libraries/openpci.h>
#include <libraries/prometheus.h>
#include <powerpc/powerpc.h>
#include <proto/exec.h>
#include <proto/openpci.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>
#include <string.h>

#define MB              0x100000UL
#define VENDOR_MOTOROLA 0x1057
#define DEVICE_HARRIER  0x480B
#define ANY_ID          0xFFFF          /* pci_find_device: every card, as PPCInit uses it */

/* the Harrier's configuration registers; the names are lib/constants.h's */
#define PCFS_ITBAR(n)   (0x14 + 4 * (n))
#define PCFS_ITOFSZ(n)  (0x48 + 8 * (n))
#define PCFS_ITAT(n)    (0x4C + 8 * (n))
#define ITAT_ENA        0x80UL

#define WINDOWS         3               /* inbound windows 1 to 3 */
#define STEP            (8 * MB)
#define PLACES          80
#define LINE            32              /* a cache line of the PPC */

struct PPCBase* PowerPCBase = NULL;
struct Library* OpenPciBase = NULL;

static int fails;

/* "addi r3,r3,1", "blr" */
static const ULONG addCode[2] = { 0x38630001UL, 0x4E800020UL };

/* r3 = address, r4 = a new word for it; gives the old one. Nothing of it stays in the data cache. */
static const ULONG swapCode[] =
{
    0x7C0018ACUL,       /* dcbf  0,r3     */
    0x7C0004ACUL,       /* sync           */
    0x80A30000UL,       /* lwz   r5,0(r3) */
    0x90830000UL,       /* stw   r4,0(r3) */
    0x7C0018ACUL,       /* dcbf  0,r3     */
    0x7C0004ACUL,       /* sync           */
    0x7CA32B78UL,       /* mr    r3,r5    */
    0x4E800020UL        /* blr            */
};

struct Window
{
    ULONG at, size, ram;                /* where the 68k sees it, and which part of the RAM it shows */
};

struct Place
{
    ULONG at;
    APTR  block;                        /* what to give back, NULL for the second word of a block */
    ULONG size;
};

static struct Window windows[WINDOWS];
static int           windowCount;
static struct Place  places[PLACES];
static int           placeCount;

static void check(const char* what, ULONG got, ULONG want)
{
    const char* verdict = "ok";

    if (got != want)
    {
        verdict = "FAIL";
        fails++;
    }
    printf("  %-58s got 0x%08lx want 0x%08lx  %s\n", what, got, want, verdict);
}

static ULONG attribute(struct pci_dev* dev, ULONG tag)
{
    struct TagItem tags[2];
    ULONG          value = 0;

    tags[0].ti_Tag  = tag;
    tags[0].ti_Data = (ULONG)&value;
    tags[1].ti_Tag  = TAG_DONE;
    tags[1].ti_Data = 0;
    GetBoardAttrsA(dev, tags);

    return value;
}

/* ---- what the machine is ---- */

static void showLibrary(const char* name)
{
    struct Library* lib;

    Forbid();
    lib = (struct Library*)FindName(&SysBase->LibList, (STRPTR)name);
    Permit();

    if (lib)
    {
        printf("  %-20s %d.%d\n", name, (int)lib->lib_Version, (int)lib->lib_Revision);
    }
}

static void showCards(void)
{
    struct pci_dev* dev = NULL;
    ULONG           bar, address, size, vendor, device;

    while ((dev = pci_find_device(ANY_ID, ANY_ID, dev)))
    {
        vendor = pci_read_config_word(0, dev);
        device = pci_read_config_word(2, dev);
        printf("  card %04lx:%04lx\n", vendor, device);

        for (bar = 0; bar < 6; bar++)
        {
            address = attribute(dev, PRM_MemoryAddr0 + bar);
            size    = attribute(dev, PRM_MemorySize0 + bar);
            if (size)
            {
                printf("    BAR%lu at %08lx, size %08lx\n", bar, address, size);
            }
        }
    }
}

/* The largest piece without a gap of what PPCInit set aside in BAR 2, 4 and 5. */
static ULONG setAside(struct pci_dev* card)
{
    static const UBYTE bars[3] = { 2, 4, 5 };
    ULONG start[3], size[3], run, best = 0;
    int   i, j, turn;

    for (i = 0; i < 3; i++)
    {
        start[i] = attribute(card, PRM_MemoryAddr0 + bars[i]);
        size[i]  = attribute(card, PRM_MemorySize0 + bars[i]);
    }
    for (i = 0; i < 3; i++)
    {
        run = size[i];
        for (turn = 0; turn < 2; turn++)
        {
            for (j = 0; j < 3; j++)
            {
                if (run && size[j] && (start[j] == start[i] + run))
                {
                    run += size[j];
                }
            }
        }
        if (run > best)
        {
            best = run;
        }
    }
    return best;
}

/* The windows as the card has them now. */
static ULONG readWindows(struct pci_dev* card, ULONG offset)
{
    ULONG total = 0;
    ULONG attributes, base, where;
    int   n;

    for (n = 1; n <= WINDOWS; n++)
    {
        attributes = pci_read_config_long(PCFS_ITAT(n), card);
        base       = pci_read_config_long(PCFS_ITBAR(n), card);
        where      = pci_read_config_long(PCFS_ITOFSZ(n), card);

        if (attributes & ITAT_ENA)
        {
            windows[windowCount].at   = (base & 0xFFFFFFF0UL) + offset;
            windows[windowCount].size = 4096UL << (where & 0x1F);
            windows[windowCount].ram  = where & 0xFFFF0000UL;
            printf("  window %d at %08lx, %4lu MB, on the RAM from %08lx\n", n, windows[windowCount].at,
                   windows[windowCount].size / MB, windows[windowCount].ram);
            total += windows[windowCount].size;
            windowCount++;
        }
        else
        {
            printf("  window %d is off\n", n);
        }
    }
    return total;
}

static struct MemHeader* ppcMemory(void)
{
    struct MemHeader* mh;

    Forbid();
    mh = (struct MemHeader*)FindName(&SysBase->MemList, (STRPTR)"ppc memory");
    Permit();

    return mh;
}

/* ---- both CPUs at the same address ---- */

static ULONG ppcSwap(ULONG* code, ULONG at, ULONG value)
{
    struct PPCArgs args;

    memset(&args, 0, sizeof(args));
    args.PP_Code    = (APTR)code;
    args.PP_Regs[0] = at;
    args.PP_Regs[1] = value;
    RunPPC(&args);

    return args.PP_Regs[0];
}

/* Free memory at this address becomes ours: one line of the cache, or one on each side of it. */
static int take(ULONG at, int bothSides)
{
    ULONG start = bothSides ? at - LINE : at;
    ULONG size  = bothSides ? 2 * LINE : LINE;
    APTR  block;

    if ((placeCount + 2 > PLACES) || (!(block = AllocAbs(size, (APTR)start))))
    {
        return 0;
    }
    places[placeCount].at    = bothSides ? at - 4 : at;
    places[placeCount].block = block;
    places[placeCount].size  = size;
    placeCount++;
    if (bothSides)
    {
        places[placeCount].at    = at;
        places[placeCount].block = NULL;
        placeCount++;
    }
    return 1;
}

static ULONG wordFor(ULONG at)
{
    return at ^ 0x3C5A0000UL;           /* another one for every address */
}

static void takePlaces(void)
{
    char  what[80];
    ULONG at;
    int   n, found;

    for (n = 0; n < windowCount; n++)
    {
        found = 0;
        for (at = windows[n].at + STEP / 2; at < windows[n].at + windows[n].size; at += STEP)
        {
            found += take(at, 0);
        }
        sprintf(what, "P1 window %d has free memory to try (%d places)", n + 1, found);
        check(what, found > 0, 1);

        if (n)
        {
            sprintf(what, "P1 the place where it begins, %08lx, is free", windows[n].at);
            check(what, take(windows[n].at, 1), 1);
        }
    }
}

static void bothSides(ULONG* code)
{
    ULONG got, bad;
    int   i;

    for (i = 0; i < placeCount; i++)
    {
        *(volatile ULONG*)places[i].at = wordFor(places[i].at);
    }
    CacheClearU();

    for (i = 0, bad = 0; i < placeCount; i++)
    {
        got = ppcSwap(code, places[i].at, ~wordFor(places[i].at));
        if (got != wordFor(places[i].at))
        {
            if (bad++ < 4)
            {
                printf("    at %08lx the 68k wrote %08lx and the PPC reads %08lx\n", places[i].at, wordFor(places[i].at), got);
            }
        }
    }
    check("P2 places where the PPC does not read what the 68k wrote", bad, 0);
    CacheClearU();

    for (i = 0, bad = 0; i < placeCount; i++)
    {
        got = *(volatile ULONG*)places[i].at;
        if (got != ~wordFor(places[i].at))
        {
            if (bad++ < 4)
            {
                printf("    at %08lx the PPC wrote %08lx and the 68k reads %08lx\n", places[i].at, ~wordFor(places[i].at), got);
            }
        }
    }
    check("P3 places where the 68k does not read what the PPC wrote", bad, 0);
}

static void giveBack(void)
{
    int i;

    for (i = 0; i < placeCount; i++)
    {
        if (places[i].block)
        {
            FreeMem(places[i].block, places[i].size);
        }
    }
}

static void test(struct pci_dev* card, ULONG* addFn, ULONG* swapFn)
{
    struct MemHeader* mh = ppcMemory();
    ULONG             total, gaps = 0, ramGaps = 0;
    ULONG             first, last, inside;
    int               n;

    printf("\nThe windows:\n");
    check("H1 RunPPC into a function of ours: r3", ppcSwap(addFn, 41, 0), 42);
    total = readWindows(card, attribute(card, PRM_PCIToHostOffset));

    if ((!windowCount) || (!mh))
    {
        fails++;
        printf("  no window is on, or exec has no PPC memory   FAIL\n");
        return;
    }
    for (n = 1; n < windowCount; n++)
    {
        gaps    += (windows[n].at != windows[n - 1].at + windows[n - 1].size) ? 1 : 0;
        ramGaps += (windows[n].ram != windows[n - 1].ram + windows[n - 1].size) ? 1 : 0;
    }
    check("W1 the part of the RAM where window 1 begins", windows[0].ram, 0);
    check("W2 windows that do not begin where the last one ends", gaps, 0);
    check("W3 the same in the RAM", ramGaps, 0);
    check("W4 bytes in the windows, of what PPCInit set aside", total, setAside(card));

    first  = (ULONG)mh->mh_Lower;
    last   = (ULONG)mh->mh_Upper;
    inside = ((first >= windows[0].at) && (last <= windows[0].at + total)) ? 1 : 0;
    printf("  exec's PPC memory: %08lx to %08lx, %lu bytes free\n", first, last, mh->mh_Free);
    check("W5 it lies inside the windows", inside, 1);
    fflush(stdout);

    if (fails)
    {
        printf("  the rest is left out: it writes to memory, and the windows are not right\n");
        return;
    }

    printf("\nBoth CPUs at the same address:\n");
    takePlaces();
    fflush(stdout);
    bothSides(swapFn);
    giveBack();
}

int main(void)
{
    struct pci_dev* card = NULL;
    ULONG*          addFn;
    ULONG*          swapFn;
    ULONG           i, total;
    int             result = 5;

    printf("harrierwin -- the windows on the RAM of a Harrier, behind openpci.library\n\n");

    if (!(PowerPCBase = (struct PPCBase*)OpenLibrary("powerpc.library", 15)))
    {
        printf("powerpc.library would not open\n\nFAIL\n");
        return 20;
    }
    showLibrary("powerpc.library");
    showLibrary("openpci.library");

    addFn  = (ULONG*)AllocVec32(sizeof(addCode), MEMF_PUBLIC | MEMF_CLEAR);
    swapFn = (ULONG*)AllocVec32(sizeof(swapCode), MEMF_PUBLIC | MEMF_CLEAR);

    Forbid();
    i = (FindName(&SysBase->LibList, (STRPTR)"openpci.library")) ? 1 : 0;
    Permit();

    if ((!addFn) || (!swapFn))
    {
        printf("AllocVec32 failed\n\nFAIL\n");
        result = 20;
    }
    else if ((!i) || (!(OpenPciBase = OpenLibrary("openpci.library", 0))))
    {
        printf("openpci.library is not in use: nothing to test here\n");
    }
    else
    {
        for (i = 0; i < sizeof(addCode) / 4; i++)
        {
            addFn[i] = addCode[i];
        }
        for (i = 0; i < sizeof(swapCode) / 4; i++)
        {
            swapFn[i] = swapCode[i];
        }
        CacheClearU();

        showCards();
        card = pci_find_device(VENDOR_MOTOROLA, DEVICE_HARRIER, NULL);

        if (!card)
        {
            printf("no Harrier: nothing to test here\n");
        }
        else
        {
            test(card, addFn, swapFn);
            total = 0;
            for (i = 0; i < (ULONG)windowCount; i++)
            {
                total += windows[i].size / MB;
            }
            result = fails ? 20 : 0;
            if (fails)
            {
                printf("\n%d checks failed\nFAIL\n", fails);
            }
            else
            {
                printf("\n%lu MB of the RAM, windows in use: %d\nPASS\n", total, windowCount);
            }
        }
        CloseLibrary(OpenPciBase);
    }

    if (swapFn)
    {
        FreeVec32(swapFn);
    }
    if (addFn)
    {
        FreeVec32(addFn);
    }
    CloseLibrary((struct Library*)PowerPCBase);

    return result;
}
