/*
 * xmsgfree.c -- a 68k program: an XMsg freed by the side that did not make it, the type a PPC XMsg arrives with, and the length AllocXMsg gives it.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/libraries.h>
#include <exec/memory.h>
#include <exec/ports.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <powerpc/powerpc.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

/* declared, not defined: the startup defines and opens it (tests/sigdump.c) */
extern struct DosLibrary* DOSBase;

#define _LVOAllocXMsgPPC    -666
#define _LVOFreeXMsgPPC     -672
#define _LVOPutXMsgPPC      -678

#ifndef NT_XMSGPPC
#define NT_XMSGPPC          103
#endif

struct PPCBase* PowerPCBase = NULL;

static int fails;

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

static void clearArgs(struct PPCArgs* pa)
{
    LONG i;

    for (i = 0; i < (LONG)(sizeof(*pa) / 4); i++)
    {
        ((ULONG*)pa)[i] = 0;
    }
}

/* F8: the mn_Length AllocXMsg gives a body of this size, the message freed again */
static void checkLen(const char* what, ULONG body, ULONG want)
{
    struct Message* m   = AllocXMsg(body, NULL);
    ULONG           len = m ? (ULONG)m->mn_Length : 0;

    if (m)
    {
        FreeXMsg(m);
    }
    check(what, len, want);
}

/* a PPC library call by its LVO: r3 the base, r4 and r5 the arguments; r3 back */
static LONG ppcCall(LONG lvo, ULONG r4, ULONG r5, ULONG* r3out)
{
    struct PPCArgs pa;
    LONG           r;

    clearArgs(&pa);
    pa.PP_Code    = (APTR)PowerPCBase;
    pa.PP_Offset  = lvo;
    pa.PP_Regs[0] = (ULONG)PowerPCBase;
    pa.PP_Regs[1] = r4;
    pa.PP_Regs[8] = r5;
    r = RunPPC(&pa);
    if (r3out)
    {
        *r3out = pa.PP_Regs[0];
    }
    return r;
}

int main(void)
{
    struct MsgPort* port;
    struct Message* msg;
    struct Message* got = NULL;
    ULONG           ppcMsg = 0;
    LONG            r;
    LONG            i;
    APTR            vec;

    printf("xmsgfree -- an XMsg freed by the other side, its type on arrival and its length (F6, F8)\n\n");

    if (!(PowerPCBase = (struct PPCBase*)OpenLibrary("powerpc.library", 15)))
    {
        printf("  powerpc.library would not open\n\nFAIL\n");
        return 20;
    }
    if (!(port = CreateMsgPort()))
    {
        printf("  CreateMsgPort failed\n\nFAIL\n");
        CloseLibrary((struct Library*)PowerPCBase);
        return 20;
    }

    /* F8: the length by body size; the 68k side's own alloc and free, which every library frees right */
    checkLen("F8.1 AllocXMsg(64): mn_Length", 64, 96);
    checkLen("F8.2 AllocXMsg(13): mn_Length", 13, 64);
    checkLen("F8.3 AllocXMsg(12): mn_Length", 12, 32);
    checkLen("F8.4 AllocXMsg(1): mn_Length", 1, 32);
    checkLen("F8.5 AllocXMsg(110): mn_Length", 110, 160);

    /* 1-2: a 68k XMsg freed on the PPC side */
    msg = AllocXMsg(64, NULL);
    check("1 AllocXMsg here: a message", (msg != NULL), 1);
    printf("  (FreeXMsgPPC on it: a library without F6 stops here -- reset if it does)\n");
    fflush(stdout);
    r = ppcCall(_LVOFreeXMsgPPC, (ULONG)msg, 0, NULL);
    check("2 FreeXMsgPPC on it, on the PPC side: PPERR_SUCCESS", (ULONG)r, PPERR_SUCCESS);

    /* 3-4: a PPC XMsg freed here */
    r = ppcCall(_LVOAllocXMsgPPC, 64, 0, &ppcMsg);
    check("3 AllocXMsgPPC on the PPC side: a message", ((r == PPERR_SUCCESS) && (ppcMsg != 0)), 1);
    if (ppcMsg)
    {
        FreeXMsg((struct Message*)ppcMsg);
    }
    check("4 FreeXMsg on it, here, returned", (ppcMsg != 0), 1);

    /* 5-7: a PPC XMsg sent here, then freed unreplied */
    ppcMsg = 0;
    ppcCall(_LVOAllocXMsgPPC, 64, 0, &ppcMsg);
    if (ppcMsg)
    {
        ppcCall(_LVOPutXMsgPPC, (ULONG)port, ppcMsg, NULL);
        for (i = 0; (i < 100) && !(got = GetMsg(port)); i++)
        {
            Delay(1);
        }
    }
    check("5 a PPC XMsg sent here with PutXMsgPPC arrived", ((got != NULL) && ((ULONG)got == ppcMsg)), 1);
    check("6 ... with its type NT_XMSGPPC, as on WarpOS", got ? (ULONG)got->mn_Node.ln_Type : 0, NT_XMSGPPC);
    check("F8.6 ... and its mn_Length, the PPC side's figure", got ? (ULONG)got->mn_Length : 0, 96);
    if (got)
    {
        FreeXMsg(got);
    }
    check("7 FreeXMsg on it, unreplied, returned", (got != NULL), 1);

    /* 8: each side its own */
    msg = AllocXMsg(64, NULL);
    if (msg)
    {
        FreeXMsg(msg);
    }
    ppcMsg = 0;
    ppcCall(_LVOAllocXMsgPPC, 64, 0, &ppcMsg);
    if (ppcMsg)
    {
        ppcCall(_LVOFreeXMsgPPC, ppcMsg, 0, NULL);
    }
    check("8 each side frees its own", ((msg != NULL) && (ppcMsg != 0)), 1);

    /* 9: the memory list */
    vec = AllocVec32(256, MEMF_PUBLIC | MEMF_CLEAR);
    check("9 AllocVec32 after it all: the memory list holds", (vec != NULL), 1);
    if (vec)
    {
        FreeVec32(vec);
    }

    DeleteMsgPort(port);
    CloseLibrary((struct Library*)PowerPCBase);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
