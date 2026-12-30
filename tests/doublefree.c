/*
 * doublefree.c -- a program that frees PPC memory twice is stopped, and the others can still allocate.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <exec/ports.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <powerpc/portsPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define PARTS           3
#define BLOCK           64UL            /* 96 bytes in the puddle, with the 32 of its header */
#define BLOCK_CHUNK     96UL
#define MB              0x100000UL
#define TEN_SECONDS     1000            /* waits of 10 ms */
#define NOTICE_WAIT     2000            /* 20 s: Kryten passes about every 5 s */

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static STRPTR names[PARTS] = { "doublefree culprit 1", "doublefree culprit 2", "doublefree culprit 3" };

/* 1 ready, 2 about to do the wrong free, 3 the wrong free returned, 9 could not allocate */
static volatile ULONG g_stage[PARTS];
static volatile ULONG g_go[PARTS];
static volatile ULONG g_ask, g_answered, g_quit;
static volatile ULONG g_block;
static volatile ULONG g_helperUp, g_helperGone;

static APTR sharedPool, sharedKeep, sharedB, sharedC, sharedKeep2;

static int fails;

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-58s got 0x%08lx want 0x%08lx  %s\n", what, got, want, ok ? "ok" : "FAIL");
    fflush(stdout);
}

/* until the main program lets part n go; 0 when the test ends early */
static int waitGo(ULONG n)
{
    g_stage[n] = 1;
    while (!g_go[n])
    {
        if (g_quit)
        {
            return 0;
        }
        WaitTime(0, 10000);
    }
    return 1;
}

/* a free chunk starts at the block. The first block keeps the puddle in the pool */
void culprit1(void)
{
    APTR pool, keep = NULL, b = NULL;

    if (pool = CreatePoolPPC(MEMF_PUBLIC, 4096, 1024))
    {
        keep = AllocPooledPPC(pool, BLOCK);
        b    = AllocPooledPPC(pool, BLOCK);
    }
    if ((!keep) || (!b))
    {
        g_stage[0] = 9;
        return;
    }
    if (waitGo(0))
    {
        FreePooledPPC(pool, b, BLOCK);
        g_stage[0] = 2;
        FreePooledPPC(pool, b, BLOCK);
        g_stage[0] = 3;
    }
}

/* the block has joined the free chunk below it, so it starts inside one */
void culprit2(void)
{
    APTR pool, keep = NULL, b = NULL, c = NULL, keep2 = NULL;

    if (pool = CreatePoolPPC(MEMF_PUBLIC, 4096, 1024))
    {
        keep  = AllocPooledPPC(pool, BLOCK);
        b     = AllocPooledPPC(pool, BLOCK);
        c     = AllocPooledPPC(pool, BLOCK);
        keep2 = AllocPooledPPC(pool, BLOCK);
    }
    if ((!keep) || (!b) || (!c) || (!keep2) || ((ULONG)c != (ULONG)b + BLOCK_CHUNK))
    {
        g_stage[1] = 9;
        return;
    }
    if (waitGo(1))
    {
        FreePooledPPC(pool, b, BLOCK);
        FreePooledPPC(pool, c, BLOCK);
        g_stage[1] = 2;
        FreePooledPPC(pool, c, BLOCK);
        g_stage[1] = 3;
    }
}

/* the size reaches over the end of the block into the free chunk above it; the pool is the
 * main program's, so the helper can look at what is left of it */
void culprit3(void)
{
    if (waitGo(2))
    {
        FreePooledPPC(sharedPool, sharedC, BLOCK);
        g_stage[2] = 2;
        FreePooledPPC(sharedPool, sharedB, BLOCK + BLOCK_CHUNK);
        g_stage[2] = 3;
    }
}

/* allocates and frees one block each time it is asked; needs nothing from the 68k */
void helper(void)
{
    ULONG asked;
    APTR  block;

    g_helperUp = 1;
    while (!g_quit)
    {
        if ((asked = g_ask) != g_answered)
        {
            if (block = AllocPooledPPC(sharedPool, BLOCK))
            {
                FreePooledPPC(sharedPool, block, BLOCK);
            }
            g_block    = (ULONG)block;
            g_answered = asked;
        }
        WaitTime(0, 10000);
    }
    g_helperGone = 1;
}

