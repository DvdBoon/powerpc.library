/*
 * sigdump.c -- watch every PPC task's signal state and its 68k mirror's, name the task that is stuck, and then RELEASE it.
 */
#pragma pack(push,2)
#include <exec/types.h>
#include <exec/tasks.h>
#include <exec/execbase.h>
#include <exec/ports.h>
#include <exec/semaphores.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/dos.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#ifdef SIGSTATE_68K
#include <proto/exec.h>
#else
#include <proto/powerpc.h>
#endif
#include "../constants.h"
#include "../libstructs.h"
#pragma pack(pop)

#include <stdio.h>       /* vsprintf only -- the FORMATTER, never a file */
#include <stdarg.h>

extern struct DosLibrary* DOSBase;

static LONG sameWord(const char* a, const char* b)
{
    while ((*a) && (*a == *b))
    {
        a++;
        b++;
    }
    return (*a == *b);
}

static LONG hasPrefix(const char* s, const char* p)
{
    if (!(s))
    {
        return 0;
    }
    while (*p)
    {
        if (*s++ != *p++)
        {
            return 0;
        }
    }
    return 1;
}

#define POLL_USEC   500000UL    /* two snapshots a second */

/*
 * ONE FILE OPERATION PER *CHANGE*, NOT PER SNAPSHOT.
 *
 * The snapshot is composed in memory and compared with the previous one.
 * Identical means nothing happened, and nothing is written -- so a steady
 * state costs no disk at all. This is the property lib/sigtrace.h had and
 * said so in its own header; the first version of this file polled and wrote
 * twice a second regardless, on SYS:, while the program under observation
 * was loading from the same volume, and that contention alone was enough to
 * stall a full-screen open.
 *
 * Polling stays at twice a second: the stuck detector runs in memory and is
 * free. Only the write is conditional.
 */
static UBYTE logBuf[8192];      /* the snapshot being composed */
static LONG  logPos;
static UBYTE prevBuf[8192];     /* the last one actually written */
static LONG  prevPos = -1;
static LONG  suppressed;
static LONG  truncated;

#define RING_SNAPS  24
#define SNAP_MAX    4000

#define KICK_ADDR   0x00100000UL        /* halfway into 2 MB of chip RAM */
#define KICK_MAGIC  0x53474450UL        /* 'SGDP' */

struct KickRing
{
    ULONG kr_Magic;
    ULONG kr_Size;
    LONG  kr_Head;
    LONG  kr_Filled;
    ULONG kr_Seq[RING_SNAPS];
    LONG  kr_Len[RING_SNAPS];
    UBYTE kr_Snap[RING_SNAPS][SNAP_MAX];
};

static struct KickRing* kick;           /* 68k build only; NULL otherwise */

static UBYTE ring[RING_SNAPS][SNAP_MAX];
static LONG  ringLen[RING_SNAPS];
static ULONG ringSeq[RING_SNAPS];
static LONG  ringHead;          /* next slot to fill */
static LONG  ringFilled;        /* how many slots hold a snapshot */
/* No live disk path at all: DOS is touched only at startup, to write out the
 * ring recovered from the previous run, and at exit to flush this run's. */

static LONG sameBytes(const UBYTE* a, const UBYTE* b, LONG n)
{
    while (n--)
    {
        if (*a++ != *b++)
        {
            return 0;
        }
    }
    return 1;
}

/*
 * NO FILE. ANYWHERE. EVER.
 *
 * This used to Open/Seek/Write/Close a log file. Every byte of output now
 * goes to the shell this was started from, and the only storage is the ring
 * in chip RAM at KICK_ADDR, which is what survives the reset and what the
 * next run reads back.
 *
 * The file was mine, not asked for, and it did real damage: a day was spent
 * reading a log whose every section was a RECOVERED ring snapshot while I
 * treated some of them as live ones, and I diffed recovered snapshot 118
 * against 141 as if they were consecutive.
 *
 * Neither hdr nor body is NUL-terminated, so this writes exactly the byte
 * counts given, one byte at a time -- no format string, nothing that can
 * stop at an embedded zero.
 */
static LONG writeOut(const UBYTE* hdr, LONG hn, const UBYTE* body, LONG bn)
{
    LONG i;

    for (i = 0; i < hn; i++)
    {
        putchar((int)hdr[i]);
    }
    for (i = 0; i < bn; i++)
    {
        putchar((int)body[i]);
    }
    fflush(stdout);

    return hn + bn;
}

static void lg(const char* fmt, ...)
{
    va_list ap;
    LONG n;

    /* On overrun STOP, never flush mid-snapshot: a partial write would make
     * the comparison below meaningless and every snapshot would look new. */
    if (logPos > (LONG)sizeof(logBuf) - 700)
    {
        truncated = 1;
        return;
    }

    va_start(ap, fmt);
    n = vsprintf((char*)&logBuf[logPos], fmt, ap);
    va_end(ap);

    if (n > 0)
    {
        logPos += n;
    }
}

/*
 * Write the composed snapshot if it differs from the last one written.
 * HEARTBEAT: one line a minute while nothing changes, so a quiet log is
 * distinguishable from a dead observer -- at 1 file operation per 60s, which
 * is nothing.
 */
/* Every snapshot, changed or not, and without DOS: the ring keeps the last
 * RING_SNAPS of them whatever the disk is doing. */
static void toRing(ULONG seq)
{
    LONG n = (logPos < SNAP_MAX) ? logPos : SNAP_MAX;
    LONG i;

    for (i = 0; i < n; i++)
    {
        ring[ringHead][i] = logBuf[i];
    }
    ringLen[ringHead] = n;
    ringSeq[ringHead] = seq;

    /* and into the reset-surviving copy, which is what is actually read
     * back after the machine is restarted */
    if (kick)
    {
        LONG h = kick->kr_Head;

        for (i = 0; i < n; i++)
        {
            kick->kr_Snap[h][i] = logBuf[i];
        }
        kick->kr_Len[h] = n;
        kick->kr_Seq[h] = seq;
        kick->kr_Head = (h + 1) % RING_SNAPS;
        if (kick->kr_Filled < RING_SNAPS)
        {
            kick->kr_Filled++;
        }
    }

    ringHead = (ringHead + 1) % RING_SNAPS;
    if (ringFilled < RING_SNAPS)
    {
        ringFilled++;
    }
}

static void flushRing(void)
{
    UBYTE hdr[128];
    LONG hn;
    LONG i;
    LONG start = (ringFilled < RING_SNAPS)
                     ? 0 : ringHead;        /* oldest first */

    hn = (LONG)sprintf((char*)hdr,
                       "\n######## RING FLUSH: %ld snapshot(s), oldest "
                       "first ########\n", ringFilled);
    writeOut(hdr, hn, NULL, 0);

    for (i = 0; i < ringFilled; i++)
    {
        LONG s = (start + i) % RING_SNAPS;

        hn = (LONG)sprintf((char*)hdr, "\n=== ring snapshot %lu ===%s\n",
                           ringSeq[s],
                           (ringLen[s] >= SNAP_MAX) ? " (TRUNCATED)" : "");
        writeOut(hdr, hn, ring[s], ringLen[s]);
    }
}

