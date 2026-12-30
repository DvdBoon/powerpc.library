/*
 * dealign.c -- a misaligned floating-point access is emulated right.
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
#include <string.h>

#define NCASES      26
#define CASE_DCBZ   24

/* this library's own SetCache operations and GetInfo tag (lib/constants.h), as tests/l2dcache.c */
#ifndef CACHE_L2CACHEON
#define CACHE_L2CACHEON     12
#endif
#ifndef CACHE_L2CACHEOFF
#define CACHE_L2CACHEOFF    13
#endif
#ifndef GETINFO_L2STATE
#define GETINFO_L2STATE     0x8010200AUL
#endif
#define C14_LINE            0x75C0UL

static int   g_mode;                    /* 0 as before, 1 "watch", 2 "l2off" (C14) */
static ULONG g_lineBefore[8];
static ULONG g_lineAfter[8];
#define CASE_LWARX  25

#define BUF_SIZE    0x30000UL
#define ARENA       0x18000UL           /* the cases work here: 64 KB of poison below and above */
#define WIN         96
#define MIN_ADDR    0x200000UL
#define POISON      0xA5

/* what a case does */
#define K_LS        0                   /* load single: lfs, lfsu, lfsx, lfsux */
#define K_LD        1                   /* load double: lfd, lfdu, lfdx, lfdux */
#define K_SS        2                   /* store single */
#define K_SD        3                   /* store double */
#define K_SIW       4                   /* stfiwx */
#define K_DCBZ      5
#define K_LWARX     6

/* how the address is made */
#define F_D         0                   /* D form: rA + the displacement */
#define F_X         1                   /* X form: rA + rB */
#define F_X0        2                   /* X form with the rA field 0: rB alone */

/* the card: pp_DeviceID at base + 0x40, as tests/frep and decstarve */
#define OFFS_DEVICEID   0x40
#define DEVICE_MPC107   0x0004UL
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL
#define DEVICE_HARRIER  0x480BUL

/* 3.14159274f, and the double lfs makes of it and stfs makes it from */
static const UBYTE sBytes[4] = { 0x40, 0x49, 0x0F, 0xDB };
#define S_HI        0x400921FBUL
#define S_LO        0x60000000UL
/* pi as a double */
static const UBYTE dBytes[8] = { 0x40, 0x09, 0x21, 0xFB, 0x54, 0x44, 0x2D, 0x18 };
#define D_HI        0x400921FBUL
#define D_LO        0x54442D18UL
/* stfiwx stores the low word of the FPR, as it is */
static const UBYTE iwBytes[4] = { 0x11, 0x22, 0x33, 0x44 };
#define IW_HI       0xAABBCCDDUL
#define IW_LO       0x11223344UL

struct Case
{
    const char* name;
    UBYTE       kind;
    UBYTE       form;
    UBYTE       update;                 /* 1: rA gets the effective address */
    UBYTE       mis;                    /* the effective address is arena + 32 + mis */
    LONG        disp;                   /* D form: the displacement; X form: the index */
    char        tag;                    /* 'c' control, '3' K3, '7' K7 */
};