static struct TaskPPC* makeTask(APTR code, STRPTR name, struct Message* notice)
{
    struct TaskPPC* me = FindTaskPPC(NULL);
    struct TagItem  ti[8];
    LONG            n = 0;

    ti[n].ti_Tag    = TASKATTR_CODE;
    ti[n++].ti_Data = (ULONG)code;
    ti[n].ti_Tag    = TASKATTR_NAME;
    ti[n++].ti_Data = (ULONG)name;
    ti[n].ti_Tag    = TASKATTR_PRI;
    ti[n++].ti_Data = (ULONG)(LONG)me->tp_Task.tc_Node.ln_Pri;
    ti[n].ti_Tag    = TASKATTR_STACKSIZE;
    ti[n++].ti_Data = 16384;
    ti[n].ti_Tag    = TASKATTR_R2;
    ti[n++].ti_Data = getR2();
    if (notice)
    {
        ti[n].ti_Tag    = TASKATTR_NOTIFYMSG;
        ti[n++].ti_Data = (ULONG)notice;
    }
    ti[n].ti_Tag  = TAG_END;
    ti[n].ti_Data = 0;
    return CreateTaskPPC(ti);
}

/* until *flag is want: every 10 ms, at most tries times */
static int waitFor(volatile ULONG* flag, ULONG want, LONG tries)
{
    LONG i;

    for (i = 0; i < tries; i++)
    {
        if (*flag == want)
        {
            return 1;
        }
        WaitTime(0, 10000);
    }
    return 0;
}

/* until the culprit is stopped (TS_REMOVED), at most 10 s. Its memory is freed by Kryten
 * later, seconds after this has seen it */
static int waitStopped(struct TaskPPC* t)
{
    LONG i;

    for (i = 0; i < TEN_SECONDS; i++)
    {
        if (*((volatile UBYTE*)&t->tp_Task.tc_State) == TS_REMOVED)
        {
            return 1;
        }
        WaitTime(0, 10000);
    }
    return 0;
}

/* the tasks that still wait run this program's code: they end before it does */
static int giveUp(const char* why)
{
    g_quit = 1;
    WaitTime(0, 500000);
    printf("\n%s\n\nFAIL\n", why);
    fflush(stdout);
    return 20;
}

