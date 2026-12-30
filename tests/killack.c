/*
 * killack.c -- the K1's message interrupt is acknowledged before the queue is read.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <devices/timer.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define _LVOAllocMem    -198
#define _LVOFreeMem     -210
#define _LVOCacheClearU -636

#define CODE_LONGS      2
#define CODE_BLOCK      8

#define ROUNDS          1000UL

/* the card: pp_DeviceID and pp_BridgeConfig in the library's base (lib/libstructs.h: 0x40 as tests/frep, the next longword 0x44) */
#define OFFS_DEVICEID   0x40
#define OFFS_BRIDGECFG  0x44
#define DEVICE_MPC107   0x0004UL
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL
#define DEVICE_HARRIER  0x480BUL

#define IMMR_IMR0       0x8050UL

/* the K1's routine, as 68k words: 2081  4EAE FF94  4E75 */
static const ULONG code68kK1[CODE_LONGS] =
{
    0x20814EAEUL, 0xFF944E75UL
};

/* the PCIe M1's routine: 4EAE FF94  4E75 4E71 (jsr -108(a6), rts, nop) */
static const ULONG code68kPex[CODE_LONGS] =
{
    0x4EAEFF94UL, 0x4E754E71UL
};

/* ackHandler's three longwords: calls, set, seen */
static volatile ULONG g_obs[3];

extern ULONG ackHandler(struct XContext* xc);
extern ULONG ackHandlerPex(struct XContext* xc);

static const char* cardName(ULONG dev)
{
    if (dev == DEVICE_HARRIER)  { return "Harrier"; }
    if (dev == DEVICE_MPC107)   { return "MPC107"; }
    if (dev == DEVICE_MPC8343E) { return "MPC8343E (K1 or PCI M1)"; }
    if (dev == DEVICE_MPC8314E) { return "MPC8314E (PCIe M1)"; }
    return "not known";
}

static void clearArgs(struct PPCArgs* pa)
{
    LONG i;

    for (i = 0; i < (LONG)(sizeof(*pa) / 4); i++)
    {
        ((ULONG*)pa)[i] = 0;
    }
}

static ULONG usNow(void)
{
    struct timeval t;

    GetSysTimePPC(&t);
    return t.tv_secs * 1000000UL + t.tv_micro;
}

/* one 68k library call: PP_Code the base, a6 the base as well (tests/README, the second rule) */
static ULONG libcall(APTR base, LONG lvo, ULONG d0, ULONG d1, ULONG a1)
{
    struct PPCArgs pa;

    clearArgs(&pa);
    pa.PP_Code           = base;
    pa.PP_Offset         = lvo;
    pa.PP_Regs[PPREG_A6] = (ULONG)base;
    pa.PP_Regs[PPREG_D0] = d0;
    pa.PP_Regs[PPREG_D1] = d1;
    pa.PP_Regs[PPREG_A1] = a1;
    Run68K(&pa);
    return pa.PP_Regs[PPREG_D0];
}

