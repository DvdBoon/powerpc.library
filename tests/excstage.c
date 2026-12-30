/*
 * excstage.c -- SetExcHandler and RemExcHandler under a decrementer storm.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define T_EXCF_DEC      (1UL << 9)
#define T_EXCATTR_TIME  (EXCATTR_TAGS + 7)

/* the card: pp_DeviceID at base + 0x40, as tests/frep and decstarve */
#define OFFS_DEVICEID   0x40
#define DEVICE_MPC107   0x0004UL
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL
#define DEVICE_HARRIER  0x480BUL

#define OFFS_LOWER      0x8C            /* pp_LowerLimit */
#define OFFS_UPPER      0x90            /* pp_UpperLimit */
#define OFFS_REMOVED    0xF0            /* pp_RemovedExc: a MinList, head, tail, tailpred */
#define OFFS_READY      0xFC            /* pp_ReadyExc */
#define OFFS_EXCIABR    0x120           /* pp_ExcIABR */
#define OFFS_EXCPERFMON 0x12C           /* pp_ExcPerfMon */
#define OFFS_EXCTRACE   0x138           /* pp_ExcTrace */
#define OFFS_EXCMCHECK  0x198           /* pp_ExcMCheck */

#define RUN_MS          6000UL
#define STALL_MS        3000UL
#define STEP_MIN        600UL           /* timebase ticks between two storm exceptions */
#define STEP_SPAN       1800UL
#define MIN_EXC         2000UL
#define MIN_ROUNDS      300UL
#define MIN_HITS        20UL

#define NLISTS          6

#define WHY_NONE        0
#define WHY_SETFAIL     1
#define WHY_LIST        2

static const struct
{
    ULONG       off;
    const char* name;
} lists[NLISTS] =
{
    { OFFS_READY,      "pp_ReadyExc"   },
    { OFFS_REMOVED,    "pp_RemovedExc" },
    { OFFS_EXCTRACE,   "pp_ExcTrace"   },
    { OFFS_EXCPERFMON, "pp_ExcPerfMon" },
    { OFFS_EXCIABR,    "pp_ExcIABR"    },
    { OFFS_EXCMCHECK,  "pp_ExcMCheck"  }
};

ASMFUNC0(ULONG, getTBU, "\tmftbu\tr3")
ASMFUNC0(ULONG, getTBL, "\tmftbl\tr3")
ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

/* the storm handler's: the deadline the library reads (two words, high and low), and its counters */
static volatile ULONG g_deadline[2];
static volatile ULONG g_calls;
static volatile ULONG g_inWindow;
static volatile ULONG g_lo;
static volatile ULONG g_hi;
static volatile ULONG g_seed = 12345;
static volatile ULONG g_storm;

/* the setter task's */
static volatile ULONG g_iters;
static volatile ULONG g_stop;
static volatile ULONG g_done;
static volatile ULONG g_why;
static volatile ULONG g_badList;
static volatile ULONG g_badRound;

static const char* cardName(ULONG dev)
{
    if (dev == DEVICE_HARRIER)  { return "Harrier"; }
    if (dev == DEVICE_MPC107)   { return "MPC107"; }
    if (dev == DEVICE_MPC8343E) { return "MPC8343E (K1 or PCI M1)"; }
    if (dev == DEVICE_MPC8314E) { return "MPC8314E (PCIe M1)"; }
    return "not known";
}

static ULONG usNow(void)
{
    struct timeval t;

    GetSysTimePPC(&t);
    return t.tv_secs * 1000000UL + t.tv_micro;
}

/* an empty MinList: head points at its own tail field, tail pred at its head field */
static int listEmpty(ULONG off)
{
    volatile ULONG* l = (volatile ULONG*)((ULONG)PowerPCBase + off);

    return (l[0] == (ULONG)&l[1]) && (l[1] == 0) && (l[2] == (ULONG)&l[0]);
}

/* the next deadline, a pseudo-random few hundred ticks ahead; used by the handler and to start the chain */
static void nextDeadline(void)
{
    ULONG hi, lo, h2, lo2;

    do
    {
        hi = getTBU();
        lo = getTBL();
        h2 = getTBU();
    } while (hi != h2);

    g_seed = g_seed * 1664525UL + 1013904223UL;
    lo2 = lo + STEP_MIN + ((g_seed >> 16) % STEP_SPAN);
    if (lo2 < lo)
    {
        hi++;
    }
    g_deadline[1] = lo2;
    g_deadline[0] = hi;
}

ULONG stormHandler(struct EXCContext* ctx)
{
    ULONG pc = ctx->ec_UPC.ec_SRR0;

    g_calls++;
    if ((pc >= g_lo) && (pc < g_hi))
    {
        g_inWindow++;
    }
    if (g_storm)
    {
        nextDeadline();
    }
    return EXCRETURN_NORMAL;
}

