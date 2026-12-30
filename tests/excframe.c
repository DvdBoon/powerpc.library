/*
 * excframe.c -- the frame contract of a LARGECONTEXT handler, the kernel's own exception stack, and DACCESS handlers ahead of the 68k proxy.
 */
#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"
#include <stdio.h>

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")
ASMFUNC0(ULONG, getDBAT0U, "\tmfdbatu\tr3,0")
ASMFUNC0(ULONG, getDBAT0L, "\tmfdbatl\tr3,0")
ASMFUNC0(ULONG, getDBAT1U, "\tmfdbatu\tr3,1")
ASMFUNC0(ULONG, getDBAT1L, "\tmfdbatl\tr3,1")
ASMFUNC0(ULONG, getDBAT2U, "\tmfdbatu\tr3,2")
ASMFUNC0(ULONG, getDBAT2L, "\tmfdbatl\tr3,2")
ASMFUNC0(ULONG, getDBAT3U, "\tmfdbatu\tr3,3")
ASMFUNC0(ULONG, getDBAT3L, "\tmfdbatl\tr3,3")
ASMFUNC1(ULONG, getSRIn, ULONG, "\tmfsrin\tr3,r3")
ASMFUNC0(ULONG, getSDR1, "\tmfsdr1\tr3")
ASMFUNC0(void, clearDBAT3, "\tli\tr3,0\n\tsync\n\tmtdbatu\t3,r3\n\tmtdbatl\t3,r3\n\tsync\n\tisync")
/* a load with r1 pointing wherever the caller says; r1 is put back after */
ASMFUNC2(ULONG, loadWithStack, ULONG, ULONG, "\tmr\tr5,r1\n\tmr\tr1,r4\n\tlwz\tr3,0(r3)\n\tmr\tr1,r5")
/* r4..r12 set to known values, a faulting load into r4 that the handler
 * skips, then the sum r4+...+r12 handed back: 0x1234 + 5+6+...+12 = 0x1278
 * when every register came back as it went in */
ASMFUNC1(ULONG, loadRegs, ULONG,
    "\tli\tr4,0x1234\n\tli\tr5,5\n\tli\tr6,6\n\tli\tr7,7\n\tli\tr8,8\n\tli\tr9,9\n"
    "\tli\tr10,10\n\tli\tr11,11\n\tli\tr12,12\n"
    "\tlwz\tr4,0(r3)\n"
    "\tadd\tr3,r4,r5\n\tadd\tr3,r3,r6\n\tadd\tr3,r3,r7\n\tadd\tr3,r3,r8\n"
    "\tadd\tr3,r3,r9\n\tadd\tr3,r3,r10\n\tadd\tr3,r3,r11\n\tadd\tr3,r3,r12")

/* The frame, as lib/libstructs.h documents it and lib/kernel.c checks it.
 * Duplicated here on purpose: tests/ reads nothing from lib/. */
#define FRAME_BATS      964         /* if_BATs[4]: ibatu, ibatl, dbatu, dbatl */
#define FRAME_SEGS      1028
#define FRAME_EXCNUM    1092
#define FRAME_SDR1      1096
#define ZP_EXCDEPTH     0x21C4      /* page zero: exception nesting depth */

#define BAT_VALID_MASK  0x00000003UL
#define BAT_BLOCK_MASK  0xFFFE0000UL
#define OFFSET_MESSAGES 0x200000UL
/* Segment 14: no BAT and no page-table entry of the library's. NOT 0xF0000000:
 * that is PPC_EUMB_BASE, the MPC107's register block, page-table mapped by
 * setupppc.c, and the first version of this test read EPIC registers there. */
#define WINDOW_EA       0xE0000000UL
#define WINDOW_SIZE     0x20000UL      /* one 128 KB BAT block */

/*
 * EA = PA + id_MemBase for this task, and id_MemBase is read off the DBAT
 * whose BRPN is the message window, as tests/mmustate.c does.
 */
static ULONG memBase(void)
{
    ULONG u[4], l[4];
    ULONG key = Super();
    LONG  i;
    u[0] = getDBAT0U(); l[0] = getDBAT0L();
    u[1] = getDBAT1U(); l[1] = getDBAT1L();
    u[2] = getDBAT2U(); l[2] = getDBAT2L();
    u[3] = getDBAT3U(); l[3] = getDBAT3L();
    User(key);
    for (i = 0; i < 4; i++)
    {
        if ((u[i] & BAT_VALID_MASK) && ((l[i] & BAT_BLOCK_MASK) == OFFSET_MESSAGES))
        {
            return (u[i] & BAT_BLOCK_MASK) - OFFSET_MESSAGES;
        }
    }
    return 0;
}

static ULONG readZP(ULONG addr)
{
    ULONG key = Super();
    ULONG v = *(volatile ULONG*)addr;
    User(key);
    return v;
}

static void snapshotZP(ULONG* dst, ULONG from, LONG words)
{
    ULONG key = Super();
    LONG i;
    for (i = 0; i < words; i++)
    {
        dst[i] = ((volatile ULONG*)from)[i];
    }
    User(key);
}

