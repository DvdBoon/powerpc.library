/*
 * patches68k.c -- a 68k program: the three patches the library puts on exec and dos.
 *
 * Usage:  patches68k [nonull] [nil] [dir=<directory>] [overlay=<file>]
 *         the directory for the P4 files defaults to T:
 *         "child7" is the program's own child for P2.3: it returns 7
 * Needs a stack of 8 KB or more (STACK 16384).
 * Build:  .\build.ps1 -Test patches68k     A 68k program, built as runppcfail is.
 *
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/lists.h>
#include <exec/memory.h>
#include <exec/nodes.h>
#include <exec/tasks.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/dostags.h>
#include <proto/exec.h>
#include <proto/dos.h>
#pragma pack(pop)

#include <stdio.h>
#include <string.h>

#ifndef MEMF_PPC
#define MEMF_PPC        0x2000UL
#endif
#define TF_PPC_FLAG     0x04

#define STACKBYTES      8192
#define SENT0           0xDEADBEEFUL
#define SENT1           0xFEEDFACEUL

static int  fails;
static int  skips;
static int  nonull;
static int  doNil;
static char dir[96] = "T:";
static char overlay[160];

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

static void skip(const char* what, const char* why)
{
    skips++;
    printf("  %-58s skipped: %s\n", what, why);
}

/* the library tags the task that opens it and the task that loads a PPC program;
 * take the tag off before this program makes anything it wants in Amiga memory */
static void untag(void)
{
    FindTask(NULL)->tc_Flags &= ~TF_PPC_FLAG;
}

/*
 * A TASK IN CHIP RAM, as amiga.lib's CreateTask makes one: the Task structure
 * (sized as a Process, zeroed, so that code which takes it for one finds only
 * zeros), its stack, an empty tc_MemEntry for RemTask to walk.
 */
static struct Task* newTask(UBYTE type, STRPTR name, UBYTE** stackOut)
{
    struct Task* t     = AllocMem(sizeof(struct Process), MEMF_CHIP | MEMF_CLEAR);
    UBYTE*       stack = AllocMem(STACKBYTES, MEMF_CHIP | MEMF_CLEAR);

    if (!t || !stack)
    {
        if (t)     FreeMem(t, sizeof(struct Process));
        if (stack) FreeMem(stack, STACKBYTES);
        return NULL;
    }
    t->tc_Node.ln_Type         = type;
    t->tc_Node.ln_Pri          = 0;
    t->tc_Node.ln_Name         = name;
    t->tc_SPLower              = stack;
    t->tc_SPUpper              = (APTR)(stack + STACKBYTES);
    t->tc_SPReg                = t->tc_SPUpper;
    t->tc_MemEntry.lh_Head     = (struct Node*)&t->tc_MemEntry.lh_Tail;
    t->tc_MemEntry.lh_Tail     = NULL;
    t->tc_MemEntry.lh_TailPred = (struct Node*)&t->tc_MemEntry.lh_Head;
    *stackOut = stack;
    return t;
}

static void freeTask(struct Task* t, UBYTE* stack)
{
    FreeMem(stack, STACKBYTES);
    FreeMem(t, sizeof(struct Process));
}

/* wait up to ticks/50 s for *flag to stop being its sentinel */
static int waitChange(volatile ULONG* flag, ULONG sentinel, ULONG ticks)
{
    while (ticks--)
    {
        if (*flag != sentinel)
        {
            return 1;
        }
        Delay(1);
    }
    return 0;
}

/*************************************************************************************
 *
 * P2
 *
 *************************************************************************************/

/*
 * THE FINAL ROUTINE, hand-assembled and copied into chip RAM (a zero high byte is
 * what the AddTask patch looks for). It records d0 and a7 as it was entered and
 * removes the task:
 *
 *   00  41FA 0016   lea     result(pc),a0     the result is at 0x18; the
 *                                             displacement counts from 0x02
 *   04  2080        move.l  d0,(a0)
 *   06  214F 0004   move.l  a7,4(a0)
 *   0A  93C9        suba.l  a1,a1
 *   0C  2C78 0004   movea.l 4.w,a6
 *   10  4EAE FEE0   jsr     -288(a6)          RemTask(NULL)
 *   14  60FE        bra.s   *
 *   16  0000        (pad)
 *   18  result: d0, a7
 */
static const UWORD exitRoutine[] =
{
    0x41FA, 0x0016, 0x2080, 0x214F, 0x0004, 0x93C9,
    0x2C78, 0x0004, 0x4EAE, 0xFEE0, 0x60FE, 0x0000
};
#define ROUTINE_BYTES   0x20
#define RESULT_OFFSET   0x18