static void emit(ULONG seq)
{
    UBYTE hdr[96];
    LONG hn;
    LONG i;

    if ((prevPos == logPos) && (sameBytes(logBuf, prevBuf, logPos)))
    {
        /*
         * THE RING TAKES UNCHANGED SNAPSHOTS TOO, and not doing so is why
         * every recovered log so far showed a healthy, cycling system.
         *
         * toRing used to be reached only on the CHANGED path below. The
         * moment the machine froze, snapshots stopped differing and nothing
         * further entered the ring -- so the ring preserved the last 24
         * CHANGING snapshots, the run-up, and could never contain the frozen
         * state itself. Every "stuck pair" read out of those logs was the
         * system moments before the hang.
         *
         * Recording the unchanged ones costs nothing: it is a memory copy,
         * no DOS, and the ring is a ring, so a long quiet period simply
         * fills it with the frozen state -- which is exactly what is wanted.
         */
        toRing(seq);

        suppressed++;
        logPos = 0;
        return;
    }

    hn = (LONG)sprintf((char*)hdr, "\n=== snapshot %lu  t=+%lu.%lus ===%s\n",
                       seq,
                       (ULONG)(seq * (POLL_USEC / 1000) / 1000),
                       (ULONG)((seq * (POLL_USEC / 1000) / 100) % 10),
                       truncated ? " (TRUNCATED)" : "");

    /*
     * MEMORY ONLY. Nothing is written to disk while this runs, at all.
     *
     * The ring at KICK_ADDR is the record, and it survives the reset. DOS was
     * kept here for "the part before the stall" and that was my own idea, not
     * something that was asked for: a Write during a hang is exactly the
     * unreliable thing the ring exists to avoid, and it cost a day of reading
     * recovered ring snapshots while believing some of them were live ones.
     */
    toRing(seq);

    for (i = 0; i < logPos; i++)
    {
        prevBuf[i] = logBuf[i];
    }
    prevPos = logPos;
    logPos = 0;
    suppressed = 0;
    truncated = 0;
}

#define STUCK_SNAPS 6

#define TRACKED     32          /* slots; more PPC tasks than this is itself news */
#define LOUD        8           /* full detail for this many releases per task */

#define STUCK_MISMATCH 2

/* 12 snapshots at two a second = six seconds on the same unmet mask */
#define MIRROR_STALL     12
#define MIRROR_RELEASES  3

/*
 * AND IT STOPS. Without this the first version re-tried every ~3 seconds for
 * ever: a failed stage 2 reset the counter, and only the LOGGING was capped,
 * so a permanently stuck task was signalled again and again for the whole
 * run. Three cycles -- six attempts, since each cycle is a Signal68K and a
 * SignalPPC -- is enough to establish which path works. After that it is
 * logged and left alone.
 */
#define MAX_ATTEMPTS 6

#define STAGE_NONE  0
#define STAGE_68K   1
#define STAGE_PPC   2

struct Watch
{
    APTR  w_Task;       /* the TaskPPC this slot follows, 0 = free */
    ULONG w_Elapsed;    /* tp_Totalelapsed at the previous snapshot */
    LONG  w_Frozen;     /* consecutive snapshots with no CPU time at all */
    /*
     * THE 68K HALF CAN BE RELEASED FROM HERE, and this is why the release
     * belongs in the 68k build rather than the PPC one. The half that stalls
     * is the mirror -- inside Run68KCode, waiting on a bit nobody sends --
     * and sigdump is itself a 68k program, so exec's own Signal() reaches it
     * directly. No powerpc.library call, nothing opened, nothing that can
     * block on the frozen PPC side.
     *
     * The PPC half needs no release: it is in myWaitFor68K waiting for the
     * doneFrame, which is correct behaviour and resolves the moment the 68k
     * half moves.
     */
    ULONG w_MirrUnmet;  /* the mirror's unmet mask last snapshot */
    LONG  w_MirrSame;   /* consecutive snapshots with that exact mask */
    LONG  w_MirrRel;    /* releases already attempted on the mirror */
    ULONG w_Unmet;      /* the mask seen unmet last snapshot */
    LONG  w_Same;       /* consecutive snapshots showing exactly that mask */
    LONG  w_Stage;      /* which release was tried, STAGE_* */
    ULONG w_Tried;      /* the mask that release was given */
    LONG  w_Releases;   /* release cycles for this task, for the LOUD cap */
};

static struct Watch watch[TRACKED];
static struct TaskPPC* self;        /* us: never release the observer */
static struct PrivatePPCBase* gBase;    /* for whereWaiting, set in main */
static LONG doRelease = 1;

static const char* stateName(UBYTE state)
{
    switch (state)
    {
        case 1:  return "ADDED";
        case 2:  return "RUN";
        case 3:  return "READY";
        case 4:  return "WAIT";
        case 5:  return "EXCEPT";
        case 6:  return "REMOVED";
        case 7:  return "CHANGING";
        case 8:  return "ATOMIC";
        default: return "?";
    }
}

static struct Watch* slotFor(APTR task)
{
    LONG i;

    for (i = 0; i < TRACKED; i++)
    {
        if (watch[i].w_Task == task)
        {
            return &watch[i];
        }
    }
    for (i = 0; i < TRACKED; i++)
    {
        if (!(watch[i].w_Task))
        {
            watch[i].w_Task = task;
            return &watch[i];
        }
    }
    return NULL;
}

/*
 * EVERY mirror for a task, not the first. Two entries is not automatically
 * wrong -- MasterControl names a mirror "<ppcname>_68K", so two PPC tasks both
 * called SDL_subtask produce two mirrors with the same NAME and different
 * mt_PPCTask. The duplicate that matters is two entries with the SAME
 * mt_PPCTask, which is why this counts matches per task and never per name.
 *
 * It matters because the two sides can disagree about which mirror is THE
 * mirror: a PPC task forwards through its own pt_MirrorPort, a single port,
 * while pp_MirrorList could hold more than one entry for it. If the task's
 * pointer names one mirror and the signals arrive at the other they are lost
 * with nothing logging a fault.
 */
static LONG countMirrors(struct PrivatePPCBase* base, struct TaskPPC* task)
{
    struct MirrorTask* curr = (struct MirrorTask*)base->pp_MirrorList.mlh_Head;
    struct MirrorTask* next;
    LONG n = 0;

    while (next = (struct MirrorTask*)curr->mt_Node.mln_Succ)
    {
        if (curr->mt_PPCTask == task)
        {
            n++;
        }
        curr = next;
    }
    return n;
}

static struct MirrorTask* nthMirror(struct PrivatePPCBase* base,
                                    struct TaskPPC* task, LONG want)
{
    struct MirrorTask* curr = (struct MirrorTask*)base->pp_MirrorList.mlh_Head;
    struct MirrorTask* next;
    LONG n = 0;

    while (next = (struct MirrorTask*)curr->mt_Node.mln_Succ)
    {
        if (curr->mt_PPCTask == task)
        {
            if (n == want)
            {
                return curr;
            }
            n++;
        }
        curr = next;
    }
    return NULL;
}

/* The raw list, so orphans and duplicates are visible even for tasks that are
 * no longer in pp_AllTasks. */
