/*
 * mirrorrace.c -- a 68k program: the library's walk of pp_MirrorList is under Forbid.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/tasks.h>
#include <exec/execbase.h>
#include <exec/ports.h>
#include <exec/semaphores.h>
#include <exec/memory.h>
#include <exec/io.h>
#include <devices/timer.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/dostags.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/powerpc.h>
#include <proto/timer.h>
#include "../constants.h"
#include "../libstructs.h"
#pragma pack(pop)

#include <stdio.h>

#define MR_DUMMY_TASK   1UL         /* mt_Task of a dummy: an odd value, no task has it */
#define MR_KEEP         1000        /* every 1000th dummy is left in the list */
#define MR_TRIALS       24
#define MR_START_NODES  40000UL
#define MR_MAX_NODES    400000UL
#define MR_MIN_WALK_US  6000UL      /* a walk shorter than this gets more dummies */
#define MR_BLOCK_US     500UL       /* a poisoner later than this was held back */
#define MR_MIN_BLOCKED  3

struct PPCBase* PowerPCBase = NULL;
struct Device*  TimerBase   = NULL;

static struct PrivatePPCBase* g_base;
static struct MinList*        g_list;

/* "mr r3,r1", "blr" */
static const ULONG code[2] = { 0x7C230B78UL, 0x4E800020UL };
static ULONG* g_fn;

static struct MirrorTask* g_dummy;      /* the array of dummies */
static ULONG              g_n;
static struct MirrorTask  g_poison;     /* mln_Succ 0, mt_Task 1: the end of a walk */

static struct Task* g_mainTask;
static ULONG        g_mainMask;
static struct Task* g_walkerTask;
static struct Task* g_poisonTask;
static volatile ULONG g_goMask, g_armMask;

static volatile ULONG g_wReady, g_wDone, g_wQuit, g_wGone;
static volatile ULONG g_pReady, g_pDone, g_pQuit, g_pGone;
static volatile LONG  g_wRC, g_wRC0;
static volatile ULONG g_wR3, g_wR30, g_wTicks;
static volatile ULONG g_delayUs;
static volatile LONG  g_pLateTicks;
static ULONG          g_freq;

/* ---- the PPC call ---- */

static LONG callFn(struct PPCArgs* pa)
{
    LONG i;

    for (i = 0; i < (LONG)(sizeof(*pa) / 4); i++)
    {
        ((ULONG*)pa)[i] = 0;
    }
    pa->PP_Code  = (APTR)g_fn;
    pa->PP_Flags = 0;
    return RunPPC(pa);
}

/* ---- the dummies ---- */

static void buildChain(void)
{
    ULONG i;

    for (i = 0; i < g_n; i++)
    {
        struct MirrorTask* d = &g_dummy[i];

        d->mt_Node.mln_Succ = (i + 1 < g_n) ? &g_dummy[i + 1].mt_Node : NULL;
        d->mt_Node.mln_Pred = (i > 0) ? &g_dummy[i - 1].mt_Node : NULL;
        d->mt_PPCTask       = NULL;
        d->mt_Task          = (struct Task*)MR_DUMMY_TASK;
        d->mt_Port          = NULL;
        d->mt_Flags         = 0;
    }
}

/* at the head of the library's list, so that the walker's entry is the last */
static void spliceChain(void)
{
    struct MinNode* old;

    Disable();
    old = g_list->mlh_Head;
    g_dummy[g_n - 1].mt_Node.mln_Succ = old;
    old->mln_Pred                     = &g_dummy[g_n - 1].mt_Node;
    g_dummy[0].mt_Node.mln_Pred       = (struct MinNode*)g_list;
    g_list->mlh_Head                  = &g_dummy[0].mt_Node;
    Enable();
}

/*
 * every dummy still in the list comes out. Under Forbid, not Disable: the walk is
 * as long as the list, and the others that change the list (the library's adds and
 * removals, the poisoner and the walker) are tasks, which a Forbid keeps out.
 */