/* the task's whole program: its return code is d0 when it reaches its final PC */
LONG p2Entry(void)          /* not static: its address goes to AddTask */
{
    return 7;
}

/* a real process that ends at once: on the library before SysExit its AddTask puts dos's
 * own final PC back in RemSysTask */
LONG p2Nop(void)            /* not static: its address goes to dos */
{
    return 0;
}

static int p2RestoreFinalPC(void)
{
    if (CreateNewProcTags(NP_Entry, (ULONG)p2Nop, NP_Name, (ULONG)"p2restore",
                          NP_StackSize, 4096, TAG_DONE))
    {
        Delay(25);
        return 1;
    }
    return 0;
}

/* one task of the given type, ended through our routine; fills what it recorded */
static int p2Run(UBYTE type, ULONG* d0Out, ULONG* a7Out, ULONG* topOut)
{
    UWORD*       code = AllocMem(ROUTINE_BYTES, MEMF_CHIP | MEMF_CLEAR);
    UBYTE*       stack;
    struct Task* t;
    volatile ULONG* res;
    int          i, done;

    if (!code)
    {
        return 0;
    }
    for (i = 0; i < (int)(sizeof(exitRoutine) / sizeof(exitRoutine[0])); i++)
    {
        code[i] = exitRoutine[i];
    }
    res    = (volatile ULONG*)((UBYTE*)code + RESULT_OFFSET);
    res[0] = SENT0;
    res[1] = SENT1;
    CacheClearU();

    if (!(t = newTask(type, (STRPTR)"p2task", &stack)))
    {
        FreeMem(code, ROUTINE_BYTES);
        return 0;
    }
    *topOut = (ULONG)t->tc_SPUpper;

    AddTask(t, (APTR)p2Entry, (APTR)code);

    done = waitChange(&res[0], SENT0, 250);
    if (done)
    {
        Delay(10);                          /* both stores are in, and RemTask(NULL) has finished with the task */
    }
    *d0Out = res[0];
    *a7Out = res[1];
    if (done)
    {
        freeTask(t, stack);
        if (type == NT_PROCESS)
        {
            /* the AddTask patch of the library before SysExit put our routine in
             * RemSysTask: a real process puts dos's back, and only then is the routine
             * freed (the library with SysExit leaves a chip RAM final PC alone) */
            if (!p2RestoreFinalPC())
            {
                printf("  (dos's own final PC could not be put back: the routine stays allocated)\n");
                return done;
            }
        }
        FreeMem(code, ROUTINE_BYTES);
    }
    else
    {
        printf("  (the task never reached its final routine: nothing freed)\n");
    }
    return done;
}

static void p2SystemTags(void)
{
    char            prog[160];
    char            cmd[200];
    struct TagItem  tags[1];
    LONG            rc;

    if (!GetProgramName((STRPTR)prog, sizeof(prog)))
    {
        skip("P2.3 SystemTagList on a child that returns 7", "the program's name is unknown");
        return;
    }
    sprintf(cmd, "\"%s\" child7", prog);
    tags[0].ti_Tag  = TAG_DONE;
    tags[0].ti_Data = 0;
    rc = SystemTagList((STRPTR)cmd, tags);
    if (rc == -1)
    {
        skip("P2.3 SystemTagList on a child that returns 7", "the child could not be started");
        return;
    }
    check("P2.3 SystemTagList on a child that returns 7 (dos)", (ULONG)rc, 7);
}

/*
 * P2.4 AND P2.5: FINAL PCS IN THE KICKSTART ROM. The first "moveq #0,d0" followed by
 * "rts" (0x7000 0x4E75) in $F80000-$FFFFFF gives two ROM final PCs that end apart:
 * entered at the moveq a task ends with d0 = 0, entered at the rts with the 7 its own
 * code left. Either way the rts takes the next longword off the task's stack, so the
 * task's recording routine is put at the top of its stack and tc_SPReg one longword
 * below; P2.0 shows the final PC entered with a7 = the tc_SPReg the task was added
 * with, so the rts lands in the routine with a7 = the top.
 */
struct P2Task
{
    struct Task*    t;
    UBYTE*          stack;
    UWORD*          code;           /* its recording routine, in chip RAM */
    volatile ULONG* res;            /* d0 and a7 as the routine was entered */
    ULONG           top;
};

static ULONG romPair;               /* the moveq of the pair; romPair + 2 is the rts */

static ULONG findRomPair(void)
{
    volatile UWORD* p   = (volatile UWORD*)0x00F80000;
    volatile UWORD* end = (volatile UWORD*)0x00FFFFFC;

    for (; p < end; p++)
    {
        if ((p[0] == 0x7000) && (p[1] == 0x4E75))
        {
            return (ULONG)p;
        }
    }
    return 0;
}