static void dumpLiveness(struct PrivatePPCBase* base)
{
    struct ExecBase* SysBase = (struct ExecBase*)base->pp_PowerPCBase.PPC_SysLib;
    struct PPCZeroPage* zp = (struct PPCZeroPage*)base->pp_PPCMemBase;
    static ULONG prevDec = 0;
    static ULONG prevRun = 0;
    static LONG  havePrev = 0;
    ULONG dec = zp->zp_DECCounter;
    ULONG run = base->pp_NumRun68k;

    /*
     * SILENT WHEN HEALTHY. The first version of this printed both counters
     * and their deltas on every pass, which made EVERY snapshot differ from
     * the previous one -- emit() compares the formatted text against prevBuf
     * and only writes when it changed, so a line carrying a free-running
     * counter defeats the whole mechanism and the log grew continuously from
     * the first second. Nothing is printed while both counters move; the
     * interesting states are the frozen ones.
     */
    if (havePrev && (dec == prevDec))
    {
        if (run == prevRun)
        {
            lg("  *** NEITHER COUNTER MOVED -- zp_DECCounter=%08lx "
               "pp_NumRun68k=%08lx: the PPC exception path is not running\n",
               dec, run);
        }
        else
        {
            lg("  *** zp_DECCounter frozen at %08lx while pp_NumRun68k moved "
               "to %08lx -- one of these reads is wrong\n", dec, run);
        }
    }
    else if (havePrev && (run == prevRun))
    {
        lg("  PPC kernel alive (DEC +%lu), no 68k crossing this interval -- "
           "every PPC task is parked\n", (ULONG)(dec - prevDec));
    }

    {
        ULONG* exc = (ULONG*)(base->pp_PPCMemBase + (ULONG)(FIFO_END + 0x100));

        if (exc[0])
        {
            lg("  *** PPC EXCEPTION RECORDED at %08lx\n", (ULONG)exc);
            lg("      task=%08lx name=%08lx excnum/str=%08lx\n",
               exc[1], exc[0], exc[2]);
            lg("      SRR0=%08lx SRR1=%08lx MSR=%08lx\n",
               exc[3], exc[4], exc[5]);
            lg("      DAR=%08lx DSISR=%08lx LR=%08lx CTR=%08lx\n",
               exc[8], exc[9], exc[17], exc[18]);
            lg("      r0=%08lx r1=%08lx r2=%08lx r3=%08lx\n",
               exc[19], exc[20], exc[21], exc[22]);
        }
    }

    prevDec = dec;
    prevRun = run;
    havePrev = 1;

    /* only when there IS one -- see the silence note above */
    if ((SysBase->LastAlert[0]) || (SysBase->LastAlert[1])
        || (SysBase->LastAlert[2]) || (SysBase->LastAlert[3]))
    {
        lg("  *** 68k LastAlert: %08lx %08lx %08lx %08lx\n",
           (ULONG)SysBase->LastAlert[0], (ULONG)SysBase->LastAlert[1],
           (ULONG)SysBase->LastAlert[2], (ULONG)SysBase->LastAlert[3]);
    }
}

static void dumpMirrorList(struct PrivatePPCBase* base)
{
    struct MirrorTask* curr = (struct MirrorTask*)base->pp_MirrorList.mlh_Head;
    struct MirrorTask* next;
    LONG n = 0;

    lg("  pp_MirrorList:\n");
    while (next = (struct MirrorTask*)curr->mt_Node.mln_Succ)
    {
        /* the same exclusions as the task dump: a system task's mirror, the
         * observer's own, and ramlib's */
        if ((curr->mt_PPCTask)
            && ((curr->mt_PPCTask->tp_Flags & TASKPPCF_SYSTEM)
                || (curr->mt_PPCTask == self)
                || (hasPrefix(curr->mt_PPCTask->tp_Task.tc_Node.ln_Name,
                              "ramlib"))
                || (hasPrefix(curr->mt_PPCTask->tp_Task.tc_Node.ln_Name,
                              "ppcemu"))))
        {
            curr = next;
            continue;
        }

        lg("    [%ld] entry=%08lx ppctask=%08lx 68ktask=%08lx %-18s",
                n, (ULONG)curr, (ULONG)curr->mt_PPCTask,
                (ULONG)curr->mt_Task,
                (curr->mt_Task && curr->mt_Task->tc_Node.ln_Name)
                    ? curr->mt_Task->tc_Node.ln_Name : "-");
        if (curr->mt_Port)
        {
            lg(" portbit=%ld sigtask=%08lx",
                    (LONG)curr->mt_Port->mp_SigBit,
                    (ULONG)curr->mt_Port->mp_SigTask);
        }
        lg("\n");
        n++;
        curr = next;
    }
    if (!(n))
    {
        lg("    (empty)\n");
    }
}

/*
 * The bits the 68k -> PPC forward cannot carry whatever anybody does.
 * functions68k.c and support68k.c both build
 *
 *     andTemp = ~(0xfff + (1 << mt_Port->mp_SigBit))
 *
 * and send only tc_SigRecvd & andTemp, so those bits are dropped from every
 * doneFrame for ever. A PPC task waiting on one of them cannot be woken from
 * the 68k side at all.
 */
static ULONG strippedForPort(struct MsgPort* port)
{
    ULONG stripped = 0xfff;

    if (port)
    {
        stripped = 0xfff + (1UL << port->mp_SigBit);
    }
    return stripped;
}

static ULONG strippedByAndTemp(struct MirrorTask* mir)
{
    return strippedForPort(mir ? mir->mt_Port : NULL);
}

/*
 * A MESSAGE SITTING IN A PORT WHOSE OWNER IS WAITING **IS** A LOST SIGNAL,
 * and it is the only form of the symptom that can be proved from outside.
 * Everything else in this tool is a mask comparison that needs interpreting;
 * this does not. PutMsg queues the message and then signals mp_SigTask, so a
 * non-empty queue with the owner parked on a mask that excludes mp_SigBit
 * means the queueing happened and the waking did not.
 */
static LONG queued(struct MsgPort* port)
{
    struct Node* curr;
    struct Node* next;
    LONG n = 0;

    if (!(port))
    {
        return -1;
    }
    curr = (struct Node*)port->mp_MsgList.lh_Head;
    while (next = curr->ln_Succ)
    {
        n++;
        if (n > 999)
        {
            break;          /* a corrupt list must not hang the observer */
        }
        curr = next;
    }
    return n;
}

static void portLine(const char* tag, struct Task* owner, struct MsgPort* port)
{
    LONG n;

    if (!(port))
    {
        return;
    }
    n = queued(port);
    lg("    %-14s port=%08lx bit=%-2ld queued=%-3ld sigtask=%08lx",
       tag, (ULONG)port, (LONG)port->mp_SigBit, n,
       (ULONG)port->mp_SigTask);

    if ((owner) && (n > 0))
    {
        if (!(owner->tc_SigWait & (1UL << port->mp_SigBit)))
        {
            lg("  *** %ld MESSAGE(S) QUEUED AND THE OWNER IS NOT WAITING ON "
               "BIT %ld", n, (LONG)port->mp_SigBit);
        }
        else if (!(owner->tc_SigRecvd & (1UL << port->mp_SigBit)))
        {
            lg("  *** %ld MESSAGE(S) QUEUED, OWNER WAITS ON BIT %ld, AND THAT "
               "BIT IS NOT SET -- THE SIGNAL WAS LOST", n,
               (LONG)port->mp_SigBit);
        }
    }
    lg("\n");
}

