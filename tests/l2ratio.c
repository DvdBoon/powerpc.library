/*
 * l2ratio.c -- the L2 clock divider that the library programs, and a run of the L2 at it.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

/* this library's own GetInfo tags: lib/constants.h */
#ifndef GETINFO_L2STATE
#define GETINFO_L2STATE     0x8010200AUL
#endif
#ifndef GETINFO_L2SIZE
#define GETINFO_L2SIZE      0x8010200CUL
#endif

#define OFFS_DEVICEID       0x40            /* pp_DeviceID */
#define OFFS_CPUINFO        0x84            /* pp_CPUInfo: the PVR */
#define OFFS_L2SIZE         0x6C            /* pp_L2Size: what the board has */
#define OFFS_CURL2SIZE      0x70            /* pp_CurrentL2Size: what is on */
#define OFFS_L2STATE        0x74            /* pp_L2State: L2CR as the kernel last read it */

#define DEVICE_MPC107       0x0004UL
#define DEVICE_MPC8343E     0x0086UL
#define DEVICE_MPC8314E     0x00B6UL
#define DEVICE_HARRIER      0x480BUL

/* L2CR, lib/constants.h */
#define L2CR_L2E            0x80000000UL
#define L2CR_L2SIZ          0x30000000UL    /* bits 2-3 */
#define L2CR_L2CLK          0x0E000000UL    /* bits 4-6 */
#define L2CR_L2RAM          0x01800000UL    /* bits 7-8 */
#define L2CR_L2I            0x00200000UL    /* bit 10 */
#define L2CR_L2WT           0x00080000UL    /* bit 12 */
#define L2CR_TS             0x00040000UL    /* bit 13 */
#define L2CR_L2IP           0x00000001UL    /* bit 31 */

#define STRESS_BYTES        0xC0000UL       /* 768 KB */
#define STRESS_PASSES       300
#define KEEP_BAD            4

static int fails;

static ULONG baseWord(ULONG off)
{
    return *(volatile ULONG*)((ULONG)PowerPCBase + off);
}

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-62s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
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

static const char* ratioName(ULONG clk)
{
    switch (clk)
    {
        case 0x00000000UL: return "stopped (the DLL is off)";
        case 0x02000000UL: return "/1";
        case 0x04000000UL: return "/1.5";
        case 0x08000000UL: return "/2";
        case 0x0A000000UL: return "/2.5";
        case 0x0C000000UL: return "/3";
        case 0x0E000000UL: return "/4";
    }
    return "reserved";
}

static ULONG wantedClock(ULONG n)
{
    if (n == 1)
    {
        return 0x02000000UL;
    }
    if (n == 2)
    {
        return 0x04000000UL;
    }
    if (n == 3)
    {
        return 0x08000000UL;
    }
    if (n == 4)
    {
        return 0x0A000000UL;
    }
    return 0x0C000000UL;
}

static ULONG sizeOfField(ULONG siz)
{
    if (siz == 0x10000000UL)
    {
        return 0x40000UL;       /* 256 KB */
    }
    if (siz == 0x20000000UL)
    {
        return 0x80000UL;       /* 512 KB */
    }
    if (siz == 0x30000000UL)
    {
        return 0x100000UL;      /* 1 MB */
    }
    return 0x200000UL;          /* 00: 2 MB, the MPC7400 and the MPC7410 (MPC7410UM PDF p. 110) */
}

static ULONG pattern(ULONG i, ULONG seed)
{
    return ((i + 1) * 0x9E3779B9UL) ^ seed;
}