/* what the handler saw, and what it is told to do */
static volatile ULONG hits, lastExcID, lastDAR, lastSRR0;
static volatile ULONG batWrite, batU, batL;    /* install these in DBAT3 */
static volatile ULONG answerNormal;            /* 1: return NORMAL, touch nothing */

/*
 * The handler. r2 is EXCATTR_DATA, which is this program's TOC, so globals
 * resolve. No library call in here: this is exception context.
 */
ULONG handler(struct EXCContext* ctx)
{
    ULONG* frame = (ULONG*)ctx;
    hits++;
    lastExcID = ctx->ec_ExcID;
    lastDAR   = ctx->ec_DAR;
    lastSRR0  = ctx->ec_UPC.ec_SRR0;
    if (answerNormal)
    {
        return EXCRETURN_NORMAL;
    }
    ctx->ec_UPC.ec_SRR0 += 4;                     /* resume past the load */
    if (batWrite)
    {
        frame[FRAME_BATS / 4 + 3 * 4 + 2] = batU;   /* if_BATs[3].ba_dbatu */
        frame[FRAME_BATS / 4 + 3 * 4 + 3] = batL;   /* if_BATs[3].ba_dbatl */
    }
    return EXCRETURN_ABORT;
}

static const char* verdict(int ok, LONG* fails)
{
    if (!(ok))
    {
        (*fails)++;
    }
    return ok ? "ok" : "FAIL";
}

