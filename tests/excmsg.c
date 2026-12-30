/*
 * excmsg.c -- message ports and signals from an exception handler.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/ports.h>
#include <exec/tasks.h>
#include <powerpc/powerpc.h>
#include <powerpc/portsPPC.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

/* The decrementer's EXCID bit is not in the public header (tests/timedexc.c). */
#define T_EXCF_DEC  (1UL << 9)

#define NMSG        32          /* messages the handler puts in part 1 */
#define ROUNDS      250         /* 20 ms waits: about five seconds */

struct TestMsg
{
    struct Message  tm_Msg;
    ULONG           tm_Seq;
};

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

/* Shared with the handler. */
static struct MsgPortPPC* volatile g_port;
static struct TaskPPC* volatile    g_task;
static struct TestMsg*             g_msgs;
static struct Message* volatile    g_toReply;
static volatile ULONG              g_sigMask;
static volatile ULONG              g_next;
static volatile ULONG              g_limit;
static volatile ULONG              g_ticks;
static volatile ULONG              g_sent;

/*
 * A LARGECONTEXT handler: r2 = EXCATTR_DATA (our small-data base), r3 = the
 * EXCContext. Every other decrementer exception it puts the next message,
 * signals the main task, and replies a message the main task left for it.
 * It returns EXCRETURN_NORMAL, so the library's own tick work still runs.
 */
ULONG handler(struct EXCContext* ctx)
{
    g_ticks++;

    if ((g_task) && (g_ticks & 1))
    {
        if (g_next < g_limit)
        {
            struct TestMsg* m = &g_msgs[g_next];

            m->tm_Seq = g_next;
            g_next++;
            PutMsgPPC(g_port, (struct Message*)m);
        }

        SignalPPC(g_task, g_sigMask);
        g_sent++;

        if (g_toReply)
        {
            struct Message* r = g_toReply;

            g_toReply = NULL;
            ReplyMsgPPC(r);
        }
    }
    return EXCRETURN_NORMAL;
}

static int fails;

static void check(const char* what, ULONG got, ULONG want, const char* rel)
{
    int ok;

    if (rel[0] == '=')
    {
        ok = (got == want);
    }
    else if (rel[0] == '>')
    {
        ok = (got >= want);
    }
    else
    {
        ok = (got < want);
    }

    if (!ok)
    {
        fails++;
    }
    printf("  %-48s got %-8lu %s %-8lu  %s\n",
           what, got, rel, want, ok ? "ok" : "FAIL");
}