/* viaRom: the routine's address at the top of the stack, tc_SPReg below it */
static int p2Make(struct P2Task* r, UBYTE type, STRPTR name, int viaRom)
{
    int i;

    r->code = AllocMem(ROUTINE_BYTES, MEMF_CHIP | MEMF_CLEAR);
    if (!r->code)
    {
        return 0;
    }
    for (i = 0; i < (int)(sizeof(exitRoutine) / sizeof(exitRoutine[0])); i++)
    {
        r->code[i] = exitRoutine[i];
    }
    r->res    = (volatile ULONG*)((UBYTE*)r->code + RESULT_OFFSET);
    r->res[0] = SENT0;
    r->res[1] = SENT1;
    CacheClearU();

    if (!(r->t = newTask(type, name, &r->stack)))
    {
        FreeMem(r->code, ROUTINE_BYTES);
        return 0;
    }
    r->top = (ULONG)r->t->tc_SPUpper;
    if (viaRom)
    {
        *(ULONG*)(r->top - 4) = (ULONG)r->code;
        r->t->tc_SPReg = (APTR)(r->top - 4);
    }
    return 1;
}

static void p2Free(struct P2Task* r)
{
    freeTask(r->t, r->stack);
    FreeMem(r->code, ROUTINE_BYTES);
}

/*
 * Two tasks added under Forbid, x first, each ending in its own final PC; waits for
 * both routines. Returns 1 if both recorded, 0 if not (then nothing is freed: a task
 * may have ended somewhere else), -1 if they could not be made.
 */
static int p2Two(struct P2Task* x, ULONG finalX, struct P2Task* y, ULONG finalY)
{
    int doneX, doneY;

    Forbid();
    AddTask(x->t, (APTR)p2Entry, (APTR)finalX);
    AddTask(y->t, (APTR)p2Entry, (APTR)finalY);
    Permit();

    doneX = waitChange(&x->res[0], SENT0, 250);
    doneY = waitChange(&y->res[0], SENT0, 250);
    Delay(10);                              /* both stores are in, and RemTask(NULL) has finished */
    return (doneX && doneY);
}

/* the last of P2: the two runs with ROM final PCs and the one with a chip RAM one */
static void part2Rom(void)
{
    struct P2Task a, b, c;
    int           both;

    romPair = findRomPair();
    if (!romPair)
    {
        skip("P2.4 and P2.5", "no moveq #0,d0 / rts in $F80000-$FFFFFF");
        return;
    }
    printf("  ROM final PCs: 0x%08lx (moveq #0,d0; rts) and 0x%08lx (rts)\n",
           romPair, romPair + 2);

    /* the controls: plain tasks, which the AddTask patch leaves alone */
    if (!p2Make(&a, NT_TASK, (STRPTR)"p2rom_a", 1))
    {
        skip("P2.4 and P2.5", "no memory");
        return;
    }
    if (!p2Make(&b, NT_TASK, (STRPTR)"p2rom_b", 1))
    {
        p2Free(&a);
        skip("P2.4 and P2.5", "no memory");
        return;
    }
    both = p2Two(&a, romPair + 2, &b, romPair);
    check("P2.4 control: plain task a, the ROM's rts: d0 = 7", a.res[0], 7);
    check("P2.4 control: plain task a: a7 = the top of its stack", a.res[1], a.top);
    check("P2.4 control: plain task b, the ROM's moveq: d0 = 0", b.res[0], 0);
    check("P2.4 control: plain task b: a7 = the top of its stack", b.res[1], b.top);
    if (!both || (a.res[0] != 7) || (a.res[1] != a.top) || (b.res[0] != 0) || (b.res[1] != b.top))
    {
        printf("  HARNESS FAIL: the ROM pair does not end the tasks as expected; P2.4 and P2.5 say nothing\n");
        if (!both)
        {
            printf("  (a routine was not reached: nothing freed)\n");
        }
        else
        {
            p2Free(&a);
            p2Free(&b);
        }
        skips += 2;
        return;
    }
    p2Free(&a);
    p2Free(&b);

    /* P2.4: two processes, two ROM final PCs */
    if (!p2Make(&a, NT_PROCESS, (STRPTR)"p2rom_a", 1))
    {
        skip("P2.4 and P2.5", "no memory");
        return;
    }
    if (!p2Make(&b, NT_PROCESS, (STRPTR)"p2rom_b", 1))
    {
        p2Free(&a);
        skip("P2.4 and P2.5", "no memory");
        return;
    }
    both = p2Two(&a, romPair + 2, &b, romPair);
    check("P2.4 process a, the ROM's rts, added first: d0 = 7", a.res[0], 7);
    check("P2.4 process a: a7 = the top of its stack", a.res[1], a.top);
    check("P2.4 process b, the ROM's moveq, added second: d0 = 0", b.res[0], 0);
    check("P2.4 process b: a7 = the top of its stack", b.res[1], b.top);
    if (both)
    {
        p2Free(&a);
        p2Free(&b);
    }
    else
    {
        printf("  (a routine was not reached: nothing freed)\n");
    }

    /* P2.5: a ROM final PC waiting while a process with a chip RAM one is added */
    if (!p2Make(&a, NT_PROCESS, (STRPTR)"p2rom_a", 1))
    {
        skip("P2.5", "no memory");
        return;
    }
    if (!p2Make(&c, NT_PROCESS, (STRPTR)"p2chip_c", 0))
    {
        p2Free(&a);
        skip("P2.5", "no memory");
        return;
    }
    both = p2Two(&a, romPair + 2, &c, (ULONG)c.code);
    check("P2.5 process a, the ROM's rts: its own routine, d0 = 7", a.res[0], 7);
    check("P2.5 process a: a7 = the top of its stack", a.res[1], a.top);
    check("P2.5 process c, chip RAM: its own routine, d0 = 7", c.res[0], 7);
    check("P2.5 process c: a7 = the top of its stack", c.res[1], c.top);

    /* the library before SysExit kept c's routine for every process it caught: a real
     * process puts dos's back before anything is freed */
    if (!p2RestoreFinalPC())
    {
        printf("  (dos's own final PC could not be put back: nothing freed)\n");
        return;
    }
    if (both)
    {
        p2Free(&a);
        p2Free(&c);
    }
    else
    {
        printf("  (a routine was not reached: nothing freed)\n");
    }
}