int main(void)
{
    struct TagItem ti[6];
    APTR   xlock;
    ULONG* buf;
    ULONG  base, pa, v, before[64], after[64];
    LONG   fails = 0;
    LONG   i;
    ULONG  enMemExc;

    printf("excframe: the frame contract, the kernel stack, DACCESS first\n");

    enMemExc = *(volatile UBYTE*)((ULONG)PowerPCBase + 0x5A);
    if (!(enMemExc))
    {
        printf("  harness: ENV:sonnet/EnMemExc was not set when the library started, so the 68k proxy\n"
               "  serves these faults before any handler sees them: set it to 1, reboot and run again\n\n"
               "INCONCLUSIVE\n");
        return 5;
    }

    base = memBase();
    if (!(base))
    {
        printf("no message-window DBAT found; cannot derive id_MemBase\nFAIL\n");
        return 20;
    }
    buf = AllocVecPPC(WINDOW_SIZE, MEMF_PUBLIC | MEMF_CLEAR, WINDOW_SIZE);
    if (!(buf))
    {
        printf("AllocVecPPC(128 KB aligned) failed\nFAIL\n");
        return 20;
    }
    for (i = 0; i < (LONG)(WINDOW_SIZE / 4); i++)
    {
        buf[i] = 0x5EC70000UL + (ULONG)i;
    }
    pa = (ULONG)buf - base;

    ti[0].ti_Tag  = EXCATTR_CODE;   ti[0].ti_Data = (ULONG)handler;
    ti[1].ti_Tag  = EXCATTR_DATA;   ti[1].ti_Data = getR2();
    /* DACCESS is the one under test; the others are DIAGNOSTIC, so that a
     * read which raises something else still shows up in lastExcID. */
    ti[2].ti_Tag  = EXCATTR_EXCID;  ti[2].ti_Data = EXCF_DACCESS | EXCF_MCHECK | EXCF_ALIGN
                                                  | EXCF_IACCESS | EXCF_PROGRAM;
    ti[3].ti_Tag  = EXCATTR_FLAGS;  ti[3].ti_Data = EXCF_LOCAL | EXCF_LARGECONTEXT;
    ti[4].ti_Tag  = EXCATTR_NAME;   ti[4].ti_Data = (ULONG)"excframe DACCESS";
    ti[5].ti_Tag  = TAG_DONE;       ti[5].ti_Data = 0;
    xlock = SetExcHandler(ti);
    if (!(xlock))
    {
        printf("SetExcHandler failed\nFAIL\n");
        FreeVecPPC(buf);
        return 20;
    }
    WaitTime(0, 200000);            /* handlers go live at the next decrementer */

    /* what the task's MMU looks like before anything is tried. DBAT3 is
     * cleared first: a previous run's handler leaves its window installed,
     * and then nothing here faults. */
    {
        ULONG key = Super();
        clearDBAT3();
        ULONG d0u = getDBAT0U(), d0l = getDBAT0L(), d1u = getDBAT1U(), d1l = getDBAT1L();
        ULONG d2u = getDBAT2U(), d2l = getDBAT2L(), d3u = getDBAT3U(), d3l = getDBAT3L();
        ULONG sr15 = getSRIn(WINDOW_EA), sdr1 = getSDR1();
        ULONG depth = *(volatile ULONG*)ZP_EXCDEPTH, stk = *(volatile ULONG*)0x21C0;
        ULONG mark  = *(volatile ULONG*)0x21D0;   /* LIB_BUILDMARK, lib/constants.h */
        User(key);
        printf("  library build mark 0x%08lx (the current library writes 0x26102405)\n",
               (unsigned long)mark);
        printf("  base 0x%08lx buf 0x%08lx pa 0x%08lx sdr1 0x%08lx\n",
               (unsigned long)base, (unsigned long)buf, (unsigned long)pa, (unsigned long)sdr1);
        printf("  dbat0 %08lx/%08lx dbat1 %08lx/%08lx dbat2 %08lx/%08lx dbat3 %08lx/%08lx\n",
               (unsigned long)d0u, (unsigned long)d0l, (unsigned long)d1u, (unsigned long)d1l,
               (unsigned long)d2u, (unsigned long)d2l, (unsigned long)d3u, (unsigned long)d3l);
        printf("  sr14 0x%08lx  depth %ld  excstack 0x%08lx%s\n",
               (unsigned long)sr15, (long)depth, (unsigned long)stk,
               depth ? "  <- not 0 between exceptions: the depth bookkeeping is wrong" : "");
    }

    /* 1. a fault at an address nobody maps: the handler, not the proxy */
    hits = 0; answerNormal = 0; batWrite = 0; lastExcID = 0; lastDAR = 0;
    v = *(volatile ULONG*)(WINDOW_EA + 0x1000);
    printf("1 handler first: read 0x%08lx, hits %lu excid 0x%lx dar 0x%08lx srr0 0x%08lx ... %s\n",
           (unsigned long)v, (unsigned long)hits, (unsigned long)lastExcID, (unsigned long)lastDAR,
           (unsigned long)lastSRR0,
           verdict(hits == 1 && lastExcID == EXCF_DACCESS && lastDAR == WINDOW_EA + 0x1000, &fails));

    /* 2. we are here because ec_SRR0 + 4 was taken as the resume point */
    printf("2 resumed at ec_SRR0 written by the handler ... %s\n",
           verdict(hits == 1, &fails));

    /* 3. the handler installs DBAT3 over WINDOW_EA; the task reads through it */
    hits = 0; batWrite = 1; lastExcID = 0;
    batU = (WINDOW_EA & BAT_BLOCK_MASK) | 0x00000003UL;      /* 128 KB, Vs|Vp */
    batL = (pa & BAT_BLOCK_MASK) | 0x00000002UL;             /* PP = RW, cacheable */
    v = *(volatile ULONG*)(WINDOW_EA + 0x100);               /* faults: the handler maps it */
    v = *(volatile ULONG*)(WINDOW_EA + 0x100);               /* now served by DBAT3 */
    printf("3 if_BATs[3] from the handler is live: read 0x%08lx want 0x%08lx, hits %lu excid 0x%lx ... %s\n",
           (unsigned long)v, (unsigned long)buf[0x40], (unsigned long)hits, (unsigned long)lastExcID,
           verdict(v == buf[0x40] && hits == 1, &fails));

    /* 4. NORMAL from the handler: the proxy reads Amiga address 4, ExecBase */
    hits = 0; batWrite = 0; answerNormal = 1;
    v = *(volatile ULONG*)4;
    printf("4 NORMAL leaves the proxy to serve Amiga memory: *(4) 0x%08lx SysBase 0x%08lx, hits %lu ... %s\n",
           (unsigned long)v, (unsigned long)((struct PPCBase*)PowerPCBase)->PPC_SysLib, (unsigned long)hits,
           verdict(v == (ULONG)((struct PPCBase*)PowerPCBase)->PPC_SysLib && hits == 1, &fails));

    /* 5. r1 in page zero across an exception: the vectors must not change */
    answerNormal = 0; hits = 0; lastExcID = 0;
    snapshotZP(before, 0x800, 64);
    /* +0x40000 is OUTSIDE the 128 KB window check 3 mapped, so this faults */
    (void)loadWithStack(WINDOW_EA + 0x40000, 0x00001000UL); /* r1 = 0x1000; old kernel writes 0x868.. */
    snapshotZP(after, 0x800, 64);
    for (i = 0; i < 64 && before[i] == after[i]; i++) ;
    printf("5 exception with r1 = 0x1000: page zero 0x800..0x900 unchanged, hits %lu excid 0x%lx, first change at word %ld ... %s\n",
           (unsigned long)hits, (unsigned long)lastExcID, (long)i, verdict(i == 64 && hits == 1, &fails));

    /* 6. the depth word is back to zero */
    v = readZP(ZP_EXCDEPTH);
    printf("6 nesting depth after the exceptions: %lu ... %s\n",
           (unsigned long)v, verdict(v == 0, &fails));

    /* 7. the registers around a handled fault come back as they went in */
    hits = 0;
    v = loadRegs(WINDOW_EA + 0x50000);
    printf("7 r4..r12 across a handled fault: sum 0x%lx want 0x1278, hits %lu ... %s\n",
           (unsigned long)v, (unsigned long)hits, verdict(v == 0x1278 && hits == 1, &fails));

    /* take DBAT3 away again before leaving: through the frame, as it came */
    hits = 0; batWrite = 1; batU = 0; batL = 0;
    v = *(volatile ULONG*)(WINDOW_EA + 0x5000);
    (void)v;
    {
        ULONG key = Super();
        clearDBAT3();
        User(key);
    }

    RemExcHandler(xlock);
    FreeVecPPC(buf);
    printf("%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
