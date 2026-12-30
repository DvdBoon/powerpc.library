/*
 * mirrorend.c -- a 68k program: what is left when one half of a pair goes, the 68k program that called RunPPC or its PPC task.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/tasks.h>
#include <exec/execbase.h>
#include <exec/ports.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/powerpc.h>
#include "../constants.h"
#include "../libstructs.h"
#pragma pack(pop)

#include <stdio.h>

#define _LVOSetCachePPC     -510
#define _LVODeleteTaskPPC_  -342

#define STACKBYTES      16384
#define SPIN_TICKS      8000000UL       /* about 0.3 s at a 25 MHz time base */
#define ROUNDS          4

/* the PPC block: the four functions and a PPCArgs for the one that calls Run68K */
#define AT_ADD          0x000
#define AT_CRASH        0x020
#define AT_SPIN         0x040
#define AT_CALL         0x080
#define AT_ARGS         0x100
#define BLOCK_BYTES     0x200

/* addi r3,r3,1 / blr */
static const ULONG codeAdd[]   = { 0x38630001UL, 0x4E800020UL };
/* an illegal instruction */
static const ULONG codeCrash[] = { 0x00000000UL, 0x4E800020UL };
/* spin for r3 time base ticks: mftb r4 / 1: mftb r5 / subf r5,r4,r5 / cmplw r5,r3 / blt 1b / blr */
static const ULONG codeSpin[]  = { 0x7C8C42E6UL, 0x7CAC42E6UL, 0x7CA42850UL, 0x7C051840UL,
                                   0x4180FFF4UL, 0x4E800020UL };
/* r3 = the base, r4 = a PPCArgs, r5 = ticks: spin, then Run68K ("lwz r0,-298(r3)") */
static const ULONG codeCall[]  = { 0x9421FFC0UL, 0x7C0802A6UL, 0x90010038UL,    /* stwu r1,-64 / mflr r0 / stw r0,56(r1) */
                                   0x7CCC42E6UL, 0x7CEC42E6UL, 0x7CE63850UL,    /* mftb r6 / 1: mftb r7 / subf r7,r6,r7 */
                                   0x7C072840UL, 0x4180FFF4UL,                  /* cmplw r7,r5 / blt 1b */
                                   0x8003FED6UL, 0x7C0803A6UL, 0x4E800021UL,    /* lwz r0,-298(r3) / mtlr r0 / blrl */
                                   0x80010038UL, 0x7C0803A6UL, 0x38210040UL,    /* lwz r0,56(r1) / mtlr r0 / addi r1,r1,64 */
                                   0x4E800020UL };                              /* blr */

struct PPCBase* PowerPCBase = NULL;

static struct PrivatePPCBase* g_base;
static UBYTE*                 g_block;

static int fails, skips;

/* what the "programs" report */
static volatile ULONG g_done;
static volatile LONG  g_rc[6];
static volatile ULONG g_r3;
static volatile ULONG g_called;
static volatile ULONG g_go;

struct Prog
{
    struct Task* t;
    UBYTE*       stack;
};

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-60s got %-10ld want %-10ld  %s\n", what, got, want, ok ? "ok" : "FAIL");
    fflush(stdout);
}

/* ---- RunPPC ---- */

static void clearArgs(struct PPCArgs* pa)
{
    LONG i;

    for (i = 0; i < (LONG)(sizeof(*pa) / 4); i++)
    {
        ((ULONG*)pa)[i] = 0;
    }
}

/* one of the functions in the block; the first argument in r3 */
static LONG callBlock(struct PPCArgs* pa, ULONG at, ULONG flags, ULONG r3)
{
    clearArgs(pa);
    pa->PP_Code    = (APTR)(g_block + at);
    pa->PP_Flags   = flags;
    pa->PP_Regs[0] = r3;
    return RunPPC(pa);
}

