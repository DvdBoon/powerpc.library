/*
 * msgport.c -- a failed CreateMsgPortPPC gives back what it took and returns NULL.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/ports.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <powerpc/portsPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define _LVOAllocMem    -198        /* :74, d0 byteSize, d1 requirements */
#define _LVOFreeMem     -210        /* :80, a1 memoryBlock, d0 byteSize */
#define _LVOAvailMem    -216        /* :83, d1 requirements */

/* powerpc.library's 68k side: inline/powerpc_protos.h in the same directory */
#define _LVOAllocVec32  -54         /* :20, d0 memsize, d1 attributes */
#define _LVOFreeVec32   -60         /* :23, a1 memblock */

#define MEMF_PPC        (1L<<13)

#define PORT_SIZE       100         /* the library's: "li r4,0x64" before its AllocVec68K */
#define SEM_SIZE        32          /* InitSemaphorePPC's ssppc_reserved block */
#define GAP_SIZE        168         /* the port takes 160 of it; the semaphore would need 96 */
#define MAX_BLOCKS      1024
#define MEM_REQ         (MEMF_PUBLIC | MEMF_PPC)

static ULONG blk[MAX_BLOCKS];
static ULONG len[MAX_BLOCKS];

static int fails;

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

static ULONG call68k(APTR base, LONG lvo, ULONG d0, ULONG d1, ULONG a1)
{
    struct PPCArgs pa;
    LONG           i;

    for (i = 0; i < (LONG)(sizeof(pa) / 4); i++)
    {
        ((ULONG*)&pa)[i] = 0;
    }
    pa.PP_Code           = base;
    pa.PP_Offset         = lvo;
    pa.PP_Regs[PPREG_D0] = d0;
    pa.PP_Regs[PPREG_D1] = d1;
    pa.PP_Regs[PPREG_A1] = a1;
    pa.PP_Regs[PPREG_A6] = (ULONG)base;
    Run68K(&pa);
    return pa.PP_Regs[PPREG_D0];
}

static ULONG execCall(LONG lvo, ULONG d0, ULONG d1, ULONG a1)
{
    return call68k((APTR)((struct PPCBase*)PowerPCBase)->PPC_SysLib, lvo, d0, d1, a1);
}

static ULONG ppc68kCall(LONG lvo, ULONG d0, ULONG d1, ULONG a1)
{
    return call68k((APTR)PowerPCBase, lvo, d0, d1, a1);
}

