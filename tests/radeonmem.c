/*
 * radeonmem.c -- ENV:sonnet/AddRadeonMem: a Radeon's memory as extra memory on a FireStorm with a Voodoo as the screen and a K1 or PCI M1.
 */

#include <exec/types.h>
#include <exec/memory.h>
#include <exec/execbase.h>
#include <exec/libraries.h>
#include <libraries/configvars.h>
#include <utility/tagitem.h>
#include <libraries/prometheus.h>
#include <dos/dos.h>
#include <dos/var.h>
#include <powerpc/powerpc.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/expansion.h>
#include <proto/prometheus.h>
#include <proto/powerpc.h>

#include <stdio.h>

struct PPCBase *PowerPCBase = NULL;
struct Library *PrometheusBase = NULL;
struct ExpansionBase *ExpansionBase = NULL;     /* the type proto/expansion.h declares */

#define VENDOR_E3B              0x0E3B
#define PROMETHEUS_FIRESTORM    0xC8
#define VENDOR_FREESCALE        0x1957
#define DEVICE_MPC8343E         0x0086
#define VENDOR_ATI              0x1002
#define VENDOR_3DFX             0x121A
#define DEVICE_VOODOO45         0x0009
#define DEVICE_VOODOO3          0x0005

/* lib/libinit.c, the RADEON_ defines and findRadeonMem */
#define RADEON_MINBAT           0x4000000UL
#define RADEON_MAXBAT           0x10000000UL
#define RADEON_WIN0             0x20000000UL
#define RADEON_MINLEN           0x100000UL
#define RADEON_MARK             0x5241444DUL
#define RADEON_HDR              64UL
#define RADEON_PRI              (-15)
#define RADEON_ATTR             (MEMF_PUBLIC | MEMF_FAST | (1UL << 13))

#define BLOCK                   0x40000UL   /* 256 KB */
#define SEED_68K                0x36384B21UL
#define SEED_PPC                0x50504321UL
#define SHOW_BAD                4

/* lib/libinit.c atiList, in its order */
static const ULONG atiList[] = { 0x5960, 0x5961, 0x5962, 0x5C63, 0x5964, 0x514C, 0x5159, 0 };

/*
 * fill (r3 = block, r4 = longwords, r5 = seed): every longword = its address XOR the seed.
 *   mtctr r4 / addi r3,r3,-4 / loop: addi r6,r3,4 / xor r7,r6,r5 / stwu r7,4(r3) / bdnz loop /
 *   sync / li r3,0 / blr
 */
static const ULONG fillCode[] =
{
    0x7C8903A6UL, 0x3863FFFCUL, 0x38C30004UL, 0x7CC72A78UL, 0x94E30004UL, 0x4200FFF4UL,
    0x7C0004ACUL, 0x38600000UL, 0x4E800020UL
};

/*
 * check (r3 = block, r4 = longwords, r5 = seed): r3 = the number of longwords whose value XOR their
 * address is not the seed.
 *   mtctr r4 / addi r3,r3,-4 / li r8,0 / loop: lwzu r7,4(r3) / xor r7,r7,r3 / cmpw r7,r5 /
 *   beq skip / addi r8,r8,1 / skip: bdnz loop / mr r3,r8 / blr
 */
static const ULONG checkCode[] =
{
    0x7C8903A6UL, 0x3863FFFCUL, 0x39000000UL, 0x84E30004UL, 0x7CE71A78UL, 0x7C072800UL,
    0x41820008UL, 0x39080001UL, 0x4200FFECUL, 0x7D034378UL, 0x4E800020UL
};

static int fails;

static void verdict(const char* what, int ok)
{
    const char* word = "ok";

    if (!ok)
    {
        fails++;
        word = "FAIL";
    }
    printf("  %-72s %s\n", what, word);
}

static const char* found(PCIBoard* b)
{
    if (b)
    {
        return "found";
    }
    return "MISSING";
}

static ULONG runFn(ULONG* fn, ULONG block, ULONG seed, LONG* err)
{
    struct PPCArgs pa;
    LONG i;

    for (i = 0; i < (LONG)(sizeof(pa) / 4); i++)
    {
        ((ULONG*)&pa)[i] = 0;
    }
    pa.PP_Code    = (APTR)fn;
    pa.PP_Regs[0] = block;          /* r3 */
    pa.PP_Regs[1] = BLOCK / 4;      /* r4 */
    pa.PP_Regs[8] = seed;           /* r5 */
    *err = RunPPC(&pa);
    return pa.PP_Regs[0];           /* r3 */
}