/* a library function on the PPC side: r3 the base, r4 to r6 the arguments */
static LONG callLib(LONG lvo, ULONG r4, ULONG r5, ULONG r6)
{
    struct PPCArgs pa;

    clearArgs(&pa);
    pa.PP_Code    = (APTR)PowerPCBase;
    pa.PP_Offset  = lvo;
    pa.PP_Regs[0] = (ULONG)PowerPCBase;
    pa.PP_Regs[1] = r4;
    pa.PP_Regs[8] = r5;
    pa.PP_Regs[9] = r6;
    return RunPPC(&pa);
}

/* the PPCArgs of the function that calls Run68K: a routine of this program */
static void setArgs(void (*routine)(void))
{
    struct PPCArgs* pa = (struct PPCArgs*)(g_block + AT_ARGS);

    clearArgs(pa);
    pa->PP_Code     = (APTR)routine;
    pa->PP_Regs[14] = (ULONG)SysBase;           /* a6 */
    CacheClearU();
    callLib(_LVOSetCachePPC, CACHE_DCACHEINV, (ULONG)pa, sizeof(struct PPCArgs));
}

static LONG callCall(struct PPCArgs* pa, ULONG flags, ULONG ticks)
{
    clearArgs(pa);
    pa->PP_Code    = (APTR)(g_block + AT_CALL);
    pa->PP_Flags   = flags;
    pa->PP_Regs[0] = (ULONG)PowerPCBase;
    pa->PP_Regs[1] = (ULONG)(g_block + AT_ARGS);
    pa->PP_Regs[8] = ticks;
    return RunPPC(pa);
}

/* ---- the library's counts ---- */

static ULONG ppcTasks(void)
{
    return *(volatile ULONG*)&g_base->pp_NumAllTasks;
}

static ULONG readLong(ULONG address)
{
    return *(volatile ULONG*)address;
}

/* the free frames of the PPC-to-68k list, once two readings agree; 0 if this card's are not read */
static ULONG freeFrames(void)
{
    ULONG head, tail, now = 0, last = 0xFFFFFFFFUL, tries;

    for (tries = 0; tries < 50; tries++)
    {
        switch (g_base->pp_DeviceID)
        {
            case DEVICE_HARRIER:
            {
                head = readLong(g_base->pp_BridgeConfig + XCSR_MIOFH);
                tail = readLong(g_base->pp_BridgeConfig + XCSR_MIOFT);
                break;
            }
            case DEVICE_MPC8343E:
            case DEVICE_MPC8314E:
            {
                volatile struct killFIFO* fifo = (volatile struct killFIFO*)(g_base->pp_PPCMemBase + FIFO_END);

                head = fifo->kf_MIOFH;
                tail = fifo->kf_MIOFT;
                break;
            }
            default:
            {
                return 0;
            }
        }
        now = ((head - tail) & 0x3FFF) / 4;
        if (now == last)
        {
            break;
        }
        last = now;
        Delay(5);
    }
    return now;
}

/* wait until the count is back, or for so many ticks of 1/50 s; the count */
static ULONG tasksBack(ULONG want, ULONG ticks)
{
    while ((ppcTasks() != want) && (ticks--))
    {
        Delay(1);
    }
    return ppcTasks();
}

/* ---- the "programs" ---- */

/*
 * A task in chip RAM, typed NT_PROCESS, its Process structure all zeros but for what
 * AddTask needs (tests/patches68k.c does the same). It makes no dos call.
 */