static const UWORD leaveRegs[] = { 0x227A, 0x000A, 0x2C7A, 0x000A, 0x4E75, 0x0000 };
#define LEAVE_BYTES     0x14
#define LEAVE_TASK      3           /* longwords into it */
#define LEAVE_BASE      4

static volatile ULONG g_stoodUp;

/* the task whose address is left in a1: it waits */
void p2Bystander(void)      /* not static: its address goes to AddTask */
{
    Wait(SIGBREAKF_CTRL_C);
    g_stoodUp = 1;
}

static int p2OnLists(struct Task* t)
{
    struct Node* n;
    int          found = 0;

    Disable();
    for (n = SysBase->TaskReady.lh_Head; n->ln_Succ; n = n->ln_Succ)
    {
        if (n == (struct Node*)t)
        {
            found = 1;
        }
    }
    for (n = SysBase->TaskWait.lh_Head; n->ln_Succ; n = n->ln_Succ)
    {
        if (n == (struct Node*)t)
        {
            found = 1;
        }
    }
    Enable();
    return found;
}

/* one such process; returns 1 if every check held */
static int p2NoFinal(ULONG base, const char* whatEnd, const char* whatThere, const char* whatBack)
{
    struct P2Task r;
    struct Task*  v;
    UBYTE*        vStack;
    UWORD*        code = AllocMem(LEAVE_BYTES, MEMF_CHIP | MEMF_CLEAR);
    int           i, ended, there;
    ULONG         back;

    if (!code)
    {
        skip("P2.6", "no memory");
        return 0;
    }
    if (!(v = newTask(NT_TASK, (STRPTR)"p2bystander", &vStack)))
    {
        FreeMem(code, LEAVE_BYTES);
        skip("P2.6", "no memory");
        return 0;
    }
    if (!p2Make(&r, NT_PROCESS, (STRPTR)"p2nofinal", 1))
    {
        freeTask(v, vStack);
        FreeMem(code, LEAVE_BYTES);
        skip("P2.6", "no memory");
        return 0;
    }
    for (i = 0; i < (int)(sizeof(leaveRegs) / sizeof(leaveRegs[0])); i++)
    {
        code[i] = leaveRegs[i];
    }
    ((ULONG*)code)[LEAVE_TASK] = (ULONG)v;
    ((ULONG*)code)[LEAVE_BASE] = base;
    CacheClearU();

    g_stoodUp = 0;
    AddTask(v, (APTR)p2Bystander, NULL);
    Delay(5);                               /* it waits by now */
    AddTask(r.t, (APTR)code, NULL);

    for (i = 0; (i < 250) && p2OnLists(r.t); i++)
    {
        Delay(1);
    }
    ended = !p2OnLists(r.t);
    Delay(10);                              /* its RemTask has finished with it */
    there = p2OnLists(v);
    back  = r.res[0];

    check(whatEnd, (ULONG)ended, 1);
    check(whatThere, (ULONG)there, 1);
    check(whatBack, back, SENT0);

    if (there)
    {
        Signal(v, SIGBREAKF_CTRL_C);
        waitChange(&g_stoodUp, 0, 250);
        Delay(10);
    }
    if ((!there) || (g_stoodUp))
    {
        freeTask(v, vStack);
    }
    if (ended)
    {
        p2Free(&r);
        FreeMem(code, LEAVE_BYTES);
    }
    else
    {
        printf("  (the process did not end: its memory stays)\n");
    }
    return (ended && there && (back == SENT0));
}

