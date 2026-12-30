/*
 * atomic.c -- TASKATTR_ATOMIC: other tasks do not interrupt an atomic task.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define ROUNDS      250             /* 20 ms waits: about five seconds */
#define SPIN_TICKS  10000000UL      /* timebase ticks: about 0.4 s at a 25 MHz timebase */

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")
ASMFUNC0(ULONG, getTBL, "\tmftbl\tr3")

static int            fails;
static volatile ULONG g_count, g_stop, g_counterDone;
static volatile ULONG g_c0, g_c1, g_c2, g_wait, g_spinDone;

void counter(void)
{
    while (!g_stop)
    {
        g_count++;
    }
    g_counterDone = 1;
}

void spinner(void)
{
    ULONG t0, c0, c1;

    c0 = g_count;
    t0 = getTBL();
    while ((ULONG)(getTBL() - t0) < SPIN_TICKS)
    {
    }
    c1 = g_count;
    g_c0 = c0;
    g_c1 = c1;
    if (g_wait)
    {
        WaitTime(0, 100000);        /* an atomic task gives way while it waits */
        g_c2 = g_count;
    }
    g_spinDone = 1;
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

static struct TaskPPC* spawn(void (*code)(void), char* name, ULONG atomic)
{
    struct TagItem ti[5];

    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)code;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)name;
    ti[2].ti_Tag  = TASKATTR_R2;
    ti[2].ti_Data = getR2();
    ti[3].ti_Tag  = atomic ? TASKATTR_ATOMIC : TAG_END;
    ti[3].ti_Data = 1;
    ti[4].ti_Tag  = TAG_END;
    ti[4].ti_Data = 0;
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
    ULONG rounds, ok;

    printf("atomic -- TASKATTR_ATOMIC keeps a running task (R3)\n\n");

    if (!(spawn(&counter, "atomic-counter", 0)))
    {
        printf("  CreateTaskPPC failed\n\nFAIL\n");
        return 20;
    }
    for (rounds = 0; (!g_count) && (rounds < ROUNDS); rounds++)
    {
        WaitTime(0, 20000);
    }
    check("0 the counter runs", (g_count != 0), 1);

    /* 1. A normal spinner: the counter gets the CPU at some slice's end. */
    g_spinDone = 0;
    g_wait     = 0;
    ok = (spawn(&spinner, "atomic-normal", 0) != NULL) && waitFlag(&g_spinDone);
    printf("  (normal spinner: the counter moved by %lu)\n", g_c1 - g_c0);
    check("1 a normal spinner: the counter ran meanwhile",
          (ok && (g_c1 != g_c0)), 1);

    /* 2-3. An atomic spinner: it keeps the CPU until it waits. */
    g_spinDone = 0;
    g_wait     = 1;
    ok = (spawn(&spinner, "atomic-atomic", 1) != NULL) && waitFlag(&g_spinDone);
    printf("  (atomic spinner: the counter moved by %lu while it spun,"
           " %lu while it waited)\n", g_c1 - g_c0, g_c2 - g_c1);
    check("2 an atomic spinner: the counter did not run",
          ok ? (g_c1 - g_c0) : 0xFFFFFFFFUL, 0);
    check("3 once it waits, the counter runs again",
          (ok && (g_c2 != g_c1)), 1);

    g_stop = 1;
    waitFlag(&g_counterDone);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