int main(void)
{
    struct TaskPPC*    me = FindTaskPPC(NULL);
    struct MsgPortPPC* port;
    LONG               taken[32];
    LONG               n, i, s;
    ULONG              before, during, after, bit, bad;
    ULONG              gap, nb, largest, b, left, free1, free1L, free2, free3;
    ULONG              a32, b32, sig0, sig1, harness;
    int                real = 0;

    printf("msgport -- a failed CreateMsgPortPPC gives back what it took (W1)\n\n");

    /* PART 1, the control */
    before = me->tp_Task.tc_SigAlloc;
    port   = CreateMsgPortPPC();
    check("1  a normal CreateMsgPortPPC returns a port", (port != NULL), 1);
    if (port)
    {
        bit = 1UL << port->mp_Port.mp_SigBit;
        bad = 0;
        if ((before & bit) || !(me->tp_Task.tc_SigAlloc & bit))
        {
            bad |= 1;
        }
        if ((ULONG)port->mp_Port.mp_SigTask != (ULONG)me)
        {
            bad |= 2;
        }
        if (port->mp_Port.mp_Node.ln_Type != NT_MSGPORTPPC)
        {
            bad |= 4;
        }
        DeleteMsgPortPPC(port);
        if (me->tp_Task.tc_SigAlloc != before)
        {
            bad |= 8;
        }
        check("2  ... as it should be (bits: see the source)", bad, 0);
    }
    else
    {
        printf("  2  skipped: no port\n");
    }

    /* PART 2, every free signal taken */
    n = 0;
    while (n < 32)
    {
        if ((s = AllocSignalPPC(-1)) == -1)
        {
            break;
        }
        taken[n++] = s;
    }
    during = me->tp_Task.tc_SigAlloc;
    port   = CreateMsgPortPPC();        /* on a library without W1: freed memory, never touched */
    after  = me->tp_Task.tc_SigAlloc;
    for (i = 0; i < n; i++)
    {
        FreeSignalPPC(taken[i]);
    }

    printf("\n  %ld free signals taken\n", n);
    check("3  with every signal taken, CreateMsgPortPPC returns NULL", (ULONG)port, 0);
    check("4  ... and takes no signal", after, during);

    /* PART 3, no memory for the semaphore. Nothing is printed until the frees. */
    port    = NULL;
    harness = 0;
    nb      = 0;
    free3   = 0;
    sig0    = 0;
    sig1    = 0;

    if (!(gap = execCall(_LVOAllocMem, GAP_SIZE, MEM_REQ, 0)))
    {
        printf("\n  AllocMem(%ld) for the gap failed\n\nFAIL\n", (LONG)GAP_SIZE);
        return 20;
    }
    while (1)
    {
        if (!(largest = execCall(_LVOAvailMem, 0, MEM_REQ | MEMF_LARGEST, 0)))
        {
            break;
        }
        if (nb == MAX_BLOCKS)
        {
            harness |= 32;
            break;
        }
        if (!(b = execCall(_LVOAllocMem, largest, MEM_REQ, 0)))
        {
            break;
        }
        blk[nb] = b;
        len[nb] = largest;
        nb++;
    }
    left = execCall(_LVOAvailMem, 0, MEM_REQ, 0);
    execCall(_LVOFreeMem, GAP_SIZE, 0, gap);
    free1  = execCall(_LVOAvailMem, 0, MEM_REQ, 0);
    free1L = execCall(_LVOAvailMem, 0, MEM_REQ | MEMF_LARGEST, 0);

    /* the harness: the port's block fits in the gap, and the semaphore's then does not */
    a32 = ppc68kCall(_LVOAllocVec32, PORT_SIZE, MEMF_PUBLIC | MEMF_CLEAR, 0);
    b32 = a32 ? ppc68kCall(_LVOAllocVec32, SEM_SIZE, MEMF_PUBLIC | MEMF_CLEAR, 0) : 0;
    if (b32)
    {
        ppc68kCall(_LVOFreeVec32, 0, 0, b32);
    }
    if (a32)
    {
        ppc68kCall(_LVOFreeVec32, 0, 0, a32);
    }
    free2 = execCall(_LVOAvailMem, 0, MEM_REQ, 0);

    if (left)
    {
        harness |= 1;
    }
    if ((free1 != GAP_SIZE) || (free1L != GAP_SIZE))
    {
        harness |= 2;
    }
    if (!a32)
    {
        harness |= 4;
    }
    if (b32)
    {
        harness |= 8;
    }
    if (free2 != GAP_SIZE)
    {
        harness |= 16;
    }

    if (!harness)
    {
        sig0  = me->tp_Task.tc_SigAlloc;
        port  = CreateMsgPortPPC();
        free3 = execCall(_LVOAvailMem, 0, MEM_REQ, 0);
        sig1  = me->tp_Task.tc_SigAlloc;
        if (port)
        {
            if (port->mp_Port.mp_Node.ln_Type == NT_MSGPORTPPC)
            {
                real = 1;                   /* something freed PPC memory meanwhile */
                DeleteMsgPortPPC(port);
            }
            else
            {
                ppc68kCall(_LVOFreeVec32, 0, 0, (ULONG)port);  /* the unfinished port */
            }
        }
    }

    for (i = 0; i < (LONG)nb; i++)
    {
        execCall(_LVOFreeMem, len[i], 0, blk[i]);
    }

    printf("\n  %lu chunks of PPC memory taken, the gap %lu bytes (largest %lu)\n",
           nb, free1, free1L);
    check("5  the harness for 6-8 holds (bits: see the source)", harness, 0);
    if (harness)
    {
        printf("  6-8 skipped: the setup did not hold\n");
    }
    else
    {
        if (real)
        {
            printf("  the call in 6 SUCCEEDED: something freed PPC memory meanwhile;\n"
                   "  run it again on a quiet machine\n");
        }
        check("6  with no memory for its semaphore, CreateMsgPortPPC returns NULL", (ULONG)port, 0);
        check("7  ... and gives the port's memory back", free3, GAP_SIZE);
        check("8  ... and gives its signal back", sig1, sig0);
    }

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