static void part2NoFinal(void)
{
    if (!p2NoFinal((ULONG)SysBase,
                   "P2.6 a process with no final PC ends",
                   "P2.6 the task it left in a1 is still there",
                   "P2.6 nothing comes back to the top of its stack"))
    {
        skip("P2.6 the same with a6 = nonsense", "it would crash on this library");
        return;
    }
    p2NoFinal(SENT1,
              "P2.6 with a6 = 0xFEEDFACE as well: it ends",
              "P2.6 with a6 as well: the task in a1 is still there",
              "P2.6 with a6 as well: nothing comes back");
}

static void part2(void)
{
    ULONG d0, a7, top;

    printf("P2 -- the final PC of a process\n");

    if (!p2Run(NT_TASK, &d0, &a7, &top))
    {
        printf("  HARNESS FAIL: the control did not reach its final routine\n");
        fails++;
        return;
    }
    check("P2.0 a plain task: d0 at the final routine = 7", d0, 7);
    check("P2.0 a plain task: a7 = the top of its stack", a7, top);
    if ((d0 != 7) || (a7 != top))
    {
        printf("  HARNESS FAIL: the routine or the task is wrong; P2.1 and P2.2 say nothing\n");
        skips += 2;
        return;
    }

    if (!p2Run(NT_PROCESS, &d0, &a7, &top))
    {
        printf("  the process task did not reach its final routine\n");
        fails += 2;
    }
    else
    {
        check("P2.1 a process: d0 at the final routine = 7", d0, 7);
        check("P2.2 a process: a7 = the top of its stack", a7, top);
    }
    p2SystemTags();
    part2Rom();
    part2NoFinal();
}

/*************************************************************************************
 *
 * P4
 *
 *************************************************************************************/

/* a one-hunk executable whose code is "rts, nop" and then the text, the rest 0xFF
 * (not 0, so a name that is matched only with zeros after it is not matched here) */
static int writeHunkFile(const char* path, const char* text)
{
    ULONG  img[17];
    UBYTE  code[32];
    BPTR   fh;
    LONG   n;

    code[0] = 0x4E; code[1] = 0x75; code[2] = 0x4E; code[3] = 0x71;
    memset(&code[4], 0xFF, sizeof(code) - 4);
    memcpy(&code[4], text, strlen(text));

    img[0]  = 0x000003F3;               /* HUNK_HEADER */
    img[1]  = 0;                        /* no resident library names */
    img[2]  = 1;                        /* one hunk */
    img[3]  = 0;                        /* first */
    img[4]  = 0;                        /* last */
    img[5]  = 8;                        /* its size in longs */
    img[6]  = 0x000003E9;               /* HUNK_CODE */
    img[7]  = 8;
    memcpy(&img[8], code, sizeof(code));
    img[16] = 0x000003F2;               /* HUNK_END */

    if (!(fh = Open((STRPTR)path, MODE_NEWFILE)))
    {
        return 0;
    }
    n = Write(fh, img, sizeof(img));
    Close(fh);
    return n == (LONG)sizeof(img);
}

static int protOf(const char* path, ULONG* prot)
{
    BPTR                  lock = Lock((STRPTR)path, ACCESS_READ);
    struct FileInfoBlock* fib;
    int                   ok = 0;

    if (!lock)
    {
        return 0;
    }
    if ((fib = AllocDosObject(DOS_FIB, NULL)))
    {
        if (Examine(lock, fib))
        {
            *prot = fib->fib_Protection;
            ok = 1;
        }
        FreeDosObject(DOS_FIB, fib);
    }
    UnLock(lock);
    return ok;
}

static int loadAndRelease(const char* path)
{
    BPTR seg = LoadSeg((STRPTR)path);

    if (seg)
    {
        UnLoadSeg(seg);
    }
    untag();
    return seg != 0;
}

/* make a file around the text, load it, and read the stamp */
static int stampOf(const char* name, const char* text, ULONG* prot, int* loaded)
{
    char path[160];

    sprintf(path, "%s%s", dir, name);
    if (!writeHunkFile(path, text))
    {
        return 0;
    }
    *loaded = loadAndRelease(path);
    if (!protOf(path, prot))
    {
        DeleteFile((STRPTR)path);
        return 0;
    }
    DeleteFile((STRPTR)path);
    return 1;
}