static int startProg(struct Prog* p, void (*body)(void), const char* name)
{
    struct Task* t;

    p->t     = (struct Task*)AllocMem(sizeof(struct Process), MEMF_CHIP | MEMF_CLEAR);
    p->stack = (UBYTE*)AllocMem(STACKBYTES, MEMF_CHIP | MEMF_CLEAR);
    if ((!(p->t)) || (!(p->stack)))
    {
        if (p->t)     FreeMem(p->t, sizeof(struct Process));
        if (p->stack) FreeMem(p->stack, STACKBYTES);
        printf("  no memory for a task\n");
        fails++;
        return 0;
    }
    t = p->t;
    t->tc_Node.ln_Type         = NT_PROCESS;
    t->tc_Node.ln_Name         = (char*)name;
    t->tc_SPLower              = p->stack;
    t->tc_SPUpper              = (APTR)(p->stack + STACKBYTES);
    t->tc_SPReg                = t->tc_SPUpper;
    t->tc_MemEntry.lh_Head     = (struct Node*)&t->tc_MemEntry.lh_Tail;
    t->tc_MemEntry.lh_TailPred = (struct Node*)&t->tc_MemEntry.lh_Head;
    g_done = 0;
    AddTask(t, (APTR)body, NULL);
    return 1;
}

/* wait for the flag a program sets last; 1 if it came */
static int waitDone(ULONG ticks)
{
    while ((!g_done) && (ticks--))
    {
        Delay(1);
    }
    return g_done ? 1 : 0;
}

static void freeProg(struct Prog* p)
{
    Delay(15);                                  /* its RemTask(NULL) is over */
    FreeMem(p->stack, STACKBYTES);
    FreeMem(p->t, sizeof(struct Process));
}

/* a program that ends by itself; 0 if it had to be removed */
static int runProg(void (*body)(void), const char* name, ULONG ticks)
{
    struct Prog p;
    int         ended;

    if (!startProg(&p, body, name))
    {
        return 0;
    }
    if (!(ended = waitDone(ticks)))
    {
        printf("  (%s did not end: removed)\n", name);
        RemTask(p.t);
    }
    freeProg(&p);
    return ended;
}

/* every program ends through exec's RemTask, which the library patches; none is static:
 * their addresses go to AddTask */
static void endProg(void)
{
    g_done = 1;
    RemTask(NULL);
}

void syncProg(void)
{
    struct PPCArgs pa;

    g_rc[0] = callBlock(&pa, AT_ADD, 0, 41);
    g_r3    = pa.PP_Regs[0];
    endProg();
}

/* its RunPPC is over and its entry stays: it waits to be removed, or for CTRL_F to go on */
void idleProg(void)
{
    struct PPCArgs pa;

    g_rc[0] = callBlock(&pa, AT_ADD, 0, 41);
    g_done  = 1;
    Wait(SIGBREAKF_CTRL_F);
    g_rc[1] = callBlock(&pa, AT_ADD, 0, 50);
    g_r3    = pa.PP_Regs[0];
    endProg();
}

/* the reply is on the port when it ends: this program sets g_go half a second later */
void replyProg(void)
{
    struct PPCArgs pa;
    ULONG          i;

    g_rc[0] = callBlock(&pa, AT_ADD, PPF_ASYNC, 41);
    for (i = 0; (i < 50000000UL) && (!g_go); i++)
    {
        /* no dos call: this is not a real process */
    }
    endProg();
}

/* gone while the PPC function still runs */
void earlyProg(void)
{
    struct PPCArgs pa;

    g_rc[0] = callBlock(&pa, AT_SPIN, PPF_ASYNC, SPIN_TICKS);
    endProg();
}

void lateRoutine(void)
{
    g_called++;
}

void lateProg(void)
{
    struct PPCArgs pa;

    g_rc[0] = callCall(&pa, PPF_ASYNC, SPIN_TICKS);
    endProg();
}

void crashProg(void)
{
    struct PPCArgs pa;

    g_rc[0] = callBlock(&pa, AT_CRASH, 0, 0);
    g_rc[1] = callBlock(&pa, AT_ADD, 0, 41);
    g_r3    = pa.PP_Regs[0];
    endProg();
}

void asyncCrashProg(void)
{
    struct PPCArgs pa;

    g_rc[0] = callBlock(&pa, AT_CRASH, PPF_ASYNC, 0);
    g_rc[1] = WaitForPPC(&pa);
    g_rc[2] = callBlock(&pa, AT_ADD, 0, 41);
    g_r3    = pa.PP_Regs[0];
    endProg();
}