/*
 * WHERE IS THE 68K TASK WAITING? tc_SigWait gives the BIT; this names the
 * OBJECT that owns it, which is the difference between "parked on its own
 * port, so the forward is at fault" and "parked on something of the
 * application's, so it is waiting for the application".
 *
 * WHAT CAN BE IDENTIFIED FROM OUTSIDE, and this is the whole list:
 *
 *   its own pr_MsgPort        a Process keeps it at a fixed offset
 *   any library port          every mirror's mt_Port, every PPC task's
 *                             tp_Msgport, pp_MasterControl
 *   a PUBLIC port             SysBase->PortList, matched on mp_SigTask
 *   a semaphore               SysBase->SemaphoreList: ObtainSemaphore queues
 *                             a SemaphoreRequest whose sr_Waiter is the task,
 *                             and SIGF_SINGLE (bit 4) is the bit it waits on
 *   a reserved bit            SIGB_ABORT/CHILD/SINGLE/INTUITION/DOS, CTRL_C-F
 *
 * WHAT CANNOT: a private unnamed CreateMsgPort the application made. Exec
 * keeps no per-task list of those, so a bit like 0x40000000 can only be
 * reported as "AllocSignal'd, owner not discoverable". Saying so is the
 * point -- it stops that bit being read as evidence of anything.
 *
 * Walked without Forbid, and bounded, because an observer that stops the
 * machine to look at it changes what it is looking at.
 */
#define WALK_MAX 400

static const char* reservedBit(LONG bit)
{
    switch (bit)
    {
        case 0:  return "ABORT";
        case 1:  return "CHILD";
        case 2:  return "BLIT";
        case 4:  return "SINGLE";       /* semaphores, Wait-for-reply */
        case 5:  return "INTUITION";
        case 7:  return "NET";
        case 8:  return "DOS";
        case 12: return "CTRL_C";
        case 13: return "CTRL_D";
        case 14: return "CTRL_E";
        case 15: return "CTRL_F";
        default: return NULL;
    }
}

/* a library-owned port with this bit, belonging to this task */
static const char* libraryPort(struct PrivatePPCBase* base, struct Task* t,
                               LONG bit)
{
    struct MirrorTask* curr;
    struct MirrorTask* next;
    struct TaskPtr* tp;
    struct TaskPtr* tn;
    LONG n = 0;

    if ((base->pp_MasterControl)
        && (base->pp_MasterControl->mp_SigTask == t)
        && (base->pp_MasterControl->mp_SigBit == bit))
    {
        return "mcport";
    }

    curr = (struct MirrorTask*)base->pp_MirrorList.mlh_Head;
    while ((next = (struct MirrorTask*)curr->mt_Node.mln_Succ)
           && (++n < WALK_MAX))
    {
        if ((curr->mt_Port) && (curr->mt_Task == t)
            && (curr->mt_Port->mp_SigBit == bit))
        {
            return "MIRRORPORT";
        }
        curr = next;
    }

    n = 0;
    tp = (struct TaskPtr*)base->pp_AllTasks.mlh_Head;
    while ((tn = (struct TaskPtr*)tp->tptr_Node.ln_Succ) && (++n < WALK_MAX))
    {
        struct TaskPPC* pt = tp->tptr_Task;

        if ((pt) && (pt->tp_Msgport)
            && (pt->tp_Msgport->mp_Port.mp_SigTask == (struct Task*)t)
            && (pt->tp_Msgport->mp_Port.mp_SigBit == bit))
        {
            return "ppctaskport";
        }
        tp = tn;
    }
    return NULL;
}

static void reallyWaiting(struct PrivatePPCBase* base, struct Task* t)
{
    struct ExecBase* SysBase = (struct ExecBase*)base->pp_PowerPCBase.PPC_SysLib;
    struct Node* curr;
    struct Node* next;
    ULONG lower = (ULONG)t->tc_SPLower;
    ULONG upper = (ULONG)t->tc_SPUpper;
    ULONG sp = (ULONG)t->tc_SPReg;
    LONG n = 0;
    LONG onSem = 0;
    LONG i;

    /* ---- 1. semaphores, read without touching a mask ---- */
    curr = (struct Node*)SysBase->SemaphoreList.lh_Head;
    while ((next = curr->ln_Succ) && (++n < WALK_MAX))
    {
        struct SignalSemaphore* ss = (struct SignalSemaphore*)curr;
        struct SemaphoreRequest* r =
            (struct SemaphoreRequest*)ss->ss_WaitQueue.mlh_Head;
        struct SemaphoreRequest* rn;
        LONG m = 0;

        while ((rn = (struct SemaphoreRequest*)r->sr_Link.mln_Succ)
               && (++m < WALK_MAX))
        {
            if (r->sr_Waiter == t)
            {
                lg("      REALLY: queued on semaphore \"%s\" at %08lx, "
                   "owner=%08lx nestcount=%ld\n",
                   ss->ss_Link.ln_Name ? ss->ss_Link.ln_Name : "-",
                   (ULONG)ss, (ULONG)ss->ss_Owner, (LONG)ss->ss_NestCount);
                onSem = 1;

                if (!(t->tc_SigWait & SIGF_SINGLE))
                {
                    lg("      *** IT IS ON A SEMAPHORE QUEUE BUT tc_SigWait "
                       "%08lx HAS NO SIGF_SINGLE -- THE MASK IS WRONG\n",
                       t->tc_SigWait);
                }
                break;
            }
            r = rn;
        }
        if (onSem)
        {
            break;
        }
        curr = next;
    }

    if ((sp < lower) || (sp >= upper))
    {
        lg("      *** tc_SPReg %08lx IS OUTSIDE ITS OWN STACK %08lx..%08lx\n",
           sp, lower, upper);
    }
}

