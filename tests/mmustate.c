/*
 * mmustate.c -- does the exception path survive a task's own MMU state, and does every task get its own state back?
 */
#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")
ASMFUNC0(ULONG, getSDR1, "\tmfsdr1\tr3")
ASMFUNC1(void, setSDR1, ULONG, "\tmtsdr1\tr3")
ASMFUNC0(ULONG, getIBAT0U, "\tmfibatu\tr3,0")
ASMFUNC0(ULONG, getDBAT0U, "\tmfdbatu\tr3,0")
ASMFUNC0(ULONG, getDBAT0L, "\tmfdbatl\tr3,0")
ASMFUNC0(ULONG, getDBAT1U, "\tmfdbatu\tr3,1")
ASMFUNC0(ULONG, getDBAT1L, "\tmfdbatl\tr3,1")
ASMFUNC0(ULONG, getDBAT2U, "\tmfdbatu\tr3,2")
ASMFUNC0(ULONG, getDBAT2L, "\tmfdbatl\tr3,2")
ASMFUNC0(ULONG, getDBAT3U, "\tmfdbatu\tr3,3")
ASMFUNC0(ULONG, getDBAT3L, "\tmfdbatl\tr3,3")
ASMFUNC1(void, setIBAT0U, ULONG, "\tmtibatu\t0,r3")
ASMFUNC1(void, setDBAT0U, ULONG, "\tmtdbatu\t0,r3")
ASMFUNC1(ULONG, getSRIn, ULONG, "\tmfsrin\tr3,r3")
ASMFUNC2(void, setSRIn, ULONG, ULONG, "\tmtsrin\tr3,r4")
ASMFUNC1(void, tlbie1, ULONG, "\ttlbie\tr3")
ASMFUNC0(void, syncI, "\tsync\n\tisync")

#define TEST_SEG    0xE0000000UL    /* segment 14 */
#define SR_N        0x10000000UL
#define TLB_PAGES   64              /* what EnablePageTable and emul_enter flush */
#define EXC_ROUNDS  20

/*
 * SDR1 AND tp_Table HOLD PHYSICAL ADDRESSES; THIS TASK HOLDS EFFECTIVE ONES.
 * PPC memory is mapped at EA = PA + id_MemBase, the 68k's view of the card
 * (lib/setupppc.c, the system-memory setupTBL call), and the first run of
 * this test faulted on exactly that: CopyMemPPC given the table's physical
 * address as a source, DAR = 0x07E00000. id_MemBase is not a documented
 * value, but one DBAT gives it away: the message window is mapped at
 * EA = id_MemBase + OFFSET_MESSAGES onto PA = OFFSET_MESSAGES
 * (lib/setupppc.c, setBAT2; lib/constants.h OFFSET_MESSAGES 0x200000), so
 * the DBAT whose BRPN is 0x200000 has BEPI = id_MemBase + 0x200000.
 */
#define OFFSET_MESSAGES 0x200000UL
#define BAT_BLOCK_MASK  0xfffe0000UL
#define BAT_VALID_MASK  0x3UL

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

static volatile LONG  helperGo, helperStop, helperDone;
static volatile ULONG helperSamples, helperBadSDR1, helperBadBAT, helperBadSR;
static ULONG libSDR1, libIBAT0U, libDBAT0U, libSR;

static void flushTLB(void)
{
    ULONG ea = 0;
    LONG  i;

    for (i = 0; i < TLB_PAGES; i++)
    {
        tlbie1(ea);
        ea += 0x1000;
    }
    syncI();
}

/* exceptions in whatever state the task is in */
static void takeExceptions(void)
{
    LONG i;

    for (i = 0; i < EXC_ROUNDS; i++)
    {
        WaitTime(0, 5000);
    }
}