/* called by the PPC with Run68K, on the program's own 68k side */
void nestedRoutine(void)
{
    struct PPCArgs pa;

    g_rc[1] = callBlock(&pa, AT_CRASH, 0, 0);
    g_rc[2] = callBlock(&pa, AT_ADD, 0, 41);
}

void nestedProg(void)
{
    struct PPCArgs pa;

    g_rc[0] = callCall(&pa, 0, 1);
    g_rc[3] = callBlock(&pa, AT_ADD, 0, 41);
    g_r3    = pa.PP_Regs[0];
    endProg();
}

static void clearResults(void)
{
    ULONG i;

    for (i = 0; i < 6; i++)
    {
        g_rc[i] = -1;
    }
    g_r3     = 0;
    g_called = 0;
    g_go     = 0;
}

/* a program's entry on the library's list: its port's signal bit and its PPC task */
static int findEntry(struct Task* task, LONG* bit, ULONG* ppcTask)
{
    struct MinNode* n;
    int             found = 0;

    Forbid();
    for (n = g_base->pp_MirrorList.mlh_Head; n->mln_Succ; n = n->mln_Succ)
    {
        struct MirrorTask* m = (struct MirrorTask*)n;

        if (m->mt_Task == task)
        {
            *bit     = (LONG)m->mt_Port->mp_SigBit;
            *ppcTask = (ULONG)m->mt_PPCTask;
            found    = 1;
            break;
        }
    }
    Permit();
    return found;
}

/* ---- the parts ---- */

static void partRemove(ULONG tasks)
{
    struct Prog p;
    LONG        bit = -1, mine;
    ULONG       ppcTask = 0, kept;

    clearResults();
    if (!startProg(&p, idleProg, "mirrorend-idle"))
    {
        return;
    }
    if ((!waitDone(250)) || (!findEntry(p.t, &bit, &ppcTask)))
    {
        printf("  the program's entry was not found\n");
        fails++;
        RemTask(p.t);
        freeProg(&p);
        return;
    }
    mine = AllocSignal(bit);                    /* -1: this program has that bit already */
    RemTask(p.t);
    kept = (FindTask(NULL)->tc_SigAlloc >> bit) & 1;
    printf("  (the other program's port has signal %ld)\n", bit);
    check("2  RemTask of another program: this one keeps that signal", kept, 1);
    if (!kept)
    {
        AllocSignal(bit);                       /* put it back: it may be in use here */
    }
    if (mine >= 0)
    {
        FreeSignal(mine);
    }
    check("2  the PPC tasks after it", tasksBack(tasks, 100), tasks);
    freeProg(&p);
}

/* four programs that end with an asynchronous call out */
static void partAsync(const char* number, void (*body)(void), ULONG tasks, ULONG frames, ULONG after)
{
    char        what[80];
    struct Prog p;
    ULONG       i, now;

    for (i = 0; i < ROUNDS; i++)
    {
        clearResults();
        if (!startProg(&p, body, "mirrorend-async"))
        {
            return;
        }
        Delay(25);
        g_go = 1;                               /* replyProg waits for it: the reply is there by now */
        if (!waitDone(250))
        {
            printf("  (the program did not end: removed)\n");
            fails++;
            RemTask(p.t);
        }
        freeProg(&p);
        Delay(after);
    }
    sprintf(what, "%s  the PPC tasks after four such programs", number);
    check(what, tasksBack(tasks, 150), tasks);
    now = freeFrames();
    if (frames)
    {
        sprintf(what, "%s  the free frames after them", number);
        check(what, now, frames);
    }
}

static void partLate(ULONG tasks)
{
    clearResults();
    setArgs(lateRoutine);
    runProg(lateProg, "mirrorend-late", 250);
    Delay(50);
    check("5  a Run68K after the program's end: calls of the routine", g_called, 0);
    check("5  the PPC tasks after it", tasksBack(tasks, 150), tasks);
}