static void dropChain(void)
{
    struct MinNode* n;
    struct MinNode* nxt;

    Forbid();
    n = g_list->mlh_Head;
    while (nxt = n->mln_Succ)
    {
        if (((struct MirrorTask*)n)->mt_Task == (struct Task*)MR_DUMMY_TASK)
        {
            n->mln_Pred->mln_Succ = nxt;
            nxt->mln_Pred         = n->mln_Pred;
        }
        n = nxt;
    }
    Permit();
}

static ULONG countEntries(struct Task* task)
{
    struct MinNode* n;
    ULONG           count = 0;

    Forbid();
    for (n = g_list->mlh_Head; n->mln_Succ; n = n->mln_Succ)
    {
        if (((struct MirrorTask*)n)->mt_Task == task)
        {
            count++;
        }
    }
    Permit();
    return count;
}

/* the walker's extra entries (a library that lost its way made them) come out of the list */
static ULONG trimEntries(struct Task* task)
{
    struct MinNode* n;
    struct MinNode* nxt;
    ULONG           seen = 0, cut = 0;

    Forbid();
    n = g_list->mlh_Head;
    while (nxt = n->mln_Succ)
    {
        if (((struct MirrorTask*)n)->mt_Task == task)
        {
            if (seen++)
            {
                n->mln_Pred->mln_Succ = nxt;
                nxt->mln_Pred         = n->mln_Pred;
                cut++;
            }
        }
        n = nxt;
    }
    Permit();
    return cut;
}

/* what an exiting process does to its entry, for all but every MR_KEEP-th dummy */
static void poisonAll(void)
{
    ULONG i;

    for (i = 0; i < g_n; i++)
    {
        struct MirrorTask* d = &g_dummy[i];
        struct MinNode*    p;
        struct MinNode*    s;

        if ((i % MR_KEEP) == 0)
        {
            continue;
        }
        p = d->mt_Node.mln_Pred;
        s = d->mt_Node.mln_Succ;
        p->mln_Succ = s;
        s->mln_Pred = p;
        d->mt_Node.mln_Succ = &g_poison.mt_Node;
    }
}

/* ---- the processes ---- */

void walkerProc(void)
{
    struct PPCArgs   pa;
    struct EClockVal t0, t1;
    LONG             bit = AllocSignal(-1);

    g_goMask     = (bit >= 0) ? (1UL << bit) : 0;
    g_walkerTask = FindTask(NULL);

    if (g_goMask)
    {
        g_wRC0  = callFn(&pa);          /* makes this process's entry */
        g_wR30  = pa.PP_Regs[0];
    }
    g_wReady = 1;
    Signal(g_mainTask, g_mainMask);

    while (g_goMask)
    {
        Wait(g_goMask);
        if (g_wQuit)
        {
            break;
        }
        ReadEClock(&t0);
        g_wRC = callFn(&pa);
        ReadEClock(&t1);
        g_wR3    = pa.PP_Regs[0];
        g_wTicks = t1.ev_lo - t0.ev_lo;
        g_wDone  = 1;
        Signal(g_mainTask, g_mainMask);
    }
    if (bit >= 0)
    {
        FreeSignal(bit);
    }
    g_wGone = 1;
    Signal(g_mainTask, g_mainMask);
}

void poisonerProc(void)
{
    struct MsgPort*     port = CreateMsgPort();
    struct timerequest* treq = (port) ? (struct timerequest*)CreateIORequest(port, sizeof(struct timerequest)) : NULL;
    LONG                bit  = AllocSignal(-1);
    LONG                open = 0;
    struct EClockVal    tStart, tNow;

    g_poisonTask = FindTask(NULL);
    g_armMask    = (bit >= 0) ? (1UL << bit) : 0;

    if ((treq) && (g_armMask) && (!OpenDevice((STRPTR)"timer.device", UNIT_MICROHZ, (struct IORequest*)treq, 0)))
    {
        open = 1;
    }
    g_pReady = open ? 1 : 2;
    Signal(g_mainTask, g_mainMask);

    while (open)
    {
        ULONG delayTicks;

        Wait(g_armMask);
        if (g_pQuit)
        {
            break;
        }
        treq->tr_node.io_Command = TR_ADDREQUEST;
        treq->tr_time.tv_secs    = 0;
        treq->tr_time.tv_micro   = g_delayUs;
        delayTicks               = (g_delayUs * (g_freq / 1000)) / 1000;
        ReadEClock(&tStart);
        SendIO((struct IORequest*)treq);
        WaitIO((struct IORequest*)treq);
        ReadEClock(&tNow);
        g_pLateTicks = (LONG)((tNow.ev_lo - tStart.ev_lo) - delayTicks);
        poisonAll();
        g_pDone = 1;
        Signal(g_mainTask, g_mainMask);
    }
    if (open)
    {
        CloseDevice((struct IORequest*)treq);
    }
    if (treq)
    {
        DeleteIORequest((struct IORequest*)treq);
    }
    if (port)
    {
        DeleteMsgPort(port);
    }
    if (bit >= 0)
    {
        FreeSignal(bit);
    }
    g_pGone = 1;
    Signal(g_mainTask, g_mainMask);
}