/* the rows are dealign.s's cases 0-25, in this order */
static const struct Case cases[NCASES] =
{
    { "lfs    f1,12(rA)",       K_LS,    F_D,  0, 1,      12, 'c' },
    { "lfd    f13,12(rA)",      K_LD,    F_D,  0, 2,      12, 'c' },
    { "stfs   f1,12(rA)",       K_SS,    F_D,  0, 3,      12, 'c' },
    { "stfd   f13,12(rA)",      K_SD,    F_D,  0, 1,      12, 'c' },
    { "lfs    f13,-8(rA)",      K_LS,    F_D,  0, 2,      -8, '3' },
    { "lfsu   f13,-8(rA)",      K_LS,    F_D,  1, 3,      -8, '3' },
    { "lfd    f13,-8(rA)",      K_LD,    F_D,  0, 1,      -8, '3' },
    { "lfdu   f13,-8(r9)",      K_LD,    F_D,  1, 2,      -8, '7' },
    { "stfs   f13,-8(rA)",      K_SS,    F_D,  0, 3,      -8, '3' },
    { "stfsu  f13,-8(rA)",      K_SS,    F_D,  1, 1,      -8, '3' },
    { "stfd   f13,-8(rA)",      K_SD,    F_D,  0, 2,      -8, '3' },
    { "stfdu  f13,-8(r9)",      K_SD,    F_D,  1, 3,      -8, '7' },
    { "lfd    f13,-32768(rA)",  K_LD,    F_D,  0, 1,  -32768, '3' },
    { "stfd   f13,32764(rA)",   K_SD,    F_D,  0, 2,   32764, 'c' },
    { "lfsx   f13,rA,rB",       K_LS,    F_X,  0, 3,     -96, 'c' },
    { "stfsx  f13,rA,rB",       K_SS,    F_X,  0, 1,      40, 'c' },
    { "lfsux  f13,rA,rB",       K_LS,    F_X,  1, 2,     -96, '7' },
    { "lfdx   f13,rA,rB",       K_LD,    F_X,  0, 3,      40, '7' },
    { "lfdux  f13,rA,rB",       K_LD,    F_X,  1, 1,     -96, '7' },
    { "stfsux f13,rA,rB",       K_SS,    F_X,  1, 2,      40, '7' },
    { "stfdx  f13,rA,rB",       K_SD,    F_X,  0, 3,     -96, '7' },
    { "stfdux f13,rA,rB",       K_SD,    F_X,  1, 1,      40, '7' },
    { "stfiwx f13,rA,rB",       K_SIW,   F_X,  0, 2,     -96, '7' },
    { "lfdx   f13,0,rB",        K_LD,    F_X0, 0, 3,       0, '7' },
    { "dcbz   rA,rB (cache off)", K_DCBZ, F_X, 0, 8,      16, '7' },
    { "lwarx  r7,0,rA (no emulation)", K_LWARX, F_D, 0, 1, 0, '7' }
};

/* what the child reads and writes; one child at a time */
static volatile ULONG   g_case;
static volatile ULONG   g_base;
static volatile ULONG   g_idx;
static volatile ULONG*  g_val;          /* 8 bytes, aligned to 8: the FPR's image */
static volatile ULONG   g_rA;
static volatile ULONG   g_seq;
static volatile ULONG   g_done;

/* dealign.s */
extern ULONG runCase(ULONG n, ULONG base,
                     volatile ULONG* val, ULONG idx);

static int fails;
static int inconclusive;

void caseTask(void)
{
    ULONG n   = g_case;
    ULONG seq = g_seq;
    ULONG r;

    if (n == CASE_DCBZ)
    {
        SetCache(CACHE_DCACHEOFF, NULL, 0);
    }
    r = runCase(n, g_base, g_val, g_idx);
    if (n == CASE_DCBZ)
    {
        SetCache(CACHE_DCACHEON, NULL, 0);
    }
    g_rA   = r;
    g_done = seq;
}

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static const char* cardName(ULONG dev)
{
    if (dev == DEVICE_HARRIER)  { return "Harrier"; }
    if (dev == DEVICE_MPC107)   { return "MPC107"; }
    if (dev == DEVICE_MPC8343E) { return "MPC8343E (K1 or PCI M1)"; }
    if (dev == DEVICE_MPC8314E) { return "MPC8314E (PCIe M1)"; }
    return "not known";
}