static void partDeleted(ULONG tasks)
{
    struct Prog p;
    LONG        bit = -1;
    ULONG       ppcTask = 0, gone = 1;

    clearResults();
    if (!startProg(&p, idleProg, "mirrorend-deleted"))
    {
        return;
    }
    if ((!waitDone(250)) || (!findEntry(p.t, &bit, &ppcTask)) || (!ppcTask))
    {
        printf("  the program's PPC task was not found\n");
        fails++;
        RemTask(p.t);
        freeProg(&p);
        return;
    }
    callLib(_LVODeleteTaskPPC_, ppcTask, 0, 0);
    Delay(10);
    findEntry(p.t, &bit, &gone);
    check("6  its PPC task deleted: the entry's PPC task", gone, 0);
    g_done = 0;
    Signal(p.t, SIGBREAKF_CTRL_F);
    if (!waitDone(250))
    {
        printf("  (its next RunPPC did not return: removed)\n");
        RemTask(p.t);
    }
    check("6  its next RunPPC returns PPERR_SUCCESS", (ULONG)g_rc[1], PPERR_SUCCESS);
    check("6  and runs the function: 50 + 1", g_r3, 51);
    freeProg(&p);
    check("6  the PPC tasks after it", tasksBack(tasks, 150), tasks);
}

static void partMemory(ULONG before)
{
    ULONG now = 0, secs;

    for (secs = 0; secs < 20; secs++)
    {
        now = AvailMem(MEMF_PPC);
        if ((now + 65536UL) >= before)
        {
            break;
        }
        Delay(50);
    }
    printf("  (free PPC memory: %lu before, %lu after %lu s)\n", before, now, secs);
    check("7  the PPC memory came back (within 64 KB)", ((now + 65536UL) >= before) ? 1 : 0, 1);
}