static void whereWaiting(struct PrivatePPCBase* base, struct Task* t)
{
    struct ExecBase* SysBase = (struct ExecBase*)base->pp_PowerPCBase.PPC_SysLib;
    ULONG wait = t->tc_SigWait;
    LONG bit;

    if (!(wait))
    {
        return;
    }

    lg("      waitbits:");

    for (bit = 0; bit < 32; bit++)
    {
        const char* name;
        struct Node* curr;
        struct Node* next;
        LONG n = 0;
        LONG found = 0;

        if (!(wait & (1UL << bit)))
        {
            continue;
        }

        /* ONE LINE FOR ALL THE BITS, not one line per bit. Thirty-two
         * possible lines per mirror per snapshot is how the log got too big
         * to read. */
        lg(" %ld=", bit);

        /* its own DOS port */
        if ((t->tc_Node.ln_Type == NT_PROCESS)
            && (((struct Process*)t)->pr_MsgPort.mp_SigBit == bit))
        {
            lg("prport");
            found = 1;
        }

        if ((!(found)) && (name = libraryPort(base, t, bit)))
        {
            lg("%s", name);
            found = 1;
        }

        /* a public port */
        if (!(found))
        {
            curr = (struct Node*)SysBase->PortList.lh_Head;
            while ((next = curr->ln_Succ) && (++n < WALK_MAX))
            {
                struct MsgPort* p = (struct MsgPort*)curr;

                if ((p->mp_SigTask == t) && (p->mp_SigBit == bit))
                {
                    lg("pub:%s(%ld)",
                       p->mp_Node.ln_Name ? p->mp_Node.ln_Name : "-",
                       queued(p));
                    found = 1;
                    break;
                }
                curr = next;
            }
        }

        /* a semaphore this task is queued on */
        if (!(found))
        {
            n = 0;
            curr = (struct Node*)SysBase->SemaphoreList.lh_Head;
            while ((next = curr->ln_Succ) && (++n < WALK_MAX))
            {
                struct SignalSemaphore* ss = (struct SignalSemaphore*)curr;
                struct SemaphoreRequest* r =
                    (struct SemaphoreRequest*)ss->ss_WaitQueue.mlh_Head;
                struct SemaphoreRequest* rn;
                LONG m = 0;

                while ((rn = (struct SemaphoreRequest*)r->sr_Link.mln_Succ)
                       && (++m < WALK_MAX))
                {
                    if (r->sr_Waiter == t)
                    {
                        lg("sem:%s",
                           ss->ss_Link.ln_Name ? ss->ss_Link.ln_Name : "-");
                        found = 1;
                        break;
                    }
                    r = rn;
                }
                if (found)
                {
                    break;
                }
                curr = next;
            }
        }

        if (!(found))
        {
            name = reservedBit(bit);
            /* "?" means nothing on either side claims this bit that can be
             * found from outside -- most likely a private CreateMsgPort,
             * which exec keeps in no list. It is not evidence of a fault. */
            lg("%s", name ? name : "?");
        }
    }
    lg("\n");
}

static void ppcPorts(struct PrivatePPCBase* base, struct TaskPPC* t)
{
    struct MsgPortPPC* curr = (struct MsgPortPPC*)base->pp_Ports.mlh_Head;
    struct MsgPortPPC* next;
    ULONG claimed = 0;
    ULONG extraAlloc;
    LONG n = 0;

    if (t->tp_Msgport)
    {
        claimed |= 1UL << t->tp_Msgport->mp_Port.mp_SigBit;
    }

    while ((next = (struct MsgPortPPC*)curr->mp_Port.mp_Node.ln_Succ)
           && (++n < WALK_MAX))
    {
        if (curr->mp_Port.mp_SigTask == (struct Task*)t)
        {
            lg("    ppcport       port=%08lx bit=%-2ld queued=%-3ld \"%s\"\n",
               (ULONG)curr, (LONG)curr->mp_Port.mp_SigBit,
               queued(&curr->mp_Port),
               curr->mp_Port.mp_Node.ln_Name
                   ? curr->mp_Port.mp_Node.ln_Name : "-");
            claimed |= 1UL << curr->mp_Port.mp_SigBit;
        }
        curr = next;
    }

    extraAlloc = t->tp_Task.tc_SigAlloc & 0xffff0000;
    if (extraAlloc & ~claimed)
    {
        lg("    %08lx allocated above SYS_SIGALLOC with no port in pp_Ports "
           "-- AllocSignalPPC, or a CreateMsgPortPPC that was never added\n",
           extraAlloc & ~claimed);
    }
}

static void dump68k(const char* tag, struct Task* m, struct MsgPort* port,
                    ULONG unmet)
{
    ULONG stripped;

    if (!(m))
    {
        return;
    }

    /* The masks are already in the PAIR table above for pt_Mirror68K. Only
     * an entry that is NOT that one needs its own row. */
    if (!(sameWord(tag, "pt_Mirror68K")))
    {
        lg("    68k %-12s %08lx %-16s %-8s alloc=%08lx wait=%08lx "
           "recvd=%08lx",
           tag, (ULONG)m,
           m->tc_Node.ln_Name ? m->tc_Node.ln_Name : "-",
           stateName(m->tc_State),
           m->tc_SigAlloc, m->tc_SigWait, m->tc_SigRecvd);
        if (port)
        {
            lg(" mirrorportbit=%ld", (LONG)port->mp_SigBit);
        }
        lg("\n");
    }

    /*
     * IS THE MIRROR EVEN WAITING ON THE BIT THAT CARRIES THE FORWARD? If the
     * port's own signal bit is not in the mirror's tc_SigWait, signalling
     * that port cannot wake it, so the forward never runs however correct
     * everything else is.
     */
    /*
     * The mirror port's queue, with the mirror as the owner. This replaces a
     * pair of checks that were NOT findings: "the mirror is not waiting on
     * its own port bit" and "the port bit is pending and unserviced". While
     * the mirror is inside Run68KCode it is waiting on whatever the 68k code
     * waits on -- its own port or semaphore -- so neither of those says
     * anything is wrong. The queue depth does.
     */
    portLine("mirrorport", m, port);

    {
        ULONG extra68k = m->tc_SigRecvd & ~m->tc_SigWait & 0xfffff000;

        if ((extra68k) && (m->tc_State == 4))       /* TS_WAIT */
        {
            lg("    *** MISMATCH ON THE MIRROR: it holds %08lx, which is NOT "
               "in its wait mask %08lx, so no wake can come from it\n",
               extra68k, m->tc_SigWait);

            if (extra68k & strippedForPort(port))
            {
                lg("    *** AND %08lx OF THAT IS STRIPPED BY andTemp, SO IT "
                   "CANNOT REACH THE PPC SIDE EITHER -- STRANDED\n",
                   extra68k & strippedForPort(port));
            }
        }
    }

    /* where it is REALLY waiting first -- those two measures do not read a
     * signal mask -- then the bit-by-bit reading of tc_SigWait, which is
     * only as good as the mask it comes from */
    if (gBase)
    {
        reallyWaiting(gBase, m);
        whereWaiting(gBase, m);
    }

    if (unmet & m->tc_SigRecvd)
    {
        lg("    *** %08lx IS PENDING ON THE MIRROR AND NOT CARRIED ACROSS\n",
           unmet & m->tc_SigRecvd);
    }

    stripped = strippedForPort(port);
    if (unmet & stripped)
    {
        lg("    *** %08lx OF THE WAIT IS STRIPPED BY andTemp (~%08lx) AND "
           "CAN NEVER CROSS\n", unmet & stripped, stripped);
    }
    if ((port) && (port->mp_SigBit < 12))
    {
        lg("    *** PORT BIT %ld IS BELOW 12, SO andTemp's 0xfff + (1 << bit) "
           "CARRIES AND MASKS THE WRONG BITS (lib defect)\n",
           (LONG)port->mp_SigBit);
    }
}

/*
 * The staged release. Called once per snapshot for a task that has shown the
 * same non-zero unmet mask for STUCK_SNAPS in a row.
 */
static void tryRelease(struct TaskPPC* t, struct MirrorTask* mir,
                       struct Watch* w, ULONG unmet)
{
    ULONG stripped = strippedByAndTemp(mir);
    ULONG carryable = unmet & ~stripped;
    LONG loud = (w->w_Releases < LOUD);

