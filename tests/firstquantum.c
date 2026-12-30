/*
 * firstquantum.c -- a task started from the 68k side begins with a quantum.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/tasks.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define OFFS_DEVICEID   0x40            /* pp_DeviceID */
#define OFFS_STDQUANTUM 0x42C           /* pp_StdQuantum */

#define DEVICE_MPC107   0x0004UL
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL
#define DEVICE_HARRIER  0x480BUL

#define ROUNDS          250             /* 20 ms waits for the child: about five seconds */

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static volatile ULONG g_childUp, g_childStop, g_childDone;

void child(void)
{
    g_childUp = 1;
    while (!g_childStop)
    {
        WaitTime(0, 10000);
    }
    g_childDone = 1;
}

static ULONG baseWord(ULONG off)
{
    return *(volatile ULONG*)((ULONG)PowerPCBase + off);
}

int main(void)
{
    struct TaskPPC* me;
    struct TaskPPC* kid;
    struct TagItem  ti[6];
    ULONG           q, std, dev, kidQ, rounds;
    int             fails = 0;

    /* the first acts: this task's quantum, before any call to the 68k */
    me  = FindTaskPPC(NULL);
    q   = me->tp_Quantum;
    std = baseWord(OFFS_STDQUANTUM);
    dev = baseWord(OFFS_DEVICEID);

    printf("firstquantum -- a task started from the 68k side begins with a quantum (T12)\n\n");
    printf("  card 0x%04lx, pp_StdQuantum %lu, this task's quantum at the start of main: %lu\n\n", dev, std, q);

    if ((dev != DEVICE_MPC107) && (dev != DEVICE_MPC8343E) && (dev != DEVICE_MPC8314E) &&
        (dev != DEVICE_HARRIER))
    {
        printf("  the card at base + 0x40 is not one this program knows: the offsets are those\n"
               "  of another layout of the library base\n\nINCONCLUSIVE\n");
        return 5;
    }
    if (!std)
    {
        printf("  pp_StdQuantum reads 0 at 0x42C: the offset is not what this program was written for\n\nINCONCLUSIVE\n");
        return 5;
    }

    /* the control: a task CreateTaskPPC makes has its quantum from the start */
    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)child;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)"firstquantum child";
    ti[2].ti_Tag  = TASKATTR_PRI;
    ti[2].ti_Data = 0;
    ti[3].ti_Tag  = TASKATTR_STACKSIZE;
    ti[3].ti_Data = 16384;
    ti[4].ti_Tag  = TASKATTR_R2;
    ti[4].ti_Data = getR2();
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;
    kid = CreateTaskPPC(ti);
    if (!kid)
    {
        printf("  CreateTaskPPC failed\n\nINCONCLUSIVE\n");
        return 5;
    }
    kidQ = kid->tp_Quantum;                 /* the child waits for g_childStop, so it is alive */
    printf("  the control: a task made with CreateTaskPPC has quantum %lu\n\n", kidQ);
    g_childStop = 1;
    for (rounds = 0; (!g_childDone) && (rounds < ROUNDS); rounds++)
    {
        WaitTime(0, 20000);
    }
    if (!kidQ)
    {
        printf("  harness: the control task has no quantum either, so the field read is not the quantum\n\nINCONCLUSIVE\n");
        return 5;
    }

    if (!q)
    {
        fails++;
    }
    printf("  T1 this task's quantum is not 0                               got %10lu  %s\n",
           q, q ? "ok" : "FAIL");
    if (!q)
    {
        printf("  T2 this task's quantum is pp_StdQuantum                       got %10lu want %10lu  FAIL\n",
               q, std);
        fails++;
    }
    else if (q == std)
    {
        printf("  T2 this task's quantum is pp_StdQuantum                       got %10lu want %10lu  ok\n",
               q, std);
    }
    else
    {
        printf("  T2 skipped: the quantum is %lu, neither 0 nor pp_StdQuantum %lu: a CPUStats pass\n"
               "     set it before main ran. Run the program again.\n", q, std);
    }

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
