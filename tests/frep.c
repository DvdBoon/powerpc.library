/*
 * frep.c -- the Harrier OpenPIC's Feature Reporting Register, and what the set-up loop counted.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <devices/timer.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define OFFS_DEVICEID   0x40
#define OFFS_BRIDGEMPIC 0x4C
#define DEVICE_HARRIER  0x480BUL
#define XMPI_FREP       0x1000UL
#define FREP_RESET      0x000F0103UL
#define READS           20000UL

static int fails;

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-58s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
}

static ULONG usNow(void)
{
    struct timeval t;

    GetSysTimePPC(&t);
    return t.tv_secs * 1000000UL + t.tv_micro;
}

int main(void)
{
    ULONG dev  = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DEVICEID);
    ULONG mpic = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_BRIDGEMPIC);
    ULONG frep, key, i, t0, t1, nirq, ncpu, vid, ns, ms;
    volatile ULONG sink;

    printf("frep -- the Harrier OpenPIC's Feature Reporting Register (S5)\n\n");
    printf("  device id 0x%04lx, pp_BridgeMPIC 0x%08lx\n", dev, mpic);
    fflush(stdout);

    if (dev != DEVICE_HARRIER)
    {
        printf("\n  not a Harrier (0x480B): the loop is the Harrier's, nothing to read here\n\nSKIP\n");
        return 0;
    }

    t0  = usNow();
    key = Super();
    frep = *(volatile ULONG*)(mpic + XMPI_FREP);
    for (i = 0; i < READS; i++)
    {
        sink = *(volatile ULONG*)(mpic + XMPI_FREP);
    }
    User(key);
    t1 = usNow();

    nirq = (frep >> 16) & 0xfff;
    ncpu = (frep >> 8) & 0x1f;
    vid  = frep & 0xff;
    ns   = ((t1 - t0) * 1000UL) / READS;
    ms   = (((frep ? frep : 1) / 1000UL) * ns) / 1000UL;

    printf("\n  FREP = 0x%08lx: NIRQ %lu, NCPU %lu, VID %lu\n", frep, nirq, ncpu, vid);
    check("1 FREP is the manual's reset value", frep, FREP_RESET);
    check("2 NIRQ, FREP[27:16]", nirq, 15);

    printf("\n  the loop counted down the whole word: %lu passes; the field: %lu passes\n", frep, nirq);
    printf("  a read of FREP from here takes about %lu ns (with the MMU on, the caches off for this\n"
           "  page); %lu of them, one per pass, are at least %lu ms of every Harrier start, before\n"
           "  the end-of-interrupt writes and the loop itself, which ran with both off\n",
           ns, frep, ms);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