static void p4Stamp(const char* label, const char* name, const char* text, ULONG wantBit)
{
    ULONG prot = 0;
    int   loaded = 0;

    if (!stampOf(name, text, &prot, &loaded))
    {
        printf("  %-58s could not write, load or examine the file in %s\n", label, dir);
        fails++;
        return;
    }
    if (!loaded)
    {
        printf("  (LoadSeg of the file returned 0)\n");
    }
    check(label, (prot & wantBit) != 0, 1);
    if (prot & (0x30000 & ~wantBit))
    {
        printf("  (the other stamp is set too: protection 0x%08lx)\n", prot);
    }
}

/* each step says so before it starts: a hang is in the step named last */
static void p4NilLeak(void)
{
    BPTR  nil = Open((STRPTR)"NIL:", MODE_OLDFILE);
    ULONG type;
    LONG  before, after, lost;
    int   i;

    if (!nil)
    {
        printf("  HARNESS FAIL: NIL: would not open\n");
        fails++;
        return;
    }
    type = (ULONG)((struct FileHandle*)((ULONG)nil << 2))->fh_Type;
    Close(nil);
    check("P4.5 control: NIL: has no handler (fh_Type)", type, 0);

    before = (LONG)AvailMem(MEMF_ANY);
    printf("  P4.5 the first LoadSeg(NIL:) starts\n");
    fflush(stdout);
    loadAndRelease("NIL:");
    printf("  P4.5 it came back; 199 more start\n");
    fflush(stdout);
    for (i = 1; i < 200; i++)
    {
        loadAndRelease("NIL:");
    }
    after = (LONG)AvailMem(MEMF_ANY);
    lost  = before - after;
    printf("  (free memory %ld before, %ld after: %ld lost)\n", before, after, lost);
    check("P4.5 LoadSeg(NIL:) 200 times loses under 16 KB", lost < 16384, 1);
}

static void p4Overlay(void)
{
    ULONG prot = 0;
    LONG  before, after, lost;

    if (protOf(overlay, &prot))
    {
        SetProtection((STRPTR)overlay, prot & ~0x30000UL);    /* fresh: neither stamp */
    }
    before = (LONG)AvailMem(MEMF_ANY);
    loadAndRelease(overlay);
    after  = (LONG)AvailMem(MEMF_ANY);
    lost   = before - after;
    printf("  (free memory %ld before, %ld after: %ld lost)\n", before, after, lost);
    check("P4.6 one LoadSeg of the overlay file loses under 1 KB", lost < 1024, 1);
}

static void part4(void)
{
    char  probe[160];
    ULONG prot = 0;
    int   keeps = 0;

    printf("P4 -- the loader (files in %s)\n", dir);

    sprintf(probe, "%sp4_probe", dir);
    if (writeHunkFile(probe, "probe"))
    {
        SetProtection((STRPTR)probe, 0x30000);
        keeps = protOf(probe, &prot) && ((prot & 0x30000) == 0x30000);
        DeleteFile((STRPTR)probe);
    }
    if (!keeps)
    {
        skip("P4.0 the directory keeps protection bits 16 and 17", "run with dir=<a disk directory>");
        skips += 4;
    }
    else
    {
        check("P4.0 the directory keeps protection bits 16 and 17", 1, 1);
        p4Stamp("P4.1 powerpc.library in the file: stamped PPC", "p4_pow", "powerpc.library", 0x10000);
        p4Stamp("P4.2 ppc.library in the file: stamped PPC", "p4_ppc", "ppc.library", 0x10000);
        p4Stamp("P4.3 AmigaAMP in the file: stamped PPC", "p4_amp", "AmigaAMP", 0x10000);
        p4Stamp("P4.4 none of them: stamped not PPC", "p4_none", "nothing to see here", 0x20000);
    }

    if (doNil)
    {
        p4NilLeak();
    }
    else
    {
        skip("P4.5 LoadSeg(NIL:) 200 times loses no memory", "add the argument nil to run it");
    }
    if (overlay[0])
    {
        p4Overlay();
    }
    else
    {
        skip("P4.6 an overlay file loses no memory", "add overlay=<an overlay executable> to run it");
    }
}

/*************************************************************************************
 *
 * P1
 *
 *************************************************************************************/

struct P1Case
{
    const char* name;
    ULONG       attr;
    ULONG       size;
    ULONG       tagged;
    ULONG       wantPPC;
    const char* what;
};

