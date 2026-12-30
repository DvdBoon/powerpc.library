/*
 * crashtask.c -- a crashed task is torn down once.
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

#define CRASHER_A       "crashtask crasher A"
#define CRASHER_B       "crashtask crasher B"
#define SLEEPER         "crashtask sleeper"

#define KRYTEN_WAIT     6000000             /* us: Kryten passes about every 5 s */

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")
ASMFUNC0(void, illegal, "\t.long\t0")

static volatile ULONG g_stop;
static volatile ULONG g_sleeperUp;
static volatile ULONG g_sleeperDone;

static int fails;

#define ZP_WORDS        64              /* page zero, 0x00-0xFF */
#define STATUS_READY    0x52454459UL    /* 'REDY': zp_Status once the PPC is up, lib/constants.h */

static ULONG zpBefore[ZP_WORDS];
static ULONG zpAfter[ZP_WORDS];

/* page zero is mapped for the supervisor only (BAT0, setupppc.c): between Super() and User() */
static void readPageZero(ULONG* dest)
{
    ULONG key, i;

    key = Super();
    for (i = 0; i < ZP_WORDS; i++)
    {
        dest[i] = *(volatile ULONG*)(i * 4);
    }
    User(key);
}

/* what 0x50-0xFF holds: the words a report made with no task would read or write */
static void zpScan(void)
{
    ULONG i, n = 0;

    for (i = 20; i < ZP_WORDS; i++)
    {
        if (zpBefore[i])
        {
            n++;
        }
    }
    if (!n)
    {
        printf("  page zero 0x50-0xFF: all 44 words are 0, so are 0x68 and 0x6C\n");
        return;
    }
    printf("  page zero 0x50-0xFF: %lu of 44 words are not 0:\n", n);
    for (i = 20; i < ZP_WORDS; i++)
    {
        if (zpBefore[i])
        {
            printf("    [0x%02lx] %08lx\n", i * 4, zpBefore[i]);
        }
    }
    if (zpBefore[26])
    {
        printf("  the word at 0x68 is not 0: a report made with no task current, by a library\n"
               "  before C1, would have called RemovePPC through it\n");
    }
}

/* the words that differ after the crashes, 0x24-0x4F left out: the entry's own */
static ULONG zpDiffers(void)
{
    ULONG i, n = 0;

    for (i = 0; i < ZP_WORDS; i++)
    {
        if ((i >= 9) && (i < 20))
        {
            continue;
        }
        if (zpBefore[i] != zpAfter[i])
        {
            n++;
            printf("    [0x%02lx] was %08lx, is %08lx\n", i * 4, zpBefore[i], zpAfter[i]);
        }
    }
    return n;
}

void crasher(void)
{
    illegal();                  /* a program exception no handler claims */
}

void sleeper(void)
{
    g_sleeperUp = 1;
    while (!g_stop)
    {
        WaitTime(0, 20000);
    }
    g_sleeperDone = 1;
}

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-52s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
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

/* until the task is TS_REMOVED, that is, has crashed: every 10 ms, at most 3 s */
static int waitCrashed(struct TaskPPC* t)
{
    LONG i;

    for (i = 0; i < 300; i++)
    {
        if (*((volatile UBYTE*)&t->tp_Task.tc_State) == TS_REMOVED)
        {
            return 1;
        }
        WaitTime(0, 10000);
    }
    return 0;
}

int main(void)
{
    struct TaskPPC* crasherA;
    struct TaskPPC* crasherB;
    struct TaskPPC* sl;
    APTR            probe;
    LONG            i;

    printf("crashtask -- a crashed task is torn down once (W3)\n");
    printf("  two crashes follow: close their \"PowerPC Exception\" windows\n\n");

    /* PART 0 (C1): page zero before any crash, in supervisor mode */
    readPageZero(zpBefore);
    printf("  page zero: [0x00] %08lx  [0x04] %08lx  [0x08] %08lx  [0x0C] %08lx\n",
           zpBefore[0], zpBefore[1], zpBefore[2], zpBefore[3]);
    if (zpBefore[3] != STATUS_READY)
    {
        printf("  the word at 0x0C is not 'REDY': this is not the library's page zero\n"
               "  (a debug-init library?)\n\nINCONCLUSIVE\n");
        return 5;
    }
    zpScan();
    printf("\n");

    /* PART 1: a crasher left to Kryten, a task added after it */
    if (!(crasherB = makeTask((APTR)crasher, CRASHER_B)))
    {
        printf("  CreateTaskPPC failed\n\nFAIL\n");
        return 20;
    }
    if (!waitCrashed(crasherB))
    {
        printf("  crasher B did not crash within 3 s\n\nFAIL\n");
        return 20;
    }
    if (!(sl = makeTask((APTR)sleeper, SLEEPER)))
    {
        printf("  CreateTaskPPC failed\n\nFAIL\n");
        return 20;
    }
    for (i = 0; (!g_sleeperUp) && (i < 100); i++)
    {
        WaitTime(0, 10000);
    }
    printf("  part 1: crasher B crashed, the sleeper made after it; 6 s for Kryten\n");
    WaitTime(0, KRYTEN_WAIT);

    check("1  the sleeper is still found by name", (ULONG)FindTaskPPC(SLEEPER), (ULONG)sl);
    check("2  crasher B is off the list (the control)", (ULONG)FindTaskPPC(CRASHER_B), 0);

    g_stop = 1;
    for (i = 0; (!g_sleeperDone) && (i < 100); i++)
    {
        WaitTime(0, 10000);
    }
    WaitTime(0, 100000);

    /* PART 2: a crasher its parent deletes before Kryten does */
    printf("\n  part 2: crasher A crashes and is deleted at once; 6 s for Kryten\n");
    printf("  (a library without the fix may halt the machine here)\n");
    if (!(crasherA = makeTask((APTR)crasher, CRASHER_A)))
    {
        printf("  CreateTaskPPC failed\n\nFAIL\n");
        return 20;
    }
    if (!waitCrashed(crasherA))
    {
        printf("  crasher A did not crash within 3 s\n\nFAIL\n");
        return 20;
    }
    DeleteTaskPPC(crasherA);
    WaitTime(0, KRYTEN_WAIT);

    probe = AllocVecPPC(4096, MEMF_PUBLIC | MEMF_CLEAR, 0);
    if (probe)
    {
        FreeVecPPC(probe);
    }
    check("3  after Kryten's pass: running, memory works", (probe != NULL), 1);

    /* C1: the reports of the two crashes stored nothing in page zero */
    readPageZero(zpAfter);
    check("4  page zero unchanged by the reports (words that differ)", zpDiffers(), 0);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
