/*
 * getcpu.c -- does GetCPU know the CPU that GetInfo knows?
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define _LVOGetCPU      -42

/* the card: pp_DeviceID in the library's base, as tests/rtbreak reads it */
#define OFFS_DEVICEID   0x40
#define DEVICE_MPC107   0x0004UL
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL
#define DEVICE_HARRIER  0x480BUL

/* the e300 cores, lib/constants.h ID_MPC834X and ID_MPC831X */
#define PVR_E300C1      0x8083UL
#define PVR_E300C3      0x8085UL

static const char* card(ULONG dev)
{
    if (dev == DEVICE_MPC8343E) { return "MPC8343E (K1 or PCI M1)"; }
    if (dev == DEVICE_MPC8314E) { return "MPC8314E (PCIe M1)"; }
    if (dev == DEVICE_HARRIER)  { return "Harrier"; }
    if (dev == DEVICE_MPC107)   { return "MPC107"; }
    return "not known";
}

/* the name of a CPU answer, for the printout */
static const char* cpuName(ULONG f)
{
    if (f == 0)         { return "0, an unknown CPU"; }
    if (f & CPUF_603E)  { return "CPUF_603E"; }
    if (f & CPUF_G3)    { return "CPUF_G3"; }
    if (f & CPUF_G4)    { return "CPUF_G4 (the G4 bit)"; }
    return "another flag";
}

static void clearArgs(struct PPCArgs* pa)
{
    LONG i;

    for (i = 0; i < (LONG)(sizeof(*pa) / 4); i++)
    {
        ((ULONG*)pa)[i] = 0;
    }
}

static ULONG getInfo1(ULONG tag)
{
    struct TagItem ti[2];

    ti[0].ti_Tag  = tag;
    ti[0].ti_Data = 0xDEADBEEFUL;
    ti[1].ti_Tag  = TAG_END;
    ti[1].ti_Data = 0;
    GetInfo(ti);
    return ti[0].ti_Data;
}

int main(void)
{
    struct PPCArgs pa;
    ULONG dev = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DEVICEID);
    ULONG pvr, info, cpu, version, common;
    const char* infoName;
    const char* cpuText;
    int   e300, agree;

    printf("getcpu -- does GetCPU know the CPU that GetInfo knows (C9)\n\n");
    printf("  card: %s, device id 0x%04lx\n", card(dev), dev);

    pvr     = getInfo1(GETINFO_PVR);
    info    = getInfo1(GETINFO_CPU);
    version = pvr >> 16;

    clearArgs(&pa);
    pa.PP_Code           = (APTR)PowerPCBase;
    pa.PP_Offset         = _LVOGetCPU;
    pa.PP_Regs[PPREG_A6] = (ULONG)PowerPCBase;
    if (Run68K(&pa) != PPERR_SUCCESS)
    {
        printf("  Run68K of GetCPU failed\n\nFAIL\n");
        return 20;
    }
    cpu = pa.PP_Regs[PPREG_D0];

    infoName = cpuName(info);
    cpuText  = cpuName(cpu);
    printf("  GetInfo(GETINFO_PVR)  0x%08lx (upper half 0x%04lx)\n", pvr, version);
    printf("  GetInfo(GETINFO_CPU)  0x%08lx, %s\n", info, infoName);
    printf("  GetCPU()              0x%08lx, %s\n", cpu, cpuText);

    e300 = 0;
    if ((version == PVR_E300C1) || (version == PVR_E300C3))
    {
        e300 = 1;
    }
    if (e300)
    {
        if (cpu == CPUF_603E)
        {
            printf("\n  an e300 core: GetCPU answers CPUF_603E, as GetInfo does\n\nPASS\n");
            return 0;
        }
        printf("\n  an e300 core: GetCPU should answer CPUF_603E (0x%08lx), as GetInfo does\n\nFAIL\n", (ULONG)CPUF_603E);
        return 20;
    }

    common = cpu & info;
    agree  = 0;
    if (common || ((cpu == 0) && (info == 0)))
    {
        agree = 1;
    }
    if (!agree)
    {
        printf("\n  not an e300 core, and the two calls name different CPUs\n\nFAIL\n");
        return 20;
    }
    printf("\n  not an e300 core, so the C9 check does not apply; the two calls agree (bits in common 0x%08lx)\n\nINCONCLUSIVE\n", common);
    return 5;
}