static struct Process* startProc(void (*entry)(void), const char* name, LONG pri)
{
    struct TagItem tags[5];

    tags[0].ti_Tag  = NP_Entry;
    tags[0].ti_Data = (ULONG)entry;
    tags[1].ti_Tag  = NP_Name;
    tags[1].ti_Data = (ULONG)name;
    tags[2].ti_Tag  = NP_Priority;
    tags[2].ti_Data = (ULONG)pri;
    tags[3].ti_Tag  = NP_StackSize;
    tags[3].ti_Data = 32768;
    tags[4].ti_Tag  = TAG_END;
    tags[4].ti_Data = 0;
    return CreateNewProc(tags);
}

/*
 * Wait for a flag a process sets. Ctrl-C is not looked at here: the walker may be
 * inside a walk of the list, and the dummies must stay where they are until it is
 * out of it (a hung library is a reset, as in runppc68k). breakPressed is asked
 * between two trials.
 */
static void waitFlag(volatile ULONG* flag)
{
    while (!*flag)
    {
        Wait(g_mainMask);
    }
}

static ULONG breakPressed(void)
{
    return (SetSignal(0, SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C) ? 1 : 0;
}

static ULONG ticksToUs(ULONG ticks)
{
    return (ticks * 1000UL) / (g_freq / 1000UL);
}

static int fails;

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-58s got 0x%08lx want 0x%08lx  %s\n", what, got, want, ok ? "ok" : "FAIL");
}