int main(void)
{
    struct PPCArgs pa;
    ULONG          tasks, frames, mem, i;
    int            failsBefore, unsafe = 0;
    LONG           rc;

    printf("mirrorend -- what is left when a program or its PPC task goes\n\n");

    if (!(PowerPCBase = (struct PPCBase*)OpenLibrary("powerpc.library", 15)))
    {
        printf("  powerpc.library would not open\n\nFAIL\n");
        return 20;
    }
    g_base = (struct PrivatePPCBase*)PowerPCBase;
    if (PowerPCBase->PPC_LibNode.lib_IdString)
    {
        printf("  %s\n", (char*)PowerPCBase->PPC_LibNode.lib_IdString);
    }
    if (!(g_block = (UBYTE*)AllocVec32(BLOCK_BYTES, MEMF_PUBLIC | MEMF_CLEAR)))
    {
        printf("  AllocVec32 failed\n\nFAIL\n");
        CloseLibrary((struct Library*)PowerPCBase);
        return 20;
    }
    for (i = 0; i < (sizeof(codeAdd) / 4); i++)     ((ULONG*)(g_block + AT_ADD))[i]   = codeAdd[i];
    for (i = 0; i < (sizeof(codeCrash) / 4); i++)   ((ULONG*)(g_block + AT_CRASH))[i] = codeCrash[i];
    for (i = 0; i < (sizeof(codeSpin) / 4); i++)    ((ULONG*)(g_block + AT_SPIN))[i]  = codeSpin[i];
    for (i = 0; i < (sizeof(codeCall) / 4); i++)    ((ULONG*)(g_block + AT_CALL))[i]  = codeCall[i];
    CacheClearU();
    callLib(_LVOSetCachePPC, CACHE_DCACHEINV, (ULONG)g_block, BLOCK_BYTES);
    callLib(_LVOSetCachePPC, CACHE_ICACHEINV, (ULONG)g_block, BLOCK_BYTES);

    /* 0: this program's own calls, and its entry and PPC task are there from here on */
    rc = callBlock(&pa, AT_ADD, 0, 41);
    check("0  RunPPC from this program returns PPERR_SUCCESS", (ULONG)rc, PPERR_SUCCESS);
    check("0  and runs the function: 41 + 1", pa.PP_Regs[0], 42);
    if (fails)
    {
        printf("\nINCONCLUSIVE\n");
        FreeVec32(g_block);
        CloseLibrary((struct Library*)PowerPCBase);
        return 5;
    }
    Delay(300);                                 /* Kryten's pass over what was removed before */
    tasks  = ppcTasks();
    frames = freeFrames();
    mem    = AvailMem(MEMF_PPC);
    printf("  (%lu PPC tasks, %lu free frames, %lu bytes of PPC memory free)\n\n", tasks, frames, mem);

    /* 1: the control */
    clearResults();
    runProg(syncProg, "mirrorend-sync", 250);
    check("1  a program that calls RunPPC and ends: 41 + 1", g_r3, 42);
    check("1  the PPC tasks after it", tasksBack(tasks, 150), tasks);

    partRemove(tasks);

    failsBefore = fails;
    partAsync("3", replyProg, tasks, frames, 10);
    if (fails != failsBefore)
    {
        unsafe = 1;
        skips += 4;
        printf("  4 to 7 are skipped: on this library they write through freed memory\n");
        tasks = ppcTasks();                     /* those left behind stay */
    }
    else
    {
        partAsync("4", earlyProg, tasks, frames, 40);
        partLate(tasks);
        partDeleted(tasks);
        partMemory(mem);
    }

    /* the crashes, last: each opens a window */
    printf("\n  three crashes follow: close their \"PowerPC Exception\" windows\n");
    fflush(stdout);
    clearResults();
    i = runProg(crashProg, "mirrorend-crash", 250);
    check("8  the PPC function crashes: RunPPC returns", i, 1);
    if (!i)
    {
        unsafe = 1;
        skips += 3;
        printf("  9 to 11 are skipped: on this library they wait for ever\n");
    }
    else
    {
        check("8  PPERR_MISCERR", (ULONG)g_rc[0], PPERR_MISCERR);
        check("8  the next RunPPC returns PPERR_SUCCESS", (ULONG)g_rc[1], PPERR_SUCCESS);
        check("8  and runs the function: 41 + 1", g_r3, 42);

        clearResults();
        runProg(asyncCrashProg, "mirrorend-acrash", 250);
        check("9  an asynchronous call that crashes: sent", (ULONG)g_rc[0], PPERR_SUCCESS);
        check("9  WaitForPPC returns PPERR_MISCERR", (ULONG)g_rc[1], PPERR_MISCERR);
        check("9  the next RunPPC returns PPERR_SUCCESS", (ULONG)g_rc[2], PPERR_SUCCESS);
        check("9  and runs the function: 41 + 1", g_r3, 42);

        clearResults();
        setArgs(nestedRoutine);
        runProg(nestedProg, "mirrorend-nested", 250);
        check("10 a crash inside a callback: that RunPPC, PPERR_MISCERR", (ULONG)g_rc[1], PPERR_MISCERR);
        check("10 one more RunPPC in the callback: PPERR_MISCERR", (ULONG)g_rc[2], PPERR_MISCERR);
        check("10 the outer RunPPC: PPERR_MISCERR", (ULONG)g_rc[0], PPERR_MISCERR);
        check("10 the next RunPPC returns PPERR_SUCCESS", (ULONG)g_rc[3], PPERR_SUCCESS);
        check("10 and runs the function: 41 + 1", g_r3, 42);

        check("11 the PPC tasks after the crashes", tasksBack(tasks, 150), tasks);
    }

    if (!unsafe)
    {
        FreeVec32(g_block);
    }
    CloseLibrary((struct Library*)PowerPCBase);

    if (skips)
    {
        printf("\n  %ld parts skipped; reset before you go on\n", (LONG)skips);
    }
    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