int main(void)
{
    static const char* aText[PARTS] = { "1a stopped in the second free, not before, not after",
                                        "2a stopped in the second free, not before, not after",
                                        "3a stopped in the free that is too long" };
    static const char* bText[PARTS] = { "1b another task allocated within 10 s",
                                        "2b another task allocated within 10 s",
                                        "3b another task allocated within 10 s" };
    static const char* cText[PARTS] = { "1c 1 MB of new memory after Continue",
                                        "2c 1 MB of new memory after Continue",
                                        "3c 1 MB of new memory after Continue" };
    APTR               code[PARTS];
    struct TaskPPC*    culprit[PARTS];
    struct Message*    notice[PARTS];
    struct MsgPortPPC* port;
    APTR               probe;
    ULONG              n, arrived;
    LONG               i;

    code[0] = (APTR)culprit1;
    code[1] = (APTR)culprit2;
    code[2] = (APTR)culprit3;

    printf("doublefree -- a program that frees memory twice does not stop the others\n");
    printf("  Three tasks are stopped. Each opens one requester with its name in it.\n");
    printf("  No \"PowerPC Exception\" window may open.\n");
    printf("  Click Continue when this program asks for it.\n\n");
    fflush(stdout);

    /* everything that needs the 68k's MasterControl, before the first crash */
    port = CreateMsgPortPPC();
    if (sharedPool = CreatePoolPPC(MEMF_PUBLIC, 4096, 1024))
    {
        sharedKeep  = AllocPooledPPC(sharedPool, BLOCK);
        sharedB     = AllocPooledPPC(sharedPool, BLOCK);
        sharedC     = AllocPooledPPC(sharedPool, BLOCK);
        sharedKeep2 = AllocPooledPPC(sharedPool, BLOCK);
    }
    if ((!port) || (!sharedKeep) || (!sharedB) || (!sharedC) || (!sharedKeep2)
        || ((ULONG)sharedC != (ULONG)sharedB + BLOCK_CHUNK))
    {
        return giveUp("  no port, no pool, or its blocks do not follow each other: nothing was tested");
    }
    for (n = 0; n < PARTS; n++)
    {
        if (!(notice[n] = (struct Message*)AllocVecPPC(sizeof(struct Message), MEMF_PUBLIC | MEMF_CLEAR, 0)))
        {
            return giveUp("  no memory: nothing was tested");
        }
        notice[n]->mn_ReplyPort = (struct MsgPort*)port;
        notice[n]->mn_Length    = sizeof(struct Message);
        if (!(culprit[n] = makeTask(code[n], names[n], notice[n])))
        {
            return giveUp("  CreateTaskPPC failed: nothing was tested");
        }
        if (!waitFor(&g_stage[n], 1, TEN_SECONDS))
        {
            return giveUp("  a culprit did not get ready within 10 s: nothing was tested");
        }
    }
    if ((!makeTask((APTR)helper, "doublefree helper", NULL)) || (!waitFor(&g_helperUp, 1, TEN_SECONDS)))
    {
        return giveUp("  the helper did not start: nothing was tested");
    }
    g_ask = 100;
    if ((!waitFor(&g_answered, 100, TEN_SECONDS)) || (!g_block))
    {
        return giveUp("  the helper could not allocate before any crash: nothing was tested");
    }

    for (n = 0; n < PARTS; n++)
    {
        g_go[n] = 1;
        if (!waitStopped(culprit[n]))
        {
            check(aText[n], g_stage[n], 2);
            return giveUp("  the culprit was not stopped within 10 s");
        }
        check(aText[n], g_stage[n], 2);

        g_ask = n + 1;
        if (!waitFor(&g_answered, n + 1, TEN_SECONDS))
        {
            check(bText[n], 0, 1);
            return giveUp("  The PPC memory semaphore is still held by the task that was stopped.\n"
                          "  No PPC program can allocate now: reset the Amiga.");
        }
        check(bText[n], (g_block != 0), 1);
        if (n == 2)
        {
            check("3d the block of the refused free is still in use", g_block, (ULONG)sharedC);
        }

        printf("     --> it must say:  %s freed memory that is already free.\n", names[n]);
        printf("         click Continue in the requester\n");
        fflush(stdout);
        if (probe = AllocVecPPC(MB, MEMF_PUBLIC, 0))
        {
            FreeVecPPC(probe);
        }
        check(cText[n], (probe != NULL), 1);
    }

    printf("  (up to 20 s for the library's clean-up task ...)\n");
    fflush(stdout);
    arrived = 0;
    for (i = 0; (i < NOTICE_WAIT) && (arrived < PARTS); i++)
    {
        while (GetMsgPPC(port))
        {
            arrived++;
        }
        WaitTime(0, 10000);
    }
    check("4  the three stopped tasks are cleaned up", arrived, PARTS);

    g_quit = 1;
    waitFor(&g_helperGone, 1, TEN_SECONDS);
    WaitTime(0, 100000);

    DeletePoolPPC(sharedPool);
    if (probe = AllocVecPPC(4096, MEMF_PUBLIC, 0))
    {
        FreeVecPPC(probe);
    }
    check("5  the shared pool is deleted, AllocVecPPC works", (probe != NULL), 1);

    if (arrived == PARTS)               /* else a notice may still come to the port */
    {
        for (n = 0; n < PARTS; n++)
        {
            FreeVecPPC(notice[n]);
        }
        DeleteMsgPortPPC(port);
    }

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