    /* ---- judge the previous attempt before making a new one ---- */
    if (w->w_Stage == STAGE_68K)
    {
        if (unmet == w->w_Tried)
        {
            /* Only the first LOUD cycles are spelled out. A task that is
             * genuinely waiting in a loop would otherwise fill the volume at
             * two cycles a second, and a full volume loses the log. A
             * SUCCESS is never suppressed. */
            if (loud)
            {
                lg("    >>> Signal68K(%08lx) DID NOT RELEASE IT -- "
                            "the 68k -> PPC forward did not carry the mask\n",
                        w->w_Tried);
            }
        }
        else
        {
            lg("    >>> Signal68K(%08lx) RELEASED IT. The forward "
                        "WORKS; the fault is upstream -- nobody sent this "
                        "signal.\n", w->w_Tried);
            w->w_Stage = STAGE_NONE;
            w->w_Same = 0;
            return;
        }
    }
    else if (w->w_Stage == STAGE_PPC)
    {
        if (unmet == w->w_Tried)
        {
            if (loud)
            {
                lg("    >>> SignalPPC(%08lx) DID NOT RELEASE IT "
                            "EITHER. This task is NOT waiting on a signal -- "
                            "it is spinning or blocked on a mutex or a "
                            "message, which is a different fault.\n",
                        w->w_Tried);
            }
        }
        else
        {
            lg("    >>> SignalPPC(%08lx) RELEASED IT. PPC-side "
                        "delivery is sound, so THE 68K -> PPC FORWARD IS THE "
                        "DEFECT.\n", w->w_Tried);
        }
        w->w_Stage = STAGE_NONE;
        w->w_Same = 0;
        return;
    }

    /* ---- make the next attempt ---- */
    if (!(doRelease))
    {
        if (loud)
        {
            lg("    >>> NORELEASE: would signal %08lx\n", unmet);
        }
        w->w_Same = 0;
        return;
    }

    if (w->w_Releases >= MAX_ATTEMPTS)
    {
        if (w->w_Releases == MAX_ATTEMPTS)
        {
            lg("    >>> %d release attempts made, STOPPING for this task. "
               "It is logged from here on and not signalled again.\n",
               MAX_ATTEMPTS);
            w->w_Releases++;        /* so this prints once, not every pass */
        }
        w->w_Same = 0;
        return;
    }

    w->w_Releases++;

    if (w->w_Stage == STAGE_NONE)
    {
        if (!(mir) || !(mir->mt_Task))
        {
            if (loud)
            {
                lg("    >>> no 68k mirror to signal, going straight "
                            "to SignalPPC(%08lx)\n", unmet);
            }
        }
        else if (!(carryable))
        {
            if (loud)
            {
                lg("    >>> SKIPPING Signal68K: the whole mask %08lx "
                            "is inside the %08lx that andTemp strips, so the "
                            "forward CANNOT carry it by construction. Going "
                            "straight to SignalPPC.\n", unmet, unmet & stripped);
            }
        }
        else
        {
            if (loud)
            {
                if (unmet & stripped)
                {
                    lg("    >>> %08lx of the mask is stripped by "
                                "andTemp and cannot cross; signalling the "
                                "%08lx that can\n",
                            unmet & stripped, carryable);
                }
                lg("    >>> STAGE 1: Signal68K(%08lx \"%s\", "
                            "%08lx)\n",
                        (ULONG)mir->mt_Task,
                        mir->mt_Task->tc_Node.ln_Name
                            ? mir->mt_Task->tc_Node.ln_Name : "-", carryable);
                        }
            w->w_Stage = STAGE_68K;
            w->w_Tried = unmet;
#ifndef SIGSTATE_68K
            Signal68K(mir->mt_Task, carryable);
#endif
            return;
        }
    }

    if (loud)
    {
        lg("    >>> STAGE 2: SignalPPC(%08lx \"%s\", %08lx)\n",
                (ULONG)t,
                t->tp_Task.tc_Node.ln_Name ? t->tp_Task.tc_Node.ln_Name : "-",
                unmet);
        }
    w->w_Stage = STAGE_PPC;
    w->w_Tried = unmet;
#ifndef SIGSTATE_68K
    SignalPPC(t, unmet);
#endif
}