/* the handler of the four exceptions the setter registers: none of them occurs */
ULONG nopHandler(struct EXCContext* ctx)
{
    return EXCRETURN_NORMAL;
}

/* the setter task: SetExcHandler and RemExcHandler for as long as it is let, a list check after each round */
void setterTask(void)
{
    struct TagItem ti[6];
    ULONG          i, j;
    APTR           h;

    ti[0].ti_Tag  = EXCATTR_CODE;
    ti[0].ti_Data = (ULONG)&nopHandler;
    ti[1].ti_Tag  = EXCATTR_DATA;
    ti[1].ti_Data = getR2();
    ti[2].ti_Tag  = EXCATTR_EXCID;
    ti[2].ti_Data = EXCF_TRACE | EXCF_PERFMON | EXCF_IABR | EXCF_MCHECK;
    ti[3].ti_Tag  = EXCATTR_FLAGS;
    ti[3].ti_Data = EXCF_GLOBAL | EXCF_LARGECONTEXT;
    ti[4].ti_Tag  = EXCATTR_PRI;
    ti[4].ti_Data = 0;
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;

    for (i = 0; (!g_stop) && (!g_why); i++)
    {
        h = SetExcHandler(ti);
        if (!h)
        {
            g_why = WHY_SETFAIL;
            break;
        }
        RemExcHandler(h);
        g_iters = i + 1;

        for (j = 0; j < NLISTS; j++)
        {
            if (!listEmpty(lists[j].off))
            {
                g_badList  = j + 1;
                g_badRound = i + 1;
                g_why      = WHY_LIST;
                break;
            }
        }
    }
    g_done = 1;
}

static struct TaskPPC* makeTask(APTR code, STRPTR name)
{
    struct TaskPPC* me = FindTaskPPC(NULL);
    struct TagItem  ti[6];

    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)code;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)name;
    ti[2].ti_Tag  = TASKATTR_PRI;
    ti[2].ti_Data = (ULONG)(LONG)me->tp_Task.tc_Node.ln_Pri;
    ti[3].ti_Tag  = TASKATTR_STACKSIZE;
    ti[3].ti_Data = 16384;
    ti[4].ti_Tag  = TASKATTR_R2;
    ti[4].ti_Data = getR2();
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;
    return CreateTaskPPC(ti);
}

static APTR installStorm(void)
{
    struct TagItem ti[7];

    ti[0].ti_Tag  = EXCATTR_CODE;
    ti[0].ti_Data = (ULONG)&stormHandler;
    ti[1].ti_Tag  = EXCATTR_DATA;
    ti[1].ti_Data = getR2();
    ti[2].ti_Tag  = EXCATTR_EXCID;
    ti[2].ti_Data = T_EXCF_DEC;
    ti[3].ti_Tag  = EXCATTR_FLAGS;
    ti[3].ti_Data = EXCF_GLOBAL | EXCF_LARGECONTEXT;
    ti[4].ti_Tag  = T_EXCATTR_TIME;
    ti[4].ti_Data = (ULONG)&g_deadline[0];
    ti[5].ti_Tag  = EXCATTR_PRI;
    ti[5].ti_Data = 0;
    ti[6].ti_Tag  = TAG_END;
    ti[6].ti_Data = 0;
    return SetExcHandler(ti);
}