static void readLive(ULONG* sdr1, ULONG* ibat0u, ULONG* dbat0u, ULONG* sr)
{
    ULONG key = Super();

    *sdr1   = getSDR1();
    *ibat0u = getIBAT0U();
    *dbat0u = getDBAT0U();
    *sr     = getSRIn(TEST_SEG);
    User(key);
}

void helperTask(void)
{
    ULONG s, b, d, r;

    while (!(helperGo))
    {
        WaitTime(0, 1000);
    }
    while (!(helperStop))
    {
        readLive(&s, &b, &d, &r);
        helperSamples++;
        if (s != libSDR1)
        {
            helperBadSDR1++;
        }
        if ((b != libIBAT0U) || (d != libDBAT0U))
        {
            helperBadBAT++;
        }
        if (r != libSR)
        {
            helperBadSR++;
        }
        WaitTime(0, 1000);
    }
    helperDone = 1;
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
    struct TaskPPC* helper;
    struct TaskPPC* me;
    ULONG myR2 = getR2();
    ULONG mask, size, copySDR1, idMemBase, libPA, copyPA;
    APTR  copy;
    ULONG s, b, d, r, key;
    LONG  fails = 0;
    LONG  i;

    printf("mmustate -- the exception path under a task's own MMU state\n\n");

    me = FindTaskPPC(NULL);
    readLive(&libSDR1, &libIBAT0U, &libDBAT0U, &libSR);
    printf("  library: SDR1 %08lx  IBAT0U %08lx  DBAT0U %08lx  SR14 %08lx\n",
           libSDR1, libIBAT0U, libDBAT0U, libSR);

    idMemBase = memBase();
    if (!(idMemBase))
    {
        printf("  no valid DBAT has BRPN %08lx: cannot locate PPC memory's "
               "68k view\n\nFAIL\n", OFFSET_MESSAGES);
        return 20;
    }
    printf("  PPC memory's 68k view starts at %08lx (from the message "
           "window's DBAT)\n", idMemBase);

    mask  = libSDR1 & 0x1ff;
    size  = (mask + 1) << 16;
    libPA = libSDR1 & 0xffff0000;
    copy  = AllocVecPPC(size, MEMF_PUBLIC | MEMF_CLEAR, size);
    if (!(copy))
    {
        printf("  AllocVecPPC(%lu, align %lu) failed\n\nFAIL\n", size, size);
        return 20;
    }
    copyPA = (ULONG)copy - idMemBase;
    CopyMemPPC((APTR)(libPA + idMemBase), copy, size);
    copySDR1 = copyPA | mask;
    printf("  page table at PA %08lx (EA %08lx), %lu bytes, copied to EA "
           "%08lx = PA %08lx\n\n",
           libPA, libPA + idMemBase, size, (ULONG)copy, copyPA);

    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)&helperTask;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)"mmustate-helper";
    ti[2].ti_Tag  = TASKATTR_PRI;
    ti[2].ti_Data = 0;
    ti[3].ti_Tag  = TASKATTR_STACKSIZE;
    ti[3].ti_Data = 16384;
    ti[4].ti_Tag  = TASKATTR_R2;
    ti[4].ti_Data = myR2;
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;

    if (!(helper = CreateTaskPPC(ti)))
    {
        printf("  CreateTaskPPC failed\n\nFAIL\n");
        FreeVecPPC(copy);
        return 20;
    }
    helperGo = 1;

    /* ---- 1. BAT0 uppers zeroed, as emul_enter does at 0x01F5E0 ---------- */
    key = Super();
    setIBAT0U(0);
    setDBAT0U(0);
    syncI();
    User(key);
    takeExceptions();
    readLive(&s, &b, &d, &r);
    printf("  check 1: BAT0 uppers zeroed, %d exceptions: IBAT0U %08lx "
           "DBAT0U %08lx  %s\n",
           EXC_ROUNDS, b, d, verdict((b == 0) && (d == 0), &fails));
    key = Super();
    setIBAT0U(libIBAT0U);
    setDBAT0U(libDBAT0U);
    syncI();
    User(key);

    key = Super();
    setSRIn(libSR | SR_N, TEST_SEG);
    syncI();
    User(key);
    takeExceptions();
    readLive(&s, &b, &d, &r);
    printf("  check 2: SR14 with N set, %d exceptions: %08lx  %s\n",
           EXC_ROUNDS, r, verdict(r == (libSR | SR_N), &fails));
    key = Super();
    setSRIn(libSR, TEST_SEG);
    syncI();
    User(key);

    /* ---- 3. own SDR1 with tp_Table 0: the captured value comes back ----- */
    key = Super();
    flushTLB();
    setSDR1(copySDR1);
    syncI();
    User(key);
    takeExceptions();
    readLive(&s, &b, &d, &r);
    printf("  check 3: own SDR1, tp_Table 0, %d exceptions: %08lx  %s\n",
           EXC_ROUNDS, s, verdict(s == copySDR1, &fails));

    /* ---- 4. the same through the contract, tp_Table (a physical address) - */
    me->tp_Table = (APTR)copyPA;
    takeExceptions();
    readLive(&s, &b, &d, &r);
    printf("  check 4: tp_Table = the copy, %d exceptions: %08lx  %s\n",
           EXC_ROUNDS, s, verdict(s == copySDR1, &fails));

    /* ---- 5. tp_Table back to the library's table: the exit must switch -- */
    me->tp_Table = (APTR)libPA;
    takeExceptions();
    readLive(&s, &b, &d, &r);
    printf("  check 5: tp_Table = the library's, %d exceptions: %08lx  %s\n",
           EXC_ROUNDS, s, verdict(s == libSDR1, &fails));
    me->tp_Table = NULL;

    /* ---- 6. all three at once, the way the guest runs ------------------- */
    key = Super();
    setIBAT0U(0);
    setDBAT0U(0);
    setSRIn(libSR | SR_N, TEST_SEG);
    flushTLB();
    setSDR1(copySDR1);
    syncI();
    User(key);
    me->tp_Table = (APTR)copyPA;
    takeExceptions();
    takeExceptions();
    readLive(&s, &b, &d, &r);
    printf("  check 6: all three at once, %d exceptions: SDR1 %08lx IBAT0U "
           "%08lx SR14 %08lx  %s\n",
           2 * EXC_ROUNDS, s, b, r,
           verdict((s == copySDR1) && (b == 0) && (d == 0) &&
                   (r == (libSR | SR_N)), &fails));

    /* ---- 7. everything back ---------------------------------------------- */
    me->tp_Table = NULL;
    key = Super();
    flushTLB();
    setSDR1(libSDR1);
    setSRIn(libSR, TEST_SEG);
    setIBAT0U(libIBAT0U);
    setDBAT0U(libDBAT0U);
    syncI();
    User(key);
    takeExceptions();
    readLive(&s, &b, &d, &r);
    printf("  check 7: everything restored, %d exceptions: SDR1 %08lx IBAT0U "
           "%08lx SR14 %08lx  %s\n",
           EXC_ROUNDS, s, b, r,
           verdict((s == libSDR1) && (b == libIBAT0U) && (d == libDBAT0U) &&
                   (r == libSR), &fails));

    /* ---- 8. the other task never saw any of it --------------------------- */
    helperStop = 1;
    for (i = 0; (i < 200) && (!(helperDone)); i++)
    {
        WaitTime(0, 10000);
    }
    printf("  check 8: helper took %lu samples, off the library's values: "
           "SDR1 %lu, BAT0 %lu, SR14 %lu  %s\n",
           helperSamples, helperBadSDR1, helperBadBAT, helperBadSR,
           verdict(helperDone && (helperSamples > 0) &&
                   !(helperBadSDR1 | helperBadBAT | helperBadSR), &fails));

    FreeVecPPC(copy);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
