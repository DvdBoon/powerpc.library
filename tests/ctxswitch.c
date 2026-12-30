/*
 * ctxswitch.c -- what a task switch must leave behind: no lwarx reservation, and a new task's vector unit in non-Java mode.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define ROUNDS          400         /* 20 ms waits: about eight seconds */

#define VSCR_NJ_BIT     0x00010000UL
#define ONE_F           0x3F800000UL
#define DENORMAL        0x00000001UL

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

/* the word at r3, and a reservation on its 32-byte section */
ASMFUNC1(ULONG, reserve, volatile ULONG*, "\tlwarx\tr3,0,r3")

/* stwcx. r4 to the word at r3: 1 if it was stored, 0 if the reservation was gone (CR0[EQ]) */
ASMFUNC2(ULONG, condstore, volatile ULONG*, ULONG, "\tstwcx.\tr4,0,r3\n\tmfcr\tr3\n\trlwinm\tr3,r3,3,31,31")

ASMFUNC1(ULONG, readVscr, volatile ULONG*, "\t.long\t0x10000604\n\t.long\t0x7C0019CE\n\tlwz\tr3,12(r3)")

ASMFUNC3(ULONG, vaddDenormal, volatile ULONG*, volatile ULONG*, volatile ULONG*,
    "\t.long\t0x7C0018CE\n\t.long\t0x7C2020CE\n\t.long\t0x1040080A\n\t.long\t0x7C4029CE\n\tlwz\tr3,0(r5)")

static int fails;

static volatile ULONG* g_z;                         /* Z: alone in its 32-byte line */
static volatile ULONG g_victimHolds, g_interfererHolds;
static volatile ULONG g_victimDone, g_interfererDone, g_abort;
static volatile ULONG g_result = 0xFFFFFFFFUL;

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

static ULONG getInfo1(ULONG tag)
{
    struct TagItem ti[2];

    ti[0].ti_Tag  = tag;
    ti[0].ti_Data = 0;
    ti[1].ti_Tag  = TAG_END;
    ti[1].ti_Data = 0;
    GetInfo(ti);
    return ti[0].ti_Data;
}

void victim(void)
{
    volatile ULONG* z = g_z;
    ULONG v;

    v = reserve(z);
    g_victimHolds = 1;
    while ((!g_interfererHolds) && (!g_abort))
    {
    }
    g_result = condstore(z, v + 1);
    g_victimDone = 1;
}

/* The interferer: its own reservation on the same word, held until the victim is done. */
void interferer(void)
{
    volatile ULONG* z = g_z;
    volatile ULONG  sink;

    sink = reserve(z);
    g_interfererHolds = 1;
    while ((!g_victimDone) && (!g_abort))
    {
    }
    g_interfererDone = 1;
}

static struct TaskPPC* spawn(void (*code)(void), char* name)
{
    struct TagItem ti[4];

    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)code;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)name;
    ti[2].ti_Tag  = TASKATTR_R2;
    ti[2].ti_Data = getR2();
    ti[3].ti_Tag  = TAG_END;
    ti[3].ti_Data = 0;
    return CreateTaskPPC(ti);
}

static ULONG waitFlag(volatile ULONG* flag)
{
    ULONG rounds;

    for (rounds = 0; (!*flag) && (rounds < ROUNDS); rounds++)
    {
        WaitTime(0, 20000);
    }
    return *flag;
}

int main(void)
{
    volatile ULONG* vec;
    ULONG           i, ok, got, held;

    printf("ctxswitch -- a task switch ends the reservation (K6); a new task is non-Java (T8)\n\n");

    g_z = (volatile ULONG*)AllocVecPPC(32, MEMF_PUBLIC | MEMF_CLEAR, 32);
    vec = (volatile ULONG*)AllocVecPPC(64, MEMF_PUBLIC | MEMF_CLEAR, 32);

    if (!g_z || !vec)
    {
        printf("  AllocVecPPC failed\n\nFAIL\n");
        return 20;
    }

    /* 0, THE CONTROL: an unbroken pair succeeds (a tick can break one: try again) */
    for (i = 0, ok = 0; (i < 1000) && (!ok); i++)
    {
        got = reserve(g_z);
        ok  = condstore(g_z, got + 1);
    }
    check("0  an unbroken lwarx/stwcx. pair succeeds", ok, 1);

    /* 1, K6 */
    printf("\n  two tasks, one reservation each, on one word ...\n");
    fflush(stdout);

    ok = (spawn(&victim, "ctxswitch-victim") != NULL) && waitFlag(&g_victimHolds);
    if (ok)
    {
        ok = (spawn(&interferer, "ctxswitch-interferer") != NULL);
        held = ok ? waitFlag(&g_victimDone) : 0;
    }
    else
    {
        held = 0;
    }
    g_abort = 1;
    waitFlag(&g_interfererDone);

    if (!held)
    {
        printf("  (no task switch in %lu ms: the tasks never ran in turn)\n", ROUNDS * 20UL);
    }
    check("1  the victim's stwcx. after the switches fails", g_result, 0);

    /* 2-3, T8 */
    if (!(getInfo1(GETINFO_CPU) & CPUF_G4))
    {
        printf("\n  2-3  skipped: this CPU is not reported as a G4 (no AltiVec)\n");
    }
    else
    {
        vec[0] = DENORMAL; vec[1] = DENORMAL; vec[2] = DENORMAL; vec[3] = DENORMAL;
        vec[4] = ONE_F;    vec[5] = ONE_F;    vec[6] = ONE_F;    vec[7] = ONE_F;

        got = readVscr(&vec[8]);
        printf("\n  (VSCR at this task's start: 0x%08lx)\n", got);
        check("2  VSCR at the task's start has NJ set", (got & VSCR_NJ_BIT) ? 1 : 0, 1);

        printf("  a vaddfp of a denormal and 1.0 (Java mode: the 7410 traps and the task is ended) ...\n");
        fflush(stdout);
        got = vaddDenormal(&vec[0], &vec[4], &vec[12]);
        check("3  vaddfp of a denormal and 1.0 returns 1.0", got, ONE_F);
    }

    FreeVecPPC((APTR)g_z);
    FreeVecPPC((APTR)vec);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