int main(void)
{
    ULONG           dev = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DEVICEID);
    ULONG           lo  = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_LOWER);
    ULONG           hi  = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_UPPER);
    ULONG           t0, now, lastMove, lastIters, it, j, runUs, calls, hits, rounds;
    struct TaskPPC* child;
    APTR            stormLock;
    int             crashed = 0, stalled = 0, inconclusive = 0, fails = 0, finished;

    printf("excstage -- the staging lists under a decrementer storm (T6)\n\n");
    printf("  card: %s, device id 0x%04lx\n", cardName(dev), dev);
    printf("  the list functions: 0x%08lx - 0x%08lx (%lu bytes)\n", lo, hi, hi - lo);
    fflush(stdout);

    if ((dev != DEVICE_HARRIER) && (dev != DEVICE_MPC107) && (dev != DEVICE_MPC8343E) && (dev != DEVICE_MPC8314E))
    {
        printf("  control: the base names no card this program knows, so its offsets are not trusted\n");
        printf("\nINCONCLUSIVE\n");
        return 5;
    }
    if ((hi <= lo) || ((hi - lo) < 32) || ((hi - lo) > 4096))
    {
        printf("  control: pp_LowerLimit and pp_UpperLimit do not look like the list functions: the base is not of the layout this program reads\n");
        printf("\nINCONCLUSIVE\n");
        return 5;
    }
    g_lo = lo;
    g_hi = hi;

    for (j = 0; j < NLISTS; j++)
    {
        if (!listEmpty(lists[j].off))
        {
            printf("  control: %s is not empty before the run\n", lists[j].name);
            inconclusive = 1;
        }
    }
    if (inconclusive)
    {
        printf("\nINCONCLUSIVE\n");
        return 5;
    }

    g_storm = 1;
    nextDeadline();
    stormLock = installStorm();
    if (!stormLock)
    {
        g_storm = 0;
        printf("  SetExcHandler refused the storm handler (a GLOBAL|LARGECONTEXT decrementer handler with EXCATTR_TIMEDREMOVAL)\n\nFAIL\n");
        return 20;
    }

    printf("  storm running: a decrementer exception every %lu to %lu timebase ticks for %lu s;\n"
           "  the setter task registers four exceptions and removes them again, over and over\n",
           STEP_MIN, STEP_MIN + STEP_SPAN, RUN_MS / 1000UL);
    fflush(stdout);

    child = makeTask((APTR)setterTask, (STRPTR)"excstage setter");
    if (!child)
    {
        g_storm = 0;
        RemExcHandler(stormLock);
        printf("  CreateTaskPPC failed\n\nFAIL\n");
        return 20;
    }

    /* watch the round counter */
    t0        = usNow();
    lastMove  = t0;
    lastIters = 0;
    runUs     = RUN_MS * 1000UL;
    for (;;)
    {
        WaitTime(0, 10000);
        now = usNow();
        it  = g_iters;
        if (it != lastIters)
        {
            lastIters = it;
            lastMove  = now;
        }
        if (g_done)
        {
            break;
        }
        if (*((volatile UBYTE*)&child->tp_Task.tc_State) == TS_REMOVED)
        {
            crashed = 1;
            break;
        }
        if ((now - lastMove) > (STALL_MS * 1000UL))
        {
            stalled = 1;
            break;
        }
        if ((now - t0) >= runUs)
        {
            break;
        }
    }

    /* stop the setter and let its last round end; a stalled or torn-down one is left as it is */
    g_stop = 1;
    finished = g_done;
    if ((!crashed) && (!stalled))
    {
        for (j = 0; (j < 300) && (!g_done); j++)
        {
            WaitTime(0, 10000);
        }
        finished = g_done;
        if (!finished)
        {
            stalled = 1;
        }
    }
    calls  = g_calls;
    hits   = g_inWindow;
    rounds = g_iters;

    printf("  %lu rounds in %lu ms; the storm handler ran %lu times, %lu of them inside the list functions\n",
           rounds, (usNow() - t0) / 1000UL, calls, hits);
    fflush(stdout);

    if (crashed)
    {
        printf("  FAIL  the setter task was torn down (TS_REMOVED)\n");
        fails++;
    }
    if (stalled)
    {
        printf("  FAIL  the setter task stood still for %lu ms: SetExcHandler or RemExcHandler waits for an entry the moves did not make\n",
               STALL_MS);
        fails++;
    }
    if (g_why == WHY_SETFAIL)
    {
        printf("  FAIL  SetExcHandler returned NULL in round %lu\n", rounds + 1);
        fails++;
    }
    if (g_why == WHY_LIST)
    {
        printf("  FAIL  %s was not empty after round %lu\n", lists[g_badList - 1].name, g_badRound);
        fails++;
    }

    /* the end state, once the last drains have had their time */
    if ((!crashed) && (!stalled))
    {
        WaitTime(0, 50000);
        for (j = 0; j < NLISTS; j++)
        {
            if (!listEmpty(lists[j].off))
            {
                printf("  FAIL  %s is not empty at the end\n", lists[j].name);
                fails++;
            }
        }
    }

    /* the storm off and its handler out; a stalled run may hang here, which is the failure it is */
    g_storm = 0;
    if (fails)
    {
        printf("\nFAIL\n");
        fflush(stdout);
    }
    if (!stalled)
    {
        RemExcHandler(stormLock);
    }
    if (fails)
    {
        return 20;
    }

    /* the controls */
    if (calls < MIN_EXC)
    {
        printf("  control: the storm handler ran only %lu times, fewer than %lu\n", calls, MIN_EXC);
        inconclusive = 1;
    }
    if (rounds < MIN_ROUNDS)
    {
        printf("  control: the setter ran only %lu rounds, fewer than %lu\n", rounds, MIN_ROUNDS);
        inconclusive = 1;
    }
    if (hits < MIN_HITS)
    {
        printf("  control: only %lu of the storm's exceptions landed inside the list functions, fewer than %lu\n", hits, MIN_HITS);
        inconclusive = 1;
    }
    if (inconclusive)
    {
        printf("\nINCONCLUSIVE\n");
        return 5;
    }

    printf("  ok    the setter ran to the end, no list was left with anything on it, and %lu decrementers landed in the list functions\n", hits);
    printf("\nPASS\n");
    return 0;
}