int main(void)
{
    struct TagItem      ti[6];
    struct MsgPortPPC*  replyPort = NULL;
    struct Message*     replyMsg  = NULL;
    struct TaskPPC*     me;
    struct TestMsg*     m;
    struct Message*     r;
    APTR                xlock = NULL;
    LONG                sigBit = -1, dummyBit = -1;
    ULONG               portMask, dummyMask, got;
    ULONG               expected = 0, orderErrors = 0, typeErrors = 0;
    ULONG               sigsSeen = 0, mutexCalls = 0, rounds, i;

    printf("excmsg -- message ports and signals from an exception handler\n\n");

    me        = FindTaskPPC(NULL);
    g_port    = CreateMsgPortPPC();
    replyPort = CreateMsgPortPPC();
    sigBit    = AllocSignalPPC(-1);
    dummyBit  = AllocSignalPPC(-1);
    g_msgs    = (struct TestMsg*)AllocVecPPC(sizeof(struct TestMsg) * (NMSG + 1),
                                             MEMF_PUBLIC | MEMF_CLEAR, 0);
    replyMsg  = (struct Message*)AllocVecPPC(sizeof(struct Message),
                                             MEMF_PUBLIC | MEMF_CLEAR, 0);

    if ((!g_port) || (!replyPort) || (sigBit < 0) || (dummyBit < 0) ||
        (!g_msgs) || (!replyMsg))
    {
        printf("  could not set up ports, signals or memory\n\nFAIL\n");
        fails++;
        goto cleanup;
    }

    g_sigMask = 1UL << sigBit;
    dummyMask = 1UL << dummyBit;
    portMask  = 1UL << g_port->mp_Port.mp_SigBit;
    g_limit   = NMSG;

    ti[0].ti_Tag  = EXCATTR_CODE;
    ti[0].ti_Data = (ULONG)&handler;
    ti[1].ti_Tag  = EXCATTR_DATA;
    ti[1].ti_Data = getR2();
    ti[2].ti_Tag  = EXCATTR_EXCID;
    ti[2].ti_Data = T_EXCF_DEC;
    ti[3].ti_Tag  = EXCATTR_FLAGS;
    ti[3].ti_Data = EXCF_GLOBAL | EXCF_LARGECONTEXT;
    ti[4].ti_Tag  = EXCATTR_PRI;
    ti[4].ti_Data = 0;
    ti[5].ti_Tag  = TAG_END;
    ti[5].ti_Data = 0;

    xlock = SetExcHandler(ti);
    if (!xlock)
    {
        printf("  SetExcHandler failed -- the library refused a GLOBAL|"
               "LARGECONTEXT decrementer handler\n\nFAIL\n");
        fails++;
        goto cleanup;
    }

    /*
     * 1-3. NMSG messages from the handler, in order, and its signal -- while
     *      this task takes pp_Mutex over and over (SignalPPC to itself), so
     *      decrementer exceptions keep landing inside it.
     */
    g_task = me;

    for (rounds = 0; (expected < NMSG) && (rounds < ROUNDS); rounds++)
    {
        for (i = 0; i < 50; i++)
        {
            SignalPPC(me, dummyMask);
            mutexCalls++;
        }
        SetSignalPPC(0, dummyMask);

        got = WaitTime(portMask | g_sigMask, 20000);
        if (got & g_sigMask)
        {
            sigsSeen++;
        }

        while (m = (struct TestMsg*)GetMsgPPC(g_port))
        {
            if (m->tm_Seq != expected)
            {
                orderErrors++;
            }
            if (m->tm_Msg.mn_Node.ln_Type != NT_MESSAGE)
            {
                typeErrors++;
            }
            expected++;
        }
    }

    printf("  %lu handler calls, %lu signals sent, %lu pp_Mutex rounds, %lu waits\n",
           g_ticks, g_sent, mutexCalls, rounds);
    check("1 every message from the handler arrived", expected, NMSG, "=");
    check("2 in order", orderErrors, 0, "=");
    check("2b as NT_MESSAGE", typeErrors, 0, "=");
    check("3 the handler's signal arrived", sigsSeen, 1, ">");

    /* 4-5. A reply made in the handler reaches a PPC port, as NT_REPLYMSG. */
    replyMsg->mn_ReplyPort = (struct MsgPort*)replyPort;
    replyMsg->mn_Length    = sizeof(struct Message);
    g_toReply = replyMsg;

    r = NULL;
    for (rounds = 0; (!r) && (rounds < ROUNDS); rounds++)
    {
        WaitTime(1UL << replyPort->mp_Port.mp_SigBit, 20000);
        r = GetMsgPPC(replyPort);
    }
    check("4 the handler's reply arrived", (r == replyMsg), 1, "=");
    check("5 as NT_REPLYMSG", r ? r->mn_Node.ln_Type : 0, NT_REPLYMSG, "=");

    /*
     * 6. WaitPortPPC wakes for a message only a handler puts: one more, the
     *    kernel merging it after the wait. On a broken library this blocks.
     */
    g_limit = NMSG + 1;
    m = (struct TestMsg*)WaitPortPPC(g_port);
    m = (struct TestMsg*)GetMsgPPC(g_port);
    check("6 WaitPortPPC woke for the handler's message",
          m ? m->tm_Seq : 0, NMSG, "=");

cleanup:
    g_task = NULL;
    if (xlock)
    {
        RemExcHandler(xlock);
    }
    if (g_port)
    {
        while (GetMsgPPC(g_port));
        DeleteMsgPortPPC(g_port);
    }
    if (replyPort)
    {
        while (GetMsgPPC(replyPort));
        DeleteMsgPortPPC(replyPort);
    }
    if (sigBit >= 0)
    {
        FreeSignalPPC(sigBit);
    }
    if (dummyBit >= 0)
    {
        FreeSignalPPC(dummyBit);
    }
    if (g_msgs)
    {
        FreeVecPPC(g_msgs);
    }
    if (replyMsg)
    {
        FreeVecPPC(replyMsg);
    }

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