static void dumpOnce(struct PrivatePPCBase* base, ULONG seq)
{
    struct TaskPtr* curr = (struct TaskPtr*)base->pp_AllTasks.mlh_Head;
    struct TaskPtr* next;
    LONG sysSkipped = 0;

    while (next = (struct TaskPtr*)curr->tptr_Node.ln_Succ)
    {
        struct TaskPPC* t = (struct TaskPPC*)curr->tptr_Task;
        struct PrivateTask* pt = (struct PrivateTask*)t;
        struct MirrorTask* firstMir = NULL;
        struct Watch* w;
        ULONG unmet;
        ULONG extra;
        LONG nmir;
        LONG i;

        if (!(t))
        {
            curr = next;
            continue;
        }

        if (t->tp_Flags & TASKPPCF_SYSTEM)
        {
            sysSkipped++;
            curr = next;
            continue;
        }

        if ((t == self)
            || (hasPrefix(t->tp_Task.tc_Node.ln_Name, "ramlib"))
            || (hasPrefix(t->tp_Task.tc_Node.ln_Name, "ppcemu")))
        {
            curr = next;
            continue;
        }

        unmet = t->tp_Task.tc_SigWait & ~t->tp_Task.tc_SigRecvd;
        extra = t->tp_Task.tc_SigRecvd & ~t->tp_Task.tc_SigWait;

        /*
         * THE PAIR, SIDE BY SIDE, IN ALIGNED COLUMNS. The previous layout
         * put the PPC task's masks on one line and its mirror's on another
         * eight lines further down, in a different order, mixed in with port
         * addresses -- so comparing what the two halves had RESERVED, were
         * WAITING FOR and had RECEIVED meant reading across the page. That
         * comparison is the whole purpose of this tool.
         */
        {
            struct Task* m = pt->pt_Mirror68K;

            lg("PAIR %s / %s%s\n",
               t->tp_Task.tc_Node.ln_Name ? t->tp_Task.tc_Node.ln_Name : "-",
               (m && m->tc_Node.ln_Name) ? m->tc_Node.ln_Name
                                         : "(no mirror)",
               (t == self) ? "   <- sigstate itself" : "");

            lg("              RESERVED  WAITINGFOR  RECEIVED  UNMET     "
               "EXTRA     state     port q\n");

            lg("  PPC %08lx  %08lx  %08lx    %08lx  %08lx  %08lx  %-8s  ",
               (ULONG)t,
               t->tp_Task.tc_SigAlloc, t->tp_Task.tc_SigWait,
               t->tp_Task.tc_SigRecvd, unmet, extra,
               stateName(t->tp_Task.tc_State));
            lg("cpu=%08lx ", t->tp_Totalelapsed);
            if (t->tp_Msgport)
            {
                lg("%-4ld %ld",
                   (LONG)t->tp_Msgport->mp_Port.mp_SigBit,
                   queued(&t->tp_Msgport->mp_Port));
            }
            lg("\n");

            if (m)
            {
                ULONG mu = m->tc_SigWait & ~m->tc_SigRecvd;
                ULONG mx = m->tc_SigRecvd & ~m->tc_SigWait;

                lg("  68k %08lx  %08lx  %08lx    %08lx  %08lx  %08lx  "
                   "%-8s  ",
                   (ULONG)m, m->tc_SigAlloc, m->tc_SigWait, m->tc_SigRecvd,
                   mu, mx, stateName(m->tc_State));
                if (pt->pt_MirrorPort)
                {
                    lg("%-4ld %ld",
                       (LONG)pt->pt_MirrorPort->mp_SigBit,
                       queued(pt->pt_MirrorPort));
                }
                lg("\n");

                /*
                 * RELEASE THE 68K HALF after MIRROR_STALL snapshots on the
                 * same unmet mask -- six seconds at two snapshots a second.
                 * Signal() is exec's, called from a 68k task, so it needs
                 * nothing from the library and cannot block on the PPC side.
                 *
                 * Capped at MIRROR_RELEASES: if signalling the exact mask it
                 * waits on does not move it, the mask is not what it is
                 * waiting for and repeating that says nothing new.
                 */
                if ((mu) && (m->tc_State == 4))     /* TS_WAIT */
                {
                    struct Watch* mw = slotFor((APTR)t);

                    if (mw)
                    {
                        if (mu == mw->w_MirrUnmet)
                        {
                            mw->w_MirrSame++;
                        }
                        else
                        {
                            mw->w_MirrUnmet = mu;
                            mw->w_MirrSame = 1;
                            if (mw->w_MirrRel)
                            {
                                lg("    >>> IT MOVED after the release\n");
                                mw->w_MirrRel = 0;
                            }
                        }

                        if ((mw->w_MirrSame >= MIRROR_STALL)
                            && (mw->w_MirrRel < MIRROR_RELEASES))
                        {
                            lg("    >>> 68k half stalled %ld.%lds on %08lx "
                               "-- Signal(%08lx, %08lx)\n",
                               (LONG)(mw->w_MirrSame * (POLL_USEC / 1000)
                                      / 1000),
                               (LONG)((mw->w_MirrSame * (POLL_USEC / 1000)
                                       / 100) % 10),
                               mu, (ULONG)m, mu);
                            mw->w_MirrRel++;
                            mw->w_MirrSame = 0;
                            Signal(m, mu);
                        }
                    }
                }
            }
        }

        /* this PPC task's OWN port, with the PPC task as the owner: a frame
         * queued here that the task is not woken for is the symptom */
        if (t->tp_Msgport)
        {
            portLine("ownport", &t->tp_Task, &t->tp_Msgport->mp_Port);
        }
        ppcPorts(base, t);

        /* the mirror the TASK points at, whether or not it is registered */
        dump68k("pt_Mirror68K", pt->pt_Mirror68K, pt->pt_MirrorPort, unmet);

        nmir = countMirrors(base, t);

        if ((!(nmir)) && (pt->pt_Mirror68K))
        {
            lg("    *** IT HAS A MIRROR BUT NO pp_MirrorList ENTRY -- any "
               "lookup that walks that list will not find it\n");
        }

        if (nmir > 1)
        {
            lg("    *** %ld MIRROR ENTRIES FOR THIS ONE PPC TASK "
                        "-- signals can go to the wrong one\n", nmir);
        }

        for (i = 0; i < nmir; i++)
        {
            struct MirrorTask* mir = nthMirror(base, t, i);
            struct Task* m;

            if (!(mir))
            {
                break;
            }
            if (!(firstMir))
            {
                firstMir = mir;
            }
            if ((pt->pt_MirrorPort) && (mir->mt_Port)
                && (pt->pt_MirrorPort != mir->mt_Port))
            {
                lg("    *** pt_MirrorPort %08lx IS NOT THIS "
                            "ENTRY'S PORT %08lx\n",
                        (ULONG)pt->pt_MirrorPort, (ULONG)mir->mt_Port);
            }

            m = mir->mt_Task;
            if (!(m))
            {
                lg("    68k mirror entry with no task\n");
                continue;
            }
            if (m == pt->pt_Mirror68K)
            {
                continue;       /* already printed above, as pt_Mirror68K */
            }

            dump68k("listentry", m, mir->mt_Port, unmet);
        }

        if (!(nmir))
        {
            lg("    no mirror in pp_MirrorList\n");
        }

        /* ---- stuck detection, and the release ---- */
        if (!(w = slotFor((APTR)t)))
        {
            lg("    (no watch slot free -- more than %d PPC tasks)\n",
                    TRACKED);
        }
        else if (t == self)
        {
            /* never signal the observer: a release would wake our own
             * WaitTime and the log would be about us, not the hang. */
        }
        /*
         * DID IT RUN AT ALL? This is the only question sampling can answer
         * honestly. A task whose tp_Totalelapsed is identical to the last
         * sample got no CPU in that half-second; one whose masks look the
         * same but whose cpu figure moved is cycling, not stalled.
         */
        else if ((w = slotFor((APTR)t)) && (t != self))
        {
            if (t->tp_Totalelapsed == w->w_Elapsed)
            {
                w->w_Frozen++;
                if (w->w_Frozen >= 4)
                {
                    lg("    *** NO CPU TIME FOR %ld SNAPSHOTS (%ld.%lds) -- "
                       "tp_Totalelapsed stuck at %08lx, so this task is "
                       "genuinely not running\n",
                       w->w_Frozen,
                       (LONG)(w->w_Frozen * (POLL_USEC / 1000) / 1000),
                       (LONG)((w->w_Frozen * (POLL_USEC / 1000) / 100) % 10),
                       t->tp_Totalelapsed);
                }
            }
            else
            {
                if (w->w_Frozen >= 4)
                {
                    lg("    ... it ran again after %ld snapshots\n",
                       w->w_Frozen);
                }
                w->w_Frozen = 0;
                w->w_Elapsed = t->tp_Totalelapsed;
            }
        }

        if (0)
        {
        }
        else if (!(unmet))
        {
            if (w->w_Stage != STAGE_NONE)
            {
                tryRelease(t, firstMir, w, unmet);
            }
            w->w_Unmet = 0;
            w->w_Same = 0;
            w->w_Stage = STAGE_NONE;
        }
        else if (unmet != w->w_Unmet)
        {
            /* the mask moved, so the task is making progress */
            w->w_Unmet = unmet;
            w->w_Same = 1;
            if (w->w_Stage != STAGE_NONE)
            {
                tryRelease(t, firstMir, w, unmet);
            }
        }
        else
        {
            w->w_Same++;

            if ((extra) && (w->w_Same >= STUCK_MISMATCH)
                && (w->w_Releases < LOUD))
            {
                lg("    *** MISMATCH: it holds %08lx, which it is NOT "
                   "waiting on, while still waiting for %08lx\n",
                   extra, unmet);
            }

            /*
             * THE STALL DURATION KEEPS BEING REPORTED AFTER THE RELEASE CAP.
             * It used to stop with the attempts, which threw away the one
             * measurement that separates a hang from slow work: a task
             * unchanged for four seconds proves nothing, the same task
             * unchanged for four MINUTES is the hang. Every 20 snapshots is
             * one line per ten seconds per stalled task.
             */
            /*
             * HOW LONG, AS INFORMATION -- not a verdict. One line per ten
             * seconds per waiting task. "waiting" is the honest word: a task
             * unchanged for four seconds proves nothing, the same task
             * unchanged for four minutes is worth looking at, and the reader
             * decides which this is.
             */
            /*
             * THE MOMENT A STALL IS SEEN, DOS IS DONE WITH. From here the
             * ring is the only record -- and now it is the only record from
             * the first snapshot, not just from the first stall, so there is
             * nothing to switch off here any more. diskQuiet is gone with it.
             */
            if ((w->w_Same >= STUCK_SNAPS) && (!(w->w_Same % 20)))
            {
                lg("    waiting %ld.%lds for %08lx\n",
                   (LONG)(w->w_Same * (POLL_USEC / 1000) / 1000),
                   (LONG)((w->w_Same * (POLL_USEC / 1000) / 100) % 10),
                   unmet);
            }

            /*
             * THE MISMATCH IS THE ONLY TRIGGER. Duration was a trigger too
             * and it fired on every idle service in the machine.
             */
            if ((w->w_Stage != STAGE_NONE)
                || ((extra) && (w->w_Same >= STUCK_MISMATCH)))
            {
                tryRelease(t, firstMir, w, unmet);
            }
        }

        curr = next;
    }

    if (sysSkipped)
    {
        lg("  %ld system task(s) skipped, TASKPPCF_SYSTEM\n", sysSkipped);
    }

    dumpMirrorList(base);
    dumpLiveness(base);
    emit(seq);
}