static ULONG alignCount(void)
{
    struct TagItem ti[2];

    ti[0].ti_Tag  = HINFO_ALEXC_LOW;
    ti[0].ti_Data = 0;
    ti[1].ti_Tag  = TAG_END;
    ti[1].ti_Data = 0;
    GetHALInfo(ti);
    return ti[0].ti_Data;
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

/* C14: GetInfo's L2 state (1 on, 0 off) */
static ULONG l2State(void)
{
    struct TagItem ti[2];

    ti[0].ti_Tag  = GETINFO_L2STATE;
    ti[0].ti_Data = 0xDEADBEEFUL;
    ti[1].ti_Tag  = TAG_END;
    ti[1].ti_Data = 0;
    GetInfo(ti);
    return ti[0].ti_Data;
}

/* C14: the kernel's line at C14_LINE, read in supervisor mode (BAT0 maps it for supervisor only) */
static void kernelLine(ULONG* w)
{
    ULONG key = Super();
    ULONG i;

    for (i = 0; i < 8; i++)
    {
        w[i] = *(volatile ULONG*)(C14_LINE + (i << 2));
    }
    User(key);
}

static void printLine(const char* what, ULONG* w)
{
    ULONG w0 = w[0], w1 = w[1], w2 = w[2], w3 = w[3], w4 = w[4], w5 = w[5], w6 = w[6], w7 = w[7];

    printf("  (C14: kernel line 0x%04lx %s: %08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx)\n",
           C14_LINE, what, w0, w1, w2, w3, w4, w5, w6, w7);
}

/* 1 = the child finished, 2 = it crashed (TS_REMOVED), 0 = neither in 3 s */
static int waitChild(struct TaskPPC* t, ULONG seq)
{
    LONG i;

    for (i = 0; i < 300; i++)
    {
        if (g_done == seq)
        {
            return 1;
        }
        if (*((volatile UBYTE*)&t->tp_Task.tc_State) == TS_REMOVED)
        {
            return 2;
        }
        WaitTime(0, 10000);
    }
    return 0;
}

/* 0 ok, 1 FAIL, 2 INCONCLUSIVE, 3 stop the run */
static int runOne(UBYTE* buf, ULONG n)
{
    const struct Case* c = &cases[n];
    volatile UBYTE*    win = (volatile UBYTE*)(buf + ARENA);
    UBYTE              expWin[WIN];
    ULONG              ea = (ULONG)win + 32 + c->mis;
    ULONG              off = ea - (ULONG)win;
    ULONG              base, idx, expRA, expHi = 0, expLo = 0, before, after;
    struct TaskPPC*    child;
    int                res, bad = 0, isLoad = 0;
    LONG               j;
    ULONG              st, emul, same;
    LONG               childRes;
    const char*        sameText;

    for (j = 0; j < WIN; j++)
    {
        win[j]    = POISON;
        expWin[j] = POISON;
    }

    switch (c->kind)
    {
        case K_LS:
            for (j = 0; j < 4; j++) { win[off + j] = sBytes[j]; expWin[off + j] = sBytes[j]; }
            expHi = S_HI; expLo = S_LO; isLoad = 1;
            break;
        case K_LD:
            for (j = 0; j < 8; j++) { win[off + j] = dBytes[j]; expWin[off + j] = dBytes[j]; }
            expHi = D_HI; expLo = D_LO; isLoad = 1;
            break;
        case K_SS:
            for (j = 0; j < 4; j++) { expWin[off + j] = sBytes[j]; }
            g_val[0] = S_HI; g_val[1] = S_LO;
            break;
        case K_SD:
            for (j = 0; j < 8; j++) { expWin[off + j] = dBytes[j]; }
            g_val[0] = D_HI; g_val[1] = D_LO;
            break;
        case K_SIW:
            for (j = 0; j < 4; j++) { expWin[off + j] = iwBytes[j]; }
            g_val[0] = IW_HI; g_val[1] = IW_LO;
            break;
        case K_DCBZ:
            for (j = 0; j < 32; j++) { expWin[32 + j] = 0; }    /* the whole line at arena + 32 */
            g_val[0] = 0; g_val[1] = 0;
            break;
        default:
            g_val[0] = 0; g_val[1] = 0;
            break;
    }
    if (isLoad)
    {
        g_val[0] = 0x0BAD0BADUL;                        /* what an FPR that was not loaded holds */
        g_val[1] = 0x0BAD0BADUL;
    }

    if (c->form == F_X0)
    {
        base = 0;                                       /* unused: rB is the address */
        idx  = ea;
    }
    else if (c->form == F_X)
    {
        base = ea - (ULONG)c->disp;
        idx  = (ULONG)c->disp;
    }
    else
    {
        base = ea - (ULONG)c->disp;
        idx  = 0;
    }
    expRA = c->update ? ea : base;

    if ((n == CASE_DCBZ) && (g_mode))
    {
        kernelLine(g_lineBefore);
        printLine("before the dcbz case", g_lineBefore);
        if (g_mode == 2)
        {
            SetCache(CACHE_L2CACHEOFF, NULL, 0);
        }
        st = l2State();
        printf("  (C14: L2 state %lu as the dcbz case starts)\n", st);
        fflush(stdout);
    }

    printf("  %-30s [%s] ", c->name, c->tag == 'c' ? "control" : (c->tag == '3' ? "K3     " : "K7     "));
    fflush(stdout);

    g_case = n;
    g_base = base;
    g_idx  = idx;
    g_rA   = 0xFFFFFFFFUL;
    g_seq  = g_seq + 1;
    g_done = 0;

    before = alignCount();
    child  = makeTask((APTR)caseTask, (STRPTR)"dealign case");
    if (!child)
    {
        printf("FAIL  CreateTaskPPC failed\n");
        fails++;
        return 3;
    }
    res   = waitChild(child, g_seq);
    after = alignCount();
    if ((n == CASE_DCBZ) && (g_mode))
    {
        kernelLine(g_lineAfter);
        childRes = (LONG)res;
        emul     = after - before;
        same     = 1;
        for (j = 0; j < 8; j++)
        {
            if (g_lineAfter[j] != g_lineBefore[j])
            {
                same = 0;
            }
        }
        printf("\n  (C14: the child: %ld (1 finished, 2 crashed, 0 neither in 3 s), %lu emulated)\n", childRes, emul);
        printLine("after the dcbz case", g_lineAfter);
        sameText = "CHANGED";
        if (same)
        {
            sameText = "unchanged";
        }
        printf("  (C14: the line is %s; next, the parent's DCACHEON)\n", sameText);
        fflush(stdout);
    }
    if (n == CASE_DCBZ)
    {
        SetCache(CACHE_DCACHEON, NULL, 0);              /* whatever happened to the child */
        if (g_mode == 2)
        {
            SetCache(CACHE_L2CACHEON, NULL, 0);
            st = l2State();
            printf("  (C14: the parent's DCACHEON returned; L2CACHEON, L2 state %lu)\n", st);
            fflush(stdout);
        }
        else if (g_mode)
        {
            printf("  (C14: the parent's DCACHEON returned)\n");
            fflush(stdout);
        }
    }

    if (res == 0)
    {
        printf("FAIL  the task neither finished nor crashed in 3 s\n");
        fails++;
        return 3;
    }

    if (n == CASE_LWARX)
    {
        if (res == 2)
        {
            printf("ok    the task crashed: an alignment exception nobody handles, as in WarpOS\n");
            return 0;
        }
        printf("FAIL  the task went on: the misaligned lwarx was emulated as something else\n");
        fails++;
        return 1;
    }

    if (res == 2)
    {
        printf("FAIL  the task crashed: the library did not emulate it\n");
        fails++;
        return 1;
    }

    if (isLoad && ((g_val[0] != expHi) || (g_val[1] != expLo)))
    {
        printf("FAIL  the FPR holds 0x%08lx%08lx, want 0x%08lx%08lx\n",
               (ULONG)g_val[0], (ULONG)g_val[1], expHi, expLo);
        bad = 1;
    }
    if (!bad)
    {
        for (j = 0; j < WIN; j++)
        {
            if (win[j] != expWin[j])
            {
                printf("FAIL  memory at arena+%ld is 0x%02lx, want 0x%02lx\n",
                       (LONG)j, (ULONG)win[j], (ULONG)expWin[j]);
                bad = 1;
                break;
            }
        }
    }
    if ((!bad) && (c->form != F_X0) && (g_rA != expRA))
    {
        printf("FAIL  rA is 0x%08lx, want 0x%08lx\n", (ULONG)g_rA, expRA);
        bad = 1;
    }
    if (bad)
    {
        fails++;
        return 1;
    }
    if (after == before)
    {
        printf("??    right, but no alignment exception was taken: this core does it in hardware\n");
        inconclusive++;
        return 2;
    }
    printf("ok    %lu emulated\n", after - before);
    return 0;
}

int main(int argc, char** argv)
{
    ULONG dev = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_DEVICEID);
    UBYTE* buf = NULL;
    UBYTE* reject[8];
    ULONG  nrej = 0, n, i;
    volatile ULONG* p;

    if ((argc > 1) && (!strcmp(argv[1], "watch")))
    {
        g_mode = 1;
    }
    if ((argc > 1) && (!strcmp(argv[1], "l2off")))
    {
        g_mode = 2;
    }

    printf("dealign -- a misaligned floating-point access is emulated right (K3, K7)\n\n");
    if (g_mode == 1)
    {
        printf("  watch (C14): the kernel line at 0x%04lx is read before and after the dcbz case\n\n", C14_LINE);
    }
    if (g_mode == 2)
    {
        printf("  l2off (C14): the line is watched, and the L2 is off from before the dcbz case until\n"
               "  after the parent's DCACHEON, so DCACHEOFF and DCACHEON leave it alone\n\n");
    }
    printf("  card: %s, device id 0x%04lx\n", cardName(dev), dev);
    printf("  a library without K7 opens up to 11 \"PowerPC Exception\" windows on the 68k side;\n"
           "  the library with K7 opens ONE, at the last case, on purpose. Close them.\n\n");
    fflush(stdout);

    for (i = 0; i < 8; i++)
    {
        buf = (UBYTE*)AllocVecPPC(BUF_SIZE, MEMF_PUBLIC | MEMF_CLEAR, 32);
        if ((!buf) || ((ULONG)buf >= MIN_ADDR))
        {
            break;
        }
        reject[nrej++] = buf;                           /* keep it, so the next one differs */
        buf = NULL;
    }
    for (i = 0; i < nrej; i++)
    {
        FreeVecPPC(reject[i]);
    }
    if (!buf)
    {
        printf("  no 192 KB block of PPC RAM above 0x%lx: an alignment exception below it goes to the\n"
               "  handlers and is not emulated (kernel.c:625)\n\nINCONCLUSIVE\n", MIN_ADDR);
        return 5;
    }
    printf("  the block: 0x%08lx\n\n", (ULONG)buf);

    for (p = (volatile ULONG*)(buf + 0x40); p < (volatile ULONG*)(buf + BUF_SIZE); p++)
    {
        *p = 0xA5A5A5A5UL;
    }
    g_val = (volatile ULONG*)buf;                       /* the first 8 bytes: the FPR's image */

    for (n = 0; n < NCASES; n++)
    {
        if (runOne(buf, n) == 3)
        {
            printf("\n  stopping: a task is stuck or could not be made; its memory is left alone\n");
            printf("\nFAIL\n");
            return 20;
        }
        fflush(stdout);
    }

    FreeVecPPC(buf);

    if (fails)
    {
        printf("\n  %d of %d cases failed\n", fails, NCASES);
        printf("\nFAIL\n");
        return 20;
    }
    if (inconclusive)
    {
        printf("\n  %d of %d cases were right without an alignment exception\n", inconclusive, NCASES);
        printf("\nINCONCLUSIVE\n");
        return 5;
    }
    printf("\nPASS\n");
    return 0;
}