static const struct P1Case p1cases[] =
{
    { "chk_plain",    MEMF_PUBLIC, 64,     0, 0, "P1.1 chk_plain, PUBLIC: Amiga memory" },
    { "chk_PPC",      MEMF_PUBLIC, 64,     0, 1, "P1.2 chk_PPC, PUBLIC: PPC memory" },
    { "chk_PPC",      MEMF_FAST,   64,     0, 1, "P1.3 chk_PPC, FAST alone: PPC memory" },
    { "chk_PPC",      MEMF_CHIP,   64,     0, 0, "P1.4 chk_PPC, CHIP: not PPC memory" },
    { "chk_aAMP",     MEMF_PUBLIC, 0x904,  0, 1, "P1.5 chk_aAMP, 0x904 bytes: PPC memory" },
    { "chk_aAMP",     MEMF_PUBLIC, 0x4054, 0, 1, "P1.6 chk_aAMP, 0x4054 bytes: PPC memory" },
    { "chk_aAMP",     MEMF_PUBLIC, 0x100,  0, 0, "P1.7 chk_aAMP, 0x100 bytes: Amiga memory" },
    { "chk_plain",    MEMF_PUBLIC, 64,     1, 1, "P1.8 chk_plain, tagged: PPC memory" },
    { "chk_aAMP",     MEMF_PUBLIC, 0x100,  1, 1, "P1.9 chk_aAMP, 0x100 bytes, tagged: PPC memory" },
    { "chk_peed",     MEMF_PUBLIC, 64,     1, 0, "P1.10 chk_peed, tagged: Amiga memory" },
    { "chk_pace.exe", MEMF_PUBLIC, 64,     1, 0, "P1.11 chk_pace.exe, tagged: Amiga memory" },
    { "chk_xxxx.exe", MEMF_PUBLIC, 64,     1, 1, "P1.12 chk_xxxx.exe, tagged: PPC memory" }
};
#define P1_COUNT    ((int)(sizeof(p1cases) / sizeof(p1cases[0])))

static APTR           p1Ptr[P1_COUNT];
static volatile ULONG p1Done;
static APTR           p1NullPtr;
static volatile ULONG p1NullDone;

/* one task runs every case, renaming itself and setting or clearing its tag
 * before each AllocMem; not static: its address goes to AddTask */
void p1Body(void)
{
    struct Task* me = FindTask(NULL);
    STRPTR       own = me->tc_Node.ln_Name;
    int          i;

    for (i = 0; i < P1_COUNT; i++)
    {
        me->tc_Node.ln_Name = (STRPTR)p1cases[i].name;
        if (p1cases[i].tagged)
        {
            me->tc_Flags |= TF_PPC_FLAG;
        }
        else
        {
            me->tc_Flags &= ~TF_PPC_FLAG;
        }
        p1Ptr[i] = AllocMem(p1cases[i].size, p1cases[i].attr);
    }
    me->tc_Node.ln_Name = own;
    me->tc_Flags &= ~TF_PPC_FLAG;
    p1Done = 1;
}

/* a task with no name: not static either */
void p1NullBody(void)
{
    struct Task* me = FindTask(NULL);

    me->tc_Node.ln_Name = NULL;
    p1NullPtr = AllocMem(64, MEMF_PUBLIC);
    p1NullDone = 1;
}

static int runTask(void (*body)(void), STRPTR name, volatile ULONG* done)
{
    UBYTE*       stack;
    struct Task* t;
    int          ok;

    untag();
    if (!(t = newTask(NT_TASK, name, &stack)))
    {
        return 0;
    }
    AddTask(t, (APTR)body, NULL);
    ok = waitChange(done, 0, 250);
    if (ok)
    {
        Delay(10);
        freeTask(t, stack);
    }
    else
    {
        printf("  (the task did not finish: nothing freed)\n");
    }
    return ok;
}

static void p1Report(const char* what, APTR ptr, ULONG wantPPC)
{
    ULONG type = ptr ? TypeOfMem(ptr) : 0;
    ULONG isPPC = (type & MEMF_PPC) ? 1 : 0;
    int   ok = (isPPC == wantPPC);

    if (!ok)
    {
        fails++;
    }
    printf("  %-58s ptr 0x%08lx type 0x%08lx  %s\n", what, (ULONG)ptr, type, ok ? "ok" : "FAIL");
}

static struct MemHeader* ppcMemHeader(void)
{
    struct MemHeader* mh;
    struct MemHeader* found = NULL;

    Forbid();
    for (mh = (struct MemHeader*)SysBase->MemList.lh_Head; mh->mh_Node.ln_Succ;
         mh = (struct MemHeader*)mh->mh_Node.ln_Succ)
    {
        if (mh->mh_Attributes & MEMF_PPC)
        {
            found = mh;
            break;
        }
    }
    Permit();
    return found;
}

static void setMemPri(struct MemHeader* mh, BYTE pri)
{
    Forbid();
    Remove((struct Node*)mh);
    mh->mh_Node.ln_Pri = pri;
    Enqueue(&SysBase->MemList, (struct Node*)mh);
    Permit();
}