int main(int argc, char** argv)
{
    ULONG memDiv = 0, dev, cpu, size, l2cr, clk, bad = 0, i, n, pass, seed;
    ULONG badAt[KEEP_BAD], badGot[KEEP_BAD], badWant[KEEP_BAD];
    volatile ULONG* buf;

    printf("l2ratio -- the L2 clock divider and the L2 at it (L7)\n\n");

    if ((argc > 1) && (argv[1][0] >= '0') && (argv[1][0] <= '9'))
    {
        char* s = argv[1];

        while ((*s >= '0') && (*s <= '9'))
        {
            memDiv = (memDiv * 10) + (ULONG)(*s - '0');
            s++;
        }
    }

    dev  = baseWord(OFFS_DEVICEID);
    cpu  = baseWord(OFFS_CPUINFO);
    size = getInfo1(GETINFO_L2SIZE);
    printf("  card 0x%04lx, CPU 0x%08lx, L2 size 0x%lx; ENV:sonnet/SetCMemDiv taken as %lu\n",
           dev, cpu, size, memDiv);

    if ((dev != DEVICE_MPC107) && (dev != DEVICE_MPC8343E) && (dev != DEVICE_MPC8314E) &&
        (dev != DEVICE_HARRIER))
    {
        printf("  the card at base + 0x40 is not one this program knows: the offsets are those of another\n"
               "  layout of the library base\n\nINCONCLUSIVE\n");
        return 5;
    }
    if (((dev != DEVICE_HARRIER) && (dev != DEVICE_MPC107)) || ((cpu >> 24) == 0x70) || (size == 0))
    {
        printf("  harness: the library programs the L2 clock only of a Harrier with a CPU other than a\n"
               "  750FX, and of an MPC107 card, and only if there is an L2: nothing here to check\n\nINCONCLUSIVE\n");
        return 5;
    }
    if ((baseWord(OFFS_L2SIZE) != size) || (baseWord(OFFS_CURL2SIZE) != size))
    {
        printf("  harness: the words at 0x6C (0x%lx) and 0x70 (0x%lx) are not the size GetInfo reports: the\n"
               "  offsets are not those of this library's base\n\nINCONCLUSIVE\n",
               baseWord(OFFS_L2SIZE), baseWord(OFFS_CURL2SIZE));
        return 5;
    }

    /* the state as the kernel last read it; the new library reads it at the GetInfo call */
    getInfo1(GETINFO_L2STATE);
    l2cr = baseWord(OFFS_L2STATE);
    clk  = l2cr & L2CR_L2CLK;
    printf("  L2CR 0x%08lx: L2E %lu, size field %s, divider %s, RAM type %lu, write-through %lu,\n"
           "  test support %lu, invalidate %lu, invalidate in progress %lu\n\n",
           l2cr, (l2cr & L2CR_L2E) ? 1UL : 0UL,
           (sizeOfField(l2cr & L2CR_L2SIZ) == 0x100000UL) ? "1 MB" :
           (sizeOfField(l2cr & L2CR_L2SIZ) == 0x80000UL) ? "512 KB" :
           (sizeOfField(l2cr & L2CR_L2SIZ) == 0x40000UL) ? "256 KB" : "2 MB",
           ratioName(clk), (l2cr & L2CR_L2RAM) >> 23, (l2cr & L2CR_L2WT) ? 1UL : 0UL,
           (l2cr & L2CR_TS) ? 1UL : 0UL, (l2cr & L2CR_L2I) ? 1UL : 0UL,
           (l2cr & L2CR_L2IP) ? 1UL : 0UL);

    check("R1 L2E is set", (l2cr & L2CR_L2E) ? 1UL : 0UL, 1);
    check("R2 the L2CLK field is the divider that SetCMemDiv asks for", clk, wantedClock(memDiv & 0xFF));
    check("R3 test support and invalidate are clear", l2cr & (L2CR_TS | L2CR_L2I), 0);
    check("R4 the size field of L2CR is the size GetInfo reports", sizeOfField(l2cr & L2CR_L2SIZ), size);

    /* R5: the L2 at that divider holds data */
    buf = (volatile ULONG*)AllocVecPPC(STRESS_BYTES, MEMF_PUBLIC | MEMF_CLEAR, 32);
    if (!buf)
    {
        printf("\n  R5: AllocVecPPC(0x%lx) failed\n\nFAIL\n", STRESS_BYTES);
        return 20;
    }
    n    = STRESS_BYTES / 4;
    seed = 0x13579BDFUL;
    printf("\n  R5: 768 KB written and read back %d times (a new pattern every fourth pass) ...\n", STRESS_PASSES);
    fflush(stdout);

    for (i = 0; i < n; i++)
    {
        buf[i] = pattern(i, seed);
    }
    for (pass = 0; pass < STRESS_PASSES; pass++)
    {
        if ((pass & 3) == 3)
        {
            seed += 0x01010101UL;
            for (i = 0; i < n; i++)
            {
                buf[i] = pattern(i, seed);
            }
        }
        for (i = 0; i < n; i++)
        {
            ULONG got = buf[i];
            ULONG want = pattern(i, seed);

            if (got != want)
            {
                if (bad < KEEP_BAD)
                {
                    badAt[bad]   = i;
                    badGot[bad]  = got;
                    badWant[bad] = want;
                }
                bad++;
                buf[i] = want;      /* put the long right, so that one bad one is counted once */
            }
        }
    }
    FreeVecPPC((APTR)buf);

    for (i = 0; (i < bad) && (i < KEEP_BAD); i++)
    {
        printf("  wrong long at index %lu: read 0x%08lx, wanted 0x%08lx\n", badAt[i], badGot[i], badWant[i]);
    }
    check("R5 wrong longs read in the data check", bad, 0);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