/* R4 and R5 for one block */
static void bothWays(const char* where, ULONG block, ULONG* fill, ULONG* check)
{
    volatile ULONG* p = (volatile ULONG*)block;
    ULONG i, bad, shown, got, want;
    LONG err;
    char line[96];

    printf("\n  %s block: 0x%08lx-0x%08lx\n", where, block, block + BLOCK - 1);

    for (i = 0; i < BLOCK / 4; i++)
    {
        p[i] = (block + 4 * i) ^ SEED_68K;
    }
    CacheClearU();
    printf("  the PPC reads it now; a crash here means the PPC has no mapping of this memory\n");
    bad = runFn(check, block, SEED_68K, &err);
    printf("  PPC read: RunPPC returned %ld, %lu wrong longwords\n", err, bad);
    sprintf(line, "R4 %s: 68k wrote, the PPC read it back right", where);
    verdict(line, (err == PPERR_SUCCESS) && (bad == 0));

    (void)runFn(fill, block, SEED_PPC, &err);
    CacheClearU();
    shown = 0;
    bad = 0;
    for (i = 0; i < BLOCK / 4; i++)
    {
        got  = p[i];
        want = (block + 4 * i) ^ SEED_PPC;
        if (got != want)
        {
            if (shown < SHOW_BAD)
            {
                printf("    0x%08lx read 0x%08lx want 0x%08lx\n", block + 4 * i, got, want);
                shown++;
            }
            bad++;
        }
    }
    printf("  68k read: RunPPC returned %ld, %lu wrong longwords\n", err, bad);
    sprintf(line, "R5 %s: the PPC wrote, the 68k read it back right", where);
    verdict(line, (err == PPERR_SUCCESS) && (bad == 0));
}

/* the library's size test (libinit.c findRadeonMem), only when the memory is not in the list */
static void probe(ULONG addr, ULONG size)
{
    volatile ULONG* mem = (volatile ULONG*)addr;
    ULONG len, r0, r1;

    printf("\n  the library's test of that memory, repeated from the 68k:\n");
    mem[0] = 0x55555555;
    mem[1] = 0xAAAAAAAA;
    CacheClearU();
    r0 = mem[0];
    r1 = mem[1];
    printf("    wrote 55555555 AAAAAAAA, read %08lx %08lx\n", r0, r1);
    mem[0] = 0xAAAAAAAA;
    mem[1] = 0x55555555;
    CacheClearU();
    r0 = mem[0];
    r1 = mem[1];
    printf("    wrote AAAAAAAA 55555555, read %08lx %08lx\n", r0, r1);

    for (len = (size >> 1); len >= 4; len >>= 1)
    {
        mem[len >> 2] = RADEON_MARK ^ len;
    }
    mem[0] = RADEON_MARK;
    CacheClearU();
    r0 = mem[0];
    printf("    marker at offset 0: wrote %08lx, read %08lx\n", RADEON_MARK, r0);
    for (len = 4; len < size; len <<= 1)
    {
        r1 = mem[len >> 2];
        if (r1 != (RADEON_MARK ^ len))
        {
            printf("    marker at offset 0x%08lx: wrote %08lx, read %08lx\n", len, RADEON_MARK ^ len, r1);
            break;
        }
    }
    printf("    tested good: 0x%08lx bytes (the library adds it from 0x%08lx)\n", len, RADEON_MINLEN);
}