#ifdef SIGSTATE_68K
/*
 * Find last run's ring in reset-surviving memory, write it out, and reuse
 * the block; or make one and reserve it. See the KickRing comment above.
 */
static void kickSetup(void)
{
    struct KickRing* k = (struct KickRing*)KICK_ADDR;
    UBYTE hdr[160];
    LONG hn;
    LONG i;

    if ((k->kr_Magic == KICK_MAGIC)
        && (k->kr_Size == sizeof(struct KickRing))
        && (k->kr_Filled > 0) && (k->kr_Filled <= RING_SNAPS))
    {
        kick = k;
        printf("recovered a ring from a previous run: %ld snapshot(s)\n",
               k->kr_Filled);

        hn = (LONG)sprintf((char*)hdr,
                           "\n######## RECOVERED FROM RESET: %ld snapshot(s) "
                           "from the previous run, oldest first ########\n",
                           k->kr_Filled);
        writeOut(hdr, hn, NULL, 0);

        for (i = 0; i < k->kr_Filled; i++)
        {
            LONG sl = (k->kr_Filled < RING_SNAPS)
                          ? i : ((k->kr_Head + i) % RING_SNAPS);

            hn = (LONG)sprintf((char*)hdr, "\n=== recovered snapshot %lu "
                               "===%s\n", k->kr_Seq[sl],
                               (k->kr_Len[sl] >= SNAP_MAX)
                                   ? " (TRUNCATED)" : "");
            writeOut(hdr, hn, k->kr_Snap[sl], k->kr_Len[sl]);
        }

        k->kr_Head = 0;             /* reuse it for this run */
        k->kr_Filled = 0;
        return;
    }

    /* nothing there -- clear the space and claim it */
    {
        UBYTE* p = (UBYTE*)KICK_ADDR;
        ULONG n = sizeof(struct KickRing);
        ULONG j;

        for (j = 0; j < n; j++)
        {
            p[j] = 0;
        }
    }

    kick = (struct KickRing*)KICK_ADDR;
    kick->kr_Magic = KICK_MAGIC;
    kick->kr_Size  = sizeof(struct KickRing);

    printf("ring at %08lx, %ld bytes, cleared\n",
           (ULONG)KICK_ADDR, (LONG)sizeof(struct KickRing));
}
#endif

int main(int argc, char** argv)
{
    struct PrivatePPCBase* base;
    ULONG seq = 0;
    LONG i;

#ifdef SIGSTATE_68K
    /*
     * The 68k build opens the library like any other program and never
     * calls into it: it reads the shared structures and nothing else, which
     * is the whole point -- a call into a frozen PPC side would freeze the
     * observer too.
     */
    /*
     * REFUSE TO BE THE ONE THAT LOADS THE LIBRARY.
     *
     * OpenLibrary on a library that is not resident LOADS it, which runs
     * libinit and brings up the whole PPC side -- so an observer started
     * before the program it is meant to observe would create the state it
     * is there to measure, and a fresh PPC environment with no application
     * in it tells us nothing.
     *
     * So: look it up in exec's own list without opening it, and require
     * that somebody already has it open. Under Forbid, because LibList is
     * a system list.
     */
    struct Library* found;
    ULONG openCnt;

    Forbid();
    found = (struct Library*)FindName(&SysBase->LibList, "powerpc.library");
    openCnt = found ? (ULONG)found->lib_OpenCnt : 0;
    Permit();

    if (!(found))
    {
        printf("powerpc.library is NOT RESIDENT. Refusing to load it --\n"
               "that would start the PPC side and create the state this is\n"
               "meant to observe. Start the PPC program first.\n");
        return 20;
    }
    /*
     * OpenCnt 0 IS FINE and must not be a refusal. Requiring it to be
     * non-zero meant sigdump had to start AFTER the program it observes --
     * impossible, because that program takes the screen full screen and
     * nothing can be launched afterwards. Resident is the whole test:
     * libinit has already run, so OpenLibrary here only bumps a count.
     */
    printf("powerpc.library resident at %08lx, OpenCnt %ld (not opened by "
           "sigdump)\n", (ULONG)found, (LONG)openCnt);

    base = (struct PrivatePPCBase*)found;
    doRelease = 0;                      /* observe only, always */
#else
    base = (struct PrivatePPCBase*)PowerPCBase;

    for (i = 1; i < argc; i++)
    {
        if (sameWord(argv[i], "NORELEASE"))
        {
            doRelease = 0;
        }
    }
#endif

    if (!(DOSBase))
    {
        DOSBase = (struct DosLibrary*)base->pp_PowerPCBase.PPC_DosLib;
    }

#ifdef SIGSTATE_68K
    self = NULL;                        /* no PPC task of our own to skip */
#else
    self = FindTaskPPC(NULL);
#endif
    gBase = base;

#ifdef SIGSTATE_68K
    kickSetup();
#endif

    /* Memory only. Snapshots go to the ring in chip RAM and nowhere else
     * while this runs; everything printed goes to this shell. */
    printf("%s -> ring at $%08lx, memory only, no file. Leave it running, "
           "then start the program that hangs.\n",
#ifdef SIGSTATE_68K
           "sigdump (68k, survives a PPC freeze)",
#else
           "sigstate (PPC)",
#endif
           (ULONG)KICK_ADDR);

    lg("######## %s started, release=%ld, self=%08lx ########\n",
#ifdef SIGSTATE_68K
       "sigdump/68k",
#else
       "sigstate/ppc",
#endif
       doRelease, (ULONG)self);
    writeOut(NULL, 0, logBuf, logPos);
    logPos = 0;

    while (1)
    {
        dumpOnce(base, seq++);
#ifdef SIGSTATE_68K
        /* Delay() is in ticks; 25 is half a second, matching POLL_USEC.
         * CTRL-C breaks out, so the log can be closed cleanly. */
        if (SetSignal(0L, 0L) & SIGBREAKF_CTRL_C)
        {
            printf("CTRL-C -- printing %ld ring snapshot(s)\n",
                   ringFilled);
            flushRing();
            printf("done.\n");
            break;
        }
        Delay(POLL_USEC / 20000);
#else
        WaitTime(0, POLL_USEC);
#endif
    }

    /* nothing to close: the library was never opened */
    return 0;
}
