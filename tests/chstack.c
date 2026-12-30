/*
 * chstack.c -- ChangeStack's result, the bounds it records, a request smaller than the stack, and a second call from deeper than the old size.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define LEVEL_BYTES 1024

static int   fails;
static ULONG g_deep;        /* the level at which the second call is made */
static ULONG g_size2;
static LONG  g_r2;
static ULONG g_bad;         /* levels whose data did not survive */

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-54s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
}

/* each level keeps LEVEL_BYTES of its own on the stack, marked by its level */
static void dive(ULONG level)
{
    volatile UBYTE buf[LEVEL_BYTES];

    buf[0] = (UBYTE)level;
    buf[LEVEL_BYTES - 1] = (UBYTE)(level ^ 0x5A);
    if (level < g_deep)
    {
        dive(level + 1);
    }
    else
    {
        printf("  (level %lu: the second ChangeStack)\n", level);
        fflush(stdout);
        g_r2 = ChangeStack(g_size2);
    }
    if ((buf[0] != (UBYTE)level) || (buf[LEVEL_BYTES - 1] != (UBYTE)(level ^ 0x5A)))
    {
        g_bad++;
    }
}

int main(void)
{
    struct TaskPPC* me = FindTaskPPC(NULL);
    ULONG           s0 = me->tp_StackSize;
    ULONG           s1 = s0 + s0 / 8 + 65536;
    ULONG           lo, hi;
    LONG            r;

    printf("chstack -- ChangeStack's result, bounds, a smaller request, a second call from deep (E4)\n\n");
    printf("  (the task's stack: %lu bytes, 0x%08lx..0x%08lx)\n",
           s0, (ULONG)me->tp_Task.tc_SPLower, (ULONG)me->tp_Task.tc_SPUpper);

    /* 1-2 */
    r  = ChangeStack(s1);
    lo = (ULONG)me->tp_Task.tc_SPLower;
    hi = (ULONG)me->tp_Task.tc_SPUpper;
    check("1 ChangeStack to a bigger size: CHSTACK_SUCCESS", (ULONG)r, (ULONG)CHSTACK_SUCCESS);
    check("2 ... the bounds cover the whole new block", hi - lo, s1);

    /* 3 */
    r = ChangeStack(4096);
    check("3 ChangeStack(4096), smaller: CHSTACK_SUCCESS", (ULONG)r, (ULONG)CHSTACK_SUCCESS);
    check("3b ... the bounds unchanged",
          (((ULONG)me->tp_Task.tc_SPLower == lo) && ((ULONG)me->tp_Task.tc_SPUpper == hi)), 1);

    /* 4 */
    g_deep  = s0 / LEVEL_BYTES + 16;
    g_size2 = s1 + 65536;
    printf("  (%lu levels of %lu bytes, past the original %lu: a library without E4\n"
           "   crashes in the second ChangeStack -- reset after it)\n", g_deep, (ULONG)LEVEL_BYTES, s0);
    fflush(stdout);
    dive(1);
    check("4 a second ChangeStack from deep: CHSTACK_SUCCESS", (ULONG)g_r2, (ULONG)CHSTACK_SUCCESS);
    check("4b ... back in main, every level's data intact", g_bad, 0);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