static int run(void)
{
    struct ConfigDev* cd;
    PCIBoard *m1, *voodoo, *radeon = NULL;
    struct MemHeader* mh;
    ULONG base, radeonAddr = 0, radeonSize = 0, size, pciAddr, span, i;
    ULONG fBlock = 0, tBlock = 0, top;
    ULONG *fill, *check;
    UBYTE envBuf[8];
    LONG envLen;
    LONG pri = 0;
    ULONG attr = 0, lower = 0, upper = 0, mhFree = 0;

    /* as the library's doENV: one character, its low three bits 1 */
    envBuf[0] = 0;
    envLen = GetVar((STRPTR)"sonnet/AddRadeonMem", (STRPTR)envBuf, sizeof(envBuf), GVF_GLOBAL_ONLY);
    if (envLen < 0)
    {
        envBuf[0] = 0;
    }
    printf("  ENV:sonnet/AddRadeonMem: length %ld, \"%s\"\n", envLen, (char*)envBuf);
    if ((envLen != 1) || ((envBuf[0] & 7) != 1))
    {
        printf("  the library reads this as off: SetEnv sonnet/AddRadeonMem 1, then start the library again\n\nINCONCLUSIVE\n");
        return 5;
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
    for (i = 0; atiList[i]; i++)
    {
        if ((radeon = Prm_FindBoardTags(NULL, PRM_Vendor, VENDOR_ATI, PRM_Device, atiList[i], TAG_END)))
        {
            break;
        }
    }
    printf("  FireStorm base 0x%08lx; K1/M1 %s, Voodoo %s, Radeon %s\n", base,
           found(m1), found(voodoo), found(radeon));
    if (!m1 || !voodoo || !radeon)
    {
        printf("\nINCONCLUSIVE\n");
        return 5;
    }
    Prm_GetBoardAttrsTags(radeon, PRM_MemoryAddr0, (ULONG)&radeonAddr, PRM_MemorySize0, (ULONG)&radeonSize, TAG_END);
    pciAddr = radeonAddr - base;
    size = (radeonSize > RADEON_MAXBAT) ? RADEON_MAXBAT : radeonSize;
    printf("  Radeon (device 0x%04lx) memory at 0x%08lx (PCI 0x%08lx), BAR 0x%08lx\n",
           atiList[i], radeonAddr, pciAddr, radeonSize);
    if ((size < RADEON_MINBAT) || (radeonAddr & (size - 1)) || (pciAddr >= RADEON_WIN0) || ((RADEON_WIN0 - pciAddr) < size))
    {
        printf("  the library refuses this BAR: under 64 MB, not aligned to its size, or not inside PCI 0-512 MB\n");
    }

    Forbid();
    if ((mh = (struct MemHeader*)FindName(&SysBase->MemList, (STRPTR)"radeon memory")))
    {
        pri   = mh->mh_Node.ln_Pri;
        attr  = mh->mh_Attributes;
        lower = (ULONG)mh->mh_Lower;
        upper = (ULONG)mh->mh_Upper;
        mhFree = mh->mh_Free;
    }
    Permit();

    printf("\n");
    verdict("R1 the memory list has \"radeon memory\"", mh != NULL);
    if (!mh)
    {
        probe(radeonAddr, size);
        printf("\nFAIL\n");
        return 20;
    }
    printf("  priority %ld, attributes 0x%04lx, 0x%08lx-0x%08lx, 0x%08lx bytes free\n",
           pri, attr, lower, upper - 1, mhFree);
    verdict("R2 priority -15, attributes MEMF_PUBLIC|MEMF_FAST|MEMF_PPC", (pri == RADEON_PRI) && (attr == RADEON_ATTR));
    span = upper - radeonAddr;
    verdict("R3 inside the Radeon's memory, header 64 bytes, size a power of two",
            (lower == radeonAddr + RADEON_HDR) && (span >= RADEON_MINLEN) && (span <= size) && !(span & (span - 1)));

    if (!(fill = (ULONG*)AllocVec32(sizeof(fillCode), MEMF_PUBLIC | MEMF_CLEAR)) ||
        !(check = (ULONG*)AllocVec32(sizeof(checkCode), MEMF_PUBLIC | MEMF_CLEAR)))
    {
        printf("  AllocVec32 failed\n\nINCONCLUSIVE\n");
        return 5;
    }
    for (i = 0; i < sizeof(fillCode) / 4; i++)
    {
        fill[i] = fillCode[i];
    }
    for (i = 0; i < sizeof(checkCode) / 4; i++)
    {
        check[i] = checkCode[i];
    }
    CacheClearU();

    Forbid();
    fBlock = (ULONG)Allocate(mh, BLOCK);
    Permit();
    top = (upper - BLOCK) & ~7UL;
    tBlock = (ULONG)AllocAbs(BLOCK, (APTR)top);

    if (fBlock)
    {
        bothWays("bottom", fBlock, fill, check);
        Forbid();
        Deallocate(mh, (APTR)fBlock, BLOCK);
        Permit();
    }
    else
    {
        printf("\n  no 256 KB free in \"radeon memory\": R4/R5 bottom not run\n");
    }
    if (tBlock)
    {
        bothWays("top", tBlock, fill, check);
        FreeMem((APTR)tBlock, BLOCK);
    }
    else
    {
        printf("\n  the top 256 KB (0x%08lx) is in use: R4/R5 top not run\n", top);
    }

    FreeVec32(check);
    FreeVec32(fill);

    if (fails)
    {
        printf("\nFAIL\n");
        return 20;
    }
    if (!fBlock || !tBlock)
    {
        printf("\nINCONCLUSIVE\n");
        return 5;
    }
    printf("\nPASS\n");
    return 0;
}

int main(void)
{
    int rc = 5;

    printf("radeonmem -- ENV:sonnet/AddRadeonMem: the Radeon's memory as memory for the 68k and the PPC\n\n");
    if (!(PowerPCBase = (struct PPCBase*)OpenLibrary("powerpc.library", 17)))
    {
        printf("  powerpc.library 17 would not open\n\nINCONCLUSIVE\n");
        return 5;
    }
    if ((ExpansionBase = (struct ExpansionBase*)OpenLibrary("expansion.library", 37)))
    {
        if ((PrometheusBase = OpenLibrary("prometheus.library", 4)))
        {
            rc = run();
            CloseLibrary(PrometheusBase);
        }
        else
        {
            printf("  no prometheus.library\n\nINCONCLUSIVE\n");
        }
        CloseLibrary((struct Library*)ExpansionBase);
    }
    CloseLibrary((struct Library*)PowerPCBase);
    return rc;
}