static void p1Run(void)
{
    int   i;

    p1Done = 0;
    if (!runTask(p1Body, (STRPTR)"p1task", &p1Done))
    {
        printf("  the P1 task did not run to its end\n");
        fails++;
        return;
    }
    for (i = 0; i < P1_COUNT; i++)
    {
        p1Report(p1cases[i].what, p1Ptr[i], p1cases[i].wantPPC);
    }
    for (i = 0; i < P1_COUNT; i++)
    {
        if (p1Ptr[i])
        {
            FreeMem(p1Ptr[i], p1cases[i].size);
        }
    }

    if (nonull)
    {
        skip("P1.13 a task with no name: AllocMem returns memory", "nonull");
        return;
    }
    printf("  (P1.13, the last: a library without P1 reads at 0xFFFFFFFB here)\n");
    fflush(stdout);
    p1NullDone = 0;
    p1NullPtr  = NULL;
    if (!runTask(p1NullBody, NULL, &p1NullDone))
    {
        printf("  the no-name task did not run to its end\n");
        fails++;
        return;
    }
    check("P1.13 a task with no name: AllocMem returns memory", p1NullPtr != NULL, 1);
    if (p1NullPtr)
    {
        FreeMem(p1NullPtr, 64);
    }
}

static void part1(void)
{
    struct MemHeader* ppc;
    APTR              probe;
    ULONG             type;
    BYTE              oldPri = 0;

    printf("P1 -- the AllocMem patch\n");

    untag();
    probe = AllocMem(64, MEMF_PUBLIC | MEMF_PPC);
    type  = probe ? TypeOfMem(probe) : 0;
    if (probe)
    {
        FreeMem(probe, 64);
    }
    check("P1.0 memory asked for with MEMF_PPC shows MEMF_PPC", (type & MEMF_PPC) != 0, 1);
    if (!(type & MEMF_PPC))
    {
        printf("  HARNESS FAIL: TypeOfMem(%08lx) = 0x%08lx; P1.1 to P1.13 say nothing\n", (ULONG)probe, type);
        skips += P1_COUNT + 1;
        return;
    }

    if ((ppc = ppcMemHeader()))
    {
        oldPri = ppc->mh_Node.ln_Pri;
        printf("  (the PPC memory header has priority %ld, attributes 0x%04lx; lowered to -50 for P1, put back after)\n",
               (LONG)oldPri, (ULONG)ppc->mh_Attributes);
        setMemPri(ppc, -50);
    }
    else
    {
        printf("  (no memory header with MEMF_PPC found in the list: priorities are left alone)\n");
    }

    p1Run();

    if (ppc)
    {
        setMemPri(ppc, oldPri);
    }
}

/*************************************************************************************/

int main(int argc, char** argv)
{
    struct Library* lib;
    int             i;

    /* the child P2.3 starts: the return code is the whole of its work */
    if ((argc > 1) && !strcmp(argv[1], "child7"))
    {
        return 7;
    }

    printf("patches68k -- the AddTask, AllocMem and LoadSeg patches (P2, P1, P4)\n\n");

    for (i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "nonull"))
        {
            nonull = 1;
        }
        else if (!strcmp(argv[i], "nil"))
        {
            doNil = 1;
        }
        else if (!strncmp(argv[i], "dir=", 4))
        {
            strncpy(dir, argv[i] + 4, sizeof(dir) - 1);
        }
        else if (!strncmp(argv[i], "overlay=", 8))
        {
            strncpy(overlay, argv[i] + 8, sizeof(overlay) - 1);
        }
    }
    {
        size_t n = strlen(dir);

        if (n && (dir[n - 1] != ':') && (dir[n - 1] != '/') && (n < sizeof(dir) - 1))
        {
            dir[n]     = '/';
            dir[n + 1] = 0;
        }
    }

    if (((ULONG)FindTask(NULL)->tc_SPUpper - (ULONG)FindTask(NULL)->tc_SPLower) < 8192)
    {
        printf("  the stack is under 8 KB: run it with STACK 16384\n\nFAIL\n");
        return 20;
    }
    if (!(lib = OpenLibrary("powerpc.library", 0)))
    {
        printf("  powerpc.library would not open\n\nFAIL\n");
        return 20;
    }
    printf("  %s\n\n", lib->lib_IdString ? (const char*)lib->lib_IdString : "(no id string)");
    untag();

    part2();
    printf("\n");
    fflush(stdout);
    part4();
    printf("\n");
    fflush(stdout);
    part1();

    untag();
    CloseLibrary(lib);

    printf("\n%s%s\n", fails ? "FAIL" : "PASS", skips ? " (with skips)" : "");
    return fails ? 20 : 0;
}