int main(void)
{
    struct Library* sysBase = (struct Library*)((struct PPCBase*)PowerPCBase)->PPC_SysLib;
    struct PPCArgs  pa;
    struct TagItem  ti[6];
    ULONG dev = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DEVICEID);
    ULONG cfg = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_BRIDGECFG);
    ULONG block, i, t0, us = 0, calls, set, seen;
    APTR  lock = NULL;
    int   broken = 0;
    int   pex = (dev == DEVICE_MPC8314E);
    const char*  flag = pex ? "IMB" : "IM0I";
    const ULONG* code = pex ? code68kPex : code68kK1;

    printf("killack -- the Killer cards' message interrupt is acknowledged before the queue is read (Q5)\n\n");
    printf("  card: %s, device id 0x%04lx, the card's registers at 0x%08lx\n", cardName(dev), dev, cfg);
    fflush(stdout);

    if ((dev != DEVICE_MPC8343E) && (!pex))
    {
        printf("  this check is for the K1, the PCI M1 (the MPC8343E) and the PCIe M1 (the MPC8314E):\n"
               "  the Harrier and the MPC107 have no IM0I or IMB\n"
               "\nINCONCLUSIVE\n");
        return 5;
    }
    if ((!pex) && (!cfg))
    {
        printf("  pp_BridgeConfig reads 0 at base + 0x44: the offset is not what this program was written for\n"
               "\nINCONCLUSIVE\n");
        return 5;
    }

    block = libcall(sysBase, _LVOAllocMem, CODE_BLOCK, MEMF_PUBLIC | MEMF_CLEAR, 0);
    if (!block)
    {
        printf("  AllocMem on the 68k side failed\n\nFAIL\n");
        return 20;
    }
    for (i = 0; i < CODE_LONGS; i++)
    {
        ((volatile ULONG*)block)[i] = code[i];          /* ordinary stores: the block is PPC RAM */
    }
    libcall(sysBase, _LVOCacheClearU, 0, 0, 0);

    ti[0].ti_Tag  = EXCATTR_CODE;
    ti[0].ti_Data = pex ? (ULONG)&ackHandlerPex : (ULONG)&ackHandler;
    ti[1].ti_Tag  = EXCATTR_DATA;
    ti[1].ti_Data = (ULONG)g_obs;                       /* r2 on entry: the three longwords */
    ti[2].ti_Tag  = EXCATTR_EXCID;
    ti[2].ti_Data = EXCF_INTERRUPT;
    ti[3].ti_Tag  = EXCATTR_FLAGS;
    ti[3].ti_Data = EXCF_GLOBAL | EXCF_SMALLCONTEXT;
    ti[4].ti_Tag  = EXCATTR_PRI;
    ti[4].ti_Data = 0;
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;
    lock = SetExcHandler(ti);
    if (!lock)
    {
        printf("  SetExcHandler failed\n");
        broken = 1;
    }

    /*
     * Everything from here to "cleanup" leaves through that label: a handler
     * still registered when this program ends points into freed memory.
     */
    if (!broken)
    {
        t0 = usNow();
        for (i = 0; i < ROUNDS; i++)
        {
            clearArgs(&pa);
            pa.PP_Code           = (APTR)block;
            pa.PP_Offset         = 0;
            pa.PP_Regs[PPREG_A6] = (ULONG)PowerPCBase;
            if (!pex)
            {
                pa.PP_Regs[PPREG_A0] = cfg + IMMR_IMR0;
                pa.PP_Regs[PPREG_D1] = 1;
            }
            if (Run68K(&pa) != PPERR_SUCCESS)
            {
                printf("  Run68K of the routine failed in round %lu\n", i);
                broken = 1;
                break;
            }
        }
        us = usNow() - t0;
    }

    /* cleanup */
    if (lock)
    {
        RemExcHandler(lock);
    }
    libcall(sysBase, _LVOFreeMem, CODE_BLOCK, 0, block);

    if (broken)
    {
        printf("\nFAIL\n");
        return 20;
    }

    calls = g_obs[0];
    set   = g_obs[1];
    seen  = g_obs[2];
    printf("  %lu rounds in %lu ms: the handler ran %lu times; %s was set in the status register at %lu of those calls;\n"
           "  the bits of the status register seen over all calls: 0x%08lx\n",
           ROUNDS, us / 1000UL, calls, flag, set, seen);

    /* check 0 (control) */
    if ((calls * 2) < ROUNDS)
    {
        printf("  control: fewer than half of the rounds reached the handler as an interrupt "
               "(CausePPCInterrupt does not arrive on this card: E9)\n\nINCONCLUSIVE\n");
        return 5;
    }
    printf("  ok    %lu of %lu rounds reached the handler as an EXCF_INTERRUPT\n", calls, ROUNDS);

    /* check 1 (Q5): IM0I already acknowledged when the handlers run */
    if ((set * 10) > calls)
    {
        printf("  FAIL  %s was still set when the EXCF_INTERRUPT handlers ran, in %lu of %lu calls: "
               "the interrupt is acknowledged after the queue is drained (Q5)\n", flag, set, calls);
        printf("\nFAIL\n");
        return 20;
    }
    printf("  ok    %s was set at only %lu of %lu calls: the interrupt is acknowledged before the queue is read\n",
           flag, set, calls);

    printf("\nPASS\n");
    return 0;
}