int main(int argc, char** argv)
{
    struct MsgPort*     port = NULL;
    struct timerequest* treq = NULL;
    struct EClockVal    ev;
    LONG                mainBit = -1;
    int                 opened = 0, fixedN = 0, inconclusive = 0;
    ULONG               n, i, walkUs = 0, blocked = 0, trial = 0, trials = 0;
    ULONG               bad = 0, badRC = 0, badR3 = 0, badEntries = 0, maxLateUs = 0;
    ULONG               cut = 0, aborted = 0;

    printf("mirrorrace -- RunPPC's walk of pp_MirrorList under Forbid (M7)\n\n");

    n = MR_START_NODES;
    if ((argc > 1) && (argv[1][0] >= '0') && (argv[1][0] <= '9'))
    {
        ULONG v = 0;
        char* s = argv[1];

        while ((*s >= '0') && (*s <= '9'))
        {
            v = (v * 10) + (ULONG)(*s - '0');
            s++;
        }
        if (v >= 2000)
        {
            n = v;
            fixedN = 1;
        }
    }

    if (!(PowerPCBase = (struct PPCBase*)OpenLibrary("powerpc.library", 15)))
    {
        printf("  powerpc.library would not open\n\nFAIL\n");
        return 20;
    }
    g_base = (struct PrivatePPCBase*)PowerPCBase;
    g_list = &g_base->pp_MirrorList;

    g_mainTask = FindTask(NULL);
    mainBit    = AllocSignal(-1);
    g_mainMask = (mainBit >= 0) ? (1UL << mainBit) : 0;
    port       = CreateMsgPort();
    treq       = (port) ? (struct timerequest*)CreateIORequest(port, sizeof(struct timerequest)) : NULL;
    if ((treq) && (!OpenDevice((STRPTR)"timer.device", UNIT_MICROHZ, (struct IORequest*)treq, 0)))
    {
        opened   = 1;
        TimerBase = treq->tr_node.io_Device;
    }
    g_fn = (ULONG*)AllocVec32(32, MEMF_PUBLIC | MEMF_CLEAR);

    if ((!g_mainMask) || (!opened) || (!g_fn))
    {
        printf("  could not set up (a signal, timer.device or PPC memory)\n\nINCONCLUSIVE\n");
        inconclusive = 1;
        goto cleanup;
    }
    g_fn[0] = code[0];
    g_fn[1] = code[1];
    CacheClearU();
    g_freq = ReadEClock(&ev);

    if (!startProc(walkerProc, "mirrorrace-walker", 0))
    {
        printf("  the walker process would not start\n\nINCONCLUSIVE\n");
        inconclusive = 1;
        goto cleanup;
    }
    waitFlag(&g_wReady);
    if (!g_goMask)
    {
        printf("  the walker process could not get a signal bit\n\nINCONCLUSIVE\n");
        inconclusive = 1;
        goto cleanup;
    }
    if (!startProc(poisonerProc, "mirrorrace-poisoner", 10))
    {
        printf("  the poisoner process would not start\n\nINCONCLUSIVE\n");
        inconclusive = 1;
        goto cleanup;
    }
    waitFlag(&g_pReady);
    if (g_pReady != 1)
    {
        printf("  the poisoner process could not open timer.device or get a signal bit\n\nINCONCLUSIVE\n");
        inconclusive = 1;
        goto cleanup;
    }

    /* 0: the harness, and the walk made long enough to be hit by a timer */
    for (;;)
    {
        g_dummy = (struct MirrorTask*)AllocVec(n * sizeof(struct MirrorTask), MEMF_PUBLIC | MEMF_CLEAR);
        if (!g_dummy)
        {
            if ((n <= 2000) || (fixedN))
            {
                printf("  no memory for %lu dummy entries\n\nINCONCLUSIVE\n", n);
                inconclusive = 1;
                goto cleanup;
            }
            n /= 2;
            continue;
        }
        g_n = n;
        g_poison.mt_Node.mln_Succ = NULL;
        g_poison.mt_Task          = (struct Task*)MR_DUMMY_TASK;

        buildChain();
        spliceChain();
        g_wDone = 0;
        Signal(g_walkerTask, g_goMask);
        waitFlag(&g_wDone);
        dropChain();
        walkUs = ticksToUs(g_wTicks);

        if (breakPressed())
        {
            aborted = 1;
            break;
        }
        if ((fixedN) || (walkUs >= MR_MIN_WALK_US) || (n >= MR_MAX_NODES))
        {
            break;
        }
        FreeVec(g_dummy);
        g_dummy = NULL;
        n *= 4;
        if (n > MR_MAX_NODES)
        {
            n = MR_MAX_NODES;
        }
    }
    printf("  the list: %lu dummy entries in front of the walker's; one RunPPC takes %lu microseconds\n\n",
           g_n, walkUs);
    if (aborted)
    {
        printf("  stopped by Ctrl-C during the calibration\n");
        inconclusive = 1;
        goto cleanup;
    }
    check("0 the walker's first RunPPC: PPERR_SUCCESS", (ULONG)g_wRC0, PPERR_SUCCESS);
    check("0b ... with r3 not 0", (ULONG)(g_wR30 != 0), 1);
    check("0c ... and the second, through the whole list: the same r3", g_wR3, g_wR30);
    if (fails)
    {
        printf("\n  the harness does not hold: what follows says nothing\n\nINCONCLUSIVE\n");
        inconclusive = 1;
        fails = 0;
        goto cleanup;
    }

    /* the trials */
    printf("\n  trial  delay us  poisoner late us  call  r3 = first  entries\n");
    for (trial = 0; (trial < MR_TRIALS) && (!bad); trial++)
    {
        ULONG delay = (walkUs * (12 + ((trial * 7) % 60))) / 100;
        ULONG lateUs, entries;

        if (breakPressed())
        {
            aborted = 1;
            break;
        }
        if (delay < 100)
        {
            delay = 100;
        }
        dropChain();
        buildChain();
        spliceChain();
        g_delayUs = delay;
        g_wDone = 0;
        g_pDone = 0;
        Signal(g_poisonTask, g_armMask);        /* the poisoner starts the timer and waits */
        Signal(g_walkerTask, g_goMask);
        waitFlag(&g_wDone);
        waitFlag(&g_pDone);

        trials++;
        lateUs  = (g_pLateTicks > 0) ? ticksToUs((ULONG)g_pLateTicks) : 0;
        entries = countEntries(g_walkerTask);
        if (lateUs > MR_BLOCK_US)
        {
            blocked++;
        }
        if (lateUs > maxLateUs)
        {
            maxLateUs = lateUs;
        }
        printf("  %5lu  %8lu  %16lu  %4ld  %10s  %7lu\n", trial + 1, delay, lateUs, (LONG)g_wRC,
               (g_wR3 == g_wR30) ? "yes" : "NO", entries);
        if ((LONG)g_wRC != PPERR_SUCCESS)
        {
            badRC++;
        }
        if (g_wR3 != g_wR30)
        {
            badR3++;
        }
        if (entries != 1)
        {
            badEntries++;
        }
        if ((badRC) || (badR3) || (badEntries))
        {
            bad = trial + 1;
        }
    }
    printf("\n  %lu trials; the poisoner was held back by more than %lu microseconds in %lu of them (longest %lu)\n\n",
           trials, MR_BLOCK_US, blocked, maxLateUs);
    if ((aborted) && (!bad))
    {
        printf("  stopped by Ctrl-C after %lu trials\n", trials);
        inconclusive = 1;
        goto cleanup;
    }

    check("1 every RunPPC returned PPERR_SUCCESS (the failing ones)", badRC, 0);
    check("2 every call ran in the walker's own PPC task (the others)", badR3, 0);
    check("3 the walker had one entry after each trial (the others)", badEntries, 0);
    if (bad)
    {
        printf("  the first failure is trial %lu: the walk was cut while the poisoner ran inside it\n", bad);
    }
    else if (blocked < MR_MIN_BLOCKED)
    {
        printf("  4 the poisoner was held back in %lu trials, %lu are needed: the timer did not fall inside a walk\n",
               blocked, (ULONG)MR_MIN_BLOCKED);
        inconclusive = 1;
    }
    else
    {
        check("4 the poisoner was held back in at least 3 trials", (ULONG)(blocked >= MR_MIN_BLOCKED), 1);
    }

cleanup:
    /* the dummies out of the library's list, the walker's extra entries too, then the processes */
    if (g_dummy)
    {
        dropChain();
    }
    /*
     * A Signal goes only to a process that is still there: the walker is, until it
     * has seen g_wQuit, when it got its signal bit (g_goMask); the poisoner is
     * when g_pReady is 1 (it did not leave after a failed start).
     */
    if (g_walkerTask)
    {
        cut = trimEntries(g_walkerTask);
        if (cut)
        {
            printf("  %lu extra entr%s of the walker taken off the list; a PPC task and a port were left behind\n",
                   cut, (cut == 1) ? "y" : "ies");
        }
        g_wQuit = 1;
        if (g_goMask)
        {
            Signal(g_walkerTask, g_goMask);
        }
        waitFlag(&g_wGone);
    }
    if ((g_poisonTask) && (g_pReady == 1))
    {
        g_pQuit = 1;
        Signal(g_poisonTask, g_armMask);
        waitFlag(&g_pGone);
    }
    Delay(25);                                  /* the walker's exit takes its entry off */
    if (g_dummy)
    {
        FreeVec(g_dummy);
    }
    if (g_fn)
    {
        FreeVec32(g_fn);
    }
    if (opened)
    {
        CloseDevice((struct IORequest*)treq);
    }
    if (treq)
    {
        DeleteIORequest((struct IORequest*)treq);
    }
    if (port)
    {
        DeleteMsgPort(port);
    }
    if (mainBit >= 0)
    {
        FreeSignal(mainBit);
    }
    CloseLibrary((struct Library*)PowerPCBase);

    if (inconclusive)
    {
        printf("\nINCONCLUSIVE\n");
        return 5;
    }
    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
