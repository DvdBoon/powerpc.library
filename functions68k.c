// Copyright (c) 2019, 2020, 2024 Dennis van der Boon
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include <proto/exec.h>
#include <clib/powerpc_protos.h>
#include <proto/prometheus.h>
#include <exec/execbase.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <exec/ports.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/dos.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>

#include "constants.h"
#include "libstructs.h"
#include "Internals68k.h"

/* the library's own two functions, through its base as a program calls them */
#define AllocVec32(size, attributes) \
    LP2(0x36, APTR, AllocVec32, ULONG, size, d0, ULONG, attributes, d1, , PowerPCBase)
#define FreeVec32(memblock) \
    LP1NR(0x3c, FreeVec32, APTR, memblock, a1, , PowerPCBase)

extern APTR OldRemTask;
extern struct ExecBase* mySysBase;

/********************************************************************************************
*
*	struct Library* Open (void)
*
*********************************************************************************************/

LIBFUNC68K struct Library* myOpen(struct PPCBase* PowerPCBase __asm("a6"))
{
    struct Task* myTask;

    if (PowerPCBase)
    {
        struct ExecBase* SysBase = PowerPCBase->PPC_SysLib;
        myTask = SysBase->ThisTask;
        myTask->tc_Flags |= TF_PPC;
        PowerPCBase->PPC_LibNode.lib_OpenCnt += 1;
        PowerPCBase->PPC_LibNode.lib_Flags &= (~LIBF_DELEXP);
    }

    return ((struct Library*)PowerPCBase);
}

LIBFUNC68K struct Library* warpOpen(struct Library* WarpBase __asm("a6"))
{
    if (WarpBase)
    {
        WarpBase->lib_OpenCnt += 1;
        WarpBase->lib_Flags &= (~LIBF_DELEXP);
    }

    return (WarpBase);
}

/********************************************************************************************
*
*	void Close (void)
*
*********************************************************************************************/

LIBFUNC68K BPTR myClose(struct PPCBase* PowerPCBase __asm("a6"))
{
    BPTR mySeglist = 0;

    if (PowerPCBase->PPC_LibNode.lib_OpenCnt -=1)
    {
        return 0;
    }

    if (PowerPCBase->PPC_LibNode.lib_Flags &= (~LIBF_DELEXP))
    {
        mySeglist = myExpunge(PowerPCBase);
        return mySeglist;
    }
    return 0;
}

LIBFUNC68K BPTR warpClose(struct Library* WarpBase __asm("a6"))
{
    BPTR mySeglist = 0;

    if (WarpBase->lib_OpenCnt -=1)
    {
        return 0;
    }

    if (WarpBase->lib_Flags &= (~LIBF_DELEXP))
    {
        //mySeglist = warpExpunge(WarpBase);    If implementing Expunge, pay attention to this.
        return mySeglist;
    }
    return 0;
}

/********************************************************************************************
*
*	void Expunge (void)
*
*********************************************************************************************/

LIBFUNC68K BPTR myExpunge(struct PPCBase* PowerPCBase __asm("a6"))
{
    return NULL;
#if 0
    if (!(PowerPCBase->PPC_LibNode.lib_OpenCnt))
    {
        PowerPCBase->PPC_LibNode.lib_Flags |= LIBF_DELEXP;
        return NULL;
    }

    struct ExecBase *SysBase = PowerPCBase->PPC_SysLib;
    BPTR mySeglist = (BPTR)PowerPCBase->PPC_SegList;

    Disable();
    Remove((struct Node*)PowerPCBase);
    FreeMem((APTR)PowerPCBase,
            (ULONG)(PowerPCBase->PPC_LibNode.lib_NegSize+PowerPCBase->PPC_LibNode.lib_PosSize));
    //FreeVec((APTR) ppc code functions
    Enable();
    return mySeglist;
#endif
}

/********************************************************************************************
*
*	void Reserved (void)
*
*********************************************************************************************/

LIBFUNC68K ULONG myReserved(void)
{
    return 0;
}

/********************************************************************************************
*
*	LONG RunPPC(struct PowerPC* message)
*
********************************************************************************************/

LIBFUNC68K LONG myCRunPPC(struct PrivatePPCBase* PowerPCBase __asm("a6"), struct PPCArgs* PPStruct __asm("a0"))
{
    ULONG  stackMem, stackSize = 0, taskName;   //M3: stackSize and newPPCTask are set by a first call only; the kernel reads them only for a new task
    APTR   stackPP;
    UWORD  cmndSize;
    struct NewTask* newPPCTask = NULL;
    struct CommandLineInterface* comLineInt;
    STRPTR cmndName;

    struct ExecBase* SysBase      = PowerPCBase->pp_PowerPCBase.PPC_SysLib;
    struct Task* thisTask         = SysBase->ThisTask;
    struct Process* thisProc      = (struct Process*)thisTask;

    if (thisTask->tc_Node.ln_Type != NT_PROCESS)
    {
        return (PPERR_MISCERR);
    }

    /*
     * M7: THE ENTRY IS FOUND UNDER FORBID (FindMirror, support68k.c, which has the
     * reasons). It is this task's own entry, which only this task's exit frees, so
     * the rest of the call uses it outside the Forbid. NULL: this task has none yet.
     */
    struct MirrorTask* myMirror = FindMirror(PowerPCBase, thisTask);
    struct TaskPPC*    ppcTask  = NULL;     //its PPC task, read once: GortInt clears mt_PPCTask from the interrupt

    if (myMirror)
    {
        if (myMirror->mt_Flags & PPF_ASYNC)
        {
            return (PPERR_ASYNCERR);
        }
        /*
         * ITS PPC TASK IS GONE: it crashed (ID_FAIL) or was deleted (ID_END). The entry
         * goes, and this call starts a fresh PPC task below. Inside a Run68K callback
         * (mt_Depth) the call that runs the callback still uses the entry: refused, until
         * that call has returned too. Test: tests/mirrorend.
         */
        if (!(ppcTask = myMirror->mt_PPCTask))
        {
            if (myMirror->mt_Depth)
            {
                return (PPERR_MISCERR);
            }
            commonRemTask(NULL, 1, SysBase);
            myMirror = NULL;
        }
    }

    /*
     * THE CALL'S OWN CHECKS COME FIRST, AND A NEW MIRROR ENTRY IS LISTED LAST
     * -- M3 (REVIEW-LIB.md). The entry of a first call was put on
     * pp_MirrorList before the task's memory was allocated and before the
     * PP_Stack checks below. When one of those failed, the call returned
     * PPERR_MISCERR and left the entry listed with no PPC task: the next call
     * found it, skipped this setup, and sent a frame with the task address
     * and stack size never set, and DispatchPPC (kernel.c) built a task
     * there. The frame and the task memory leaked. A first call with
     * PP_Stack and PPF_ASYNC did it every time.
     *
     * Now the stack checks and the stack copy come before anything is made,
     * and a first call lists its entry only when the entry, its port and the
     * task memory all exist; a failure frees what was made and puts back the
     * caller's TF_PPC bit as it found it. WarpOS's CreateCoreEntry lists its
     * entry last the same way, freeing its parts on a failure
     * (powerpc.s:3800-3833). 17.13b had this hole (powerpc.s:3640-3657,
     * :3726). A failure still returns PPERR_MISCERR, where WarpOS's RunPPC
     * returns PPERR_SUCCESS without running the call (powerpc.s:827-828,
     * :914-917).
     *
     * THE CALLER'S PPCArgs IS NOT WRITTEN, apart from the registers coming
     * back (myWaitForPPC) -- REVIEW-LIB.md M2. The copy of the stack
     * arguments, in PPC memory, goes in the FRAME, and this function frees
     * it once the call is over. It used to replace the caller's PP_Stack
     * with the copy, or with NULL, and the reply freed it there, so PP_Stack
     * came back pointing at freed memory; 17.13b does the same
     * (powerpc.s:3756-3757, :3774, :3897-3903). WarpOS hands the caller's
     * struct back as it went in (powerpc.s:3952-3955, :4148-4151): THIS
     * MATCHES. A local, not a field of the mirror, so that a nested RunPPC
     * from a Run68K callback keeps its own.
     */
    stackPP = NULL;

    if ((PPStruct->PP_Stack) && (PPStruct->PP_StackSize))
    {
        /*
         * M6: PP_FLAGS IS A BITMASK, TESTED BY BIT. This and the async test
         * after SendMsgFrame compared it with PPF_ASYNC as a value, so
         * PPF_ASYNC with PPF_LINEAR, or any other bit beside it, was taken for
         * a call that waits: it ran synchronously, WaitForPPC then found
         * nothing out, and a stack was let through. The autodoc says the flags
         * "can be ore'd together" (powerpc.doc:530) and 17.13b tests the bit,
         * "btst #PPB_ASYNC" (powerpc.s:3760-3762). WarpOS documents the stack
         * refusal (powerpc.doc:578-580) and enforces it nowhere. tests/runppc68k.
         */
        if (PPStruct->PP_Flags & PPF_ASYNC)
        {
            return (PPERR_MISCERR);
        }
        if (!(stackPP = AllocVec32(PPStruct->PP_StackSize, MEMF_PUBLIC|MEMF_PPC|MEMF_REVERSE)))
        {
            return (PPERR_MISCERR);
        }
        CopyMem((const APTR)PPStruct->PP_Stack, stackPP, PPStruct->PP_StackSize);
    }

    if (!(myMirror))
    {
        ULONG hadPPC = thisTask->tc_Flags & TF_PPC;     //put back as found if the setup fails

        thisTask->tc_Flags &= ~TF_PPC;                  //the entry and its port in Amiga memory

        if (!(myMirror = (struct MirrorTask*)AllocVec(sizeof(struct MirrorTask), (MEMF_PUBLIC | MEMF_CLEAR))))
        {
            thisTask->tc_Flags |= hadPPC;
            if (stackPP)
            {
                FreeVec32(stackPP);
            }
            return (PPERR_MISCERR);
        }

        if(!(myMirror->mt_Port = CreateMsgPort()))
        {
            FreeVec(myMirror);
            thisTask->tc_Flags |= hadPPC;
            if (stackPP)
            {
                FreeVec32(stackPP);
            }
            return (PPERR_MISCERR);
        }

        myMirror->mt_Task    = thisTask;
        myMirror->mt_PPCTask = NULL;

        stackSize = ((((ULONG)(thisTask->tc_SPUpper) - (ULONG)(thisTask->tc_SPLower)) | 0x80000) & -128);

        if (!(stackMem = (ULONG)AllocVec32((stackSize + 2048), MEMF_PUBLIC | MEMF_PPC | MEMF_REVERSE)))
        {
            DeleteMsgPort(myMirror->mt_Port);
            FreeVec(myMirror);
            thisTask->tc_Flags |= hadPPC;
            if (stackPP)
            {
                FreeVec32(stackPP);
            }
            return (PPERR_MISCERR);
        }

        newPPCTask = (struct NewTask*)stackMem;

        for (int n=0; n<(sizeof(struct NewTask)/4); n++)
        {
            *((ULONG*)(stackMem)) = 0;
            stackMem +=4;
        }

        if (comLineInt = (struct CommandLineInterface*)((ULONG)(thisProc->pr_CLI <<2)))
        {
            if (!(cmndName = (STRPTR)((ULONG)(comLineInt->cli_CommandName <<2))))
            {
                cmndName = (STRPTR)thisTask->tc_Node.ln_Name;
                cmndSize = 255;
            }
            else
            {
                cmndSize = *((UBYTE*)(cmndName));
                cmndName += 1;
            }

        }
        else
        {
            cmndName = (STRPTR)thisTask->tc_Node.ln_Name;
            cmndSize = 255;
        }

        char* destName = (char*)((ULONG)&newPPCTask->nt_Name);

        ULONG pointer = 0;

        while ((cmndName[pointer]) && (pointer < (cmndSize + 1)))
        {
            destName[pointer] = cmndName[pointer];
            pointer += 1;
        }
        ULONG appendix = (ULONG)&destName[pointer];
        *((ULONG*)(appendix)) = ID_PPC;

        thisTask->tc_Flags |= TF_PPC;

        Disable();

        AddHead((struct List*)&PowerPCBase->pp_MirrorList, (struct Node*)myMirror);     //M3: listed last, once all it needs exists

        Enable();
    }

    struct MsgFrame* myFrame = CreateMsgFrame(PowerPCBase);

    myFrame->mf_Message.mn_Length       = MSGLEN;
    myFrame->mf_Identifier              = ID_TPPC;
    myFrame->mf_Message.mn_Node.ln_Type = NT_MESSAGE;
    myFrame->mf_Message.mn_Node.ln_Name = (APTR)stackSize;
    myFrame->mf_Message.mn_ReplyPort    = myMirror->mt_Port;
    myFrame->mf_MirrorPort              = myMirror->mt_Port;
    myFrame->mf_PPCTask                 = ppcTask;                  //NULL for a first call: the kernel makes the task (HandleMsgs, kernel.c)
    /*
     * THE SIGNALS SENT ARE TAKEN OFF THIS TASK -- M4 (REVIEW-LIB.md, 10 Nov 2026).
     * mf_Signals was built from tc_SigRecvd and left there, so the first Wait in
     * myWaitForPPC returned the same bits at once and sent them again as ID_LLPP:
     * a signal pending when RunPPC was called reached the PPC twice. 17.13b clears
     * what it sends (powerpc.s:3744-3747: bclr, and, eor); WarpOS does it under
     * Forbid (powerpc.s:3969-3980, and after a 68k job :4131-4142), and so does
     * this library's PPC side for Run68K (functionsppc.c:96-97). exec's SetSignal
     * fetches and clears in one step, as the DONE frame in myWaitForPPC already
     * does (item 20); 17.13b's xor is not atomic. The mirror's own port bit is
     * left alone. tests/runppc68k.c.
     */
    ULONG sendMask = 0xfffff000UL & ~(1UL << (ULONG)myMirror->mt_Port->mp_SigBit);

    myFrame->mf_Signals                 = SetSignal(0L, sendMask) & sendMask;
    myFrame->mf_Arg[0]                  = (ULONG)newPPCTask;
    myFrame->mf_Arg[1]                  = thisTask->tc_SigAlloc;
    myFrame->mf_Arg[2]                  = (ULONG)thisTask;

    copyLongs(SysBase, (APTR)PPStruct, (APTR)(&myFrame->mf_PPCArgs), sizeof(struct PPCArgs));
    myFrame->mf_PPCArgs.PP_Stack = stackPP;     //the copy, or NULL: the PPC side reads its stack arguments here

    /*
     * THE ENTRY KNOWS ITS PPC TASK FROM THE START: DispatchPPC (kernel.c) builds the task
     * in newPPCTask. mt_PPCTask used to be filled in when the first frame came back, in
     * WaitForPPC. A program that made one asynchronous call and ended without WaitForPPC
     * left it NULL, and commonRemTask then sent no ID_END: the PPC task stayed for ever,
     * with its memory. Before the frame goes, since GortInt compares it with the frames
     * that come back; in one Forbid with the send, so that a RemTask by another process
     * finds both or neither. 17.13b fills it in from the frames too (powerpc.s:3896,
     * :3925): THIS DIVERGES; WarpOS's entry holds the PPC process from its creation
     * (powerpc.s:3754-3755, :3816): THIS MATCHES. Test: tests/mirrorend.
     */
    Forbid();
    if (newPPCTask)
    {
        myMirror->mt_PPCTask = (struct TaskPPC*)newPPCTask;
    }
    SendMsgFrame(PowerPCBase, myFrame);
    Permit();

    if (PPStruct->PP_Flags & PPF_ASYNC)     //M6: a bit, as the stack test above
    {
        myMirror->mt_Flags = PPStruct->PP_Flags;
        return (PPERR_SUCCESS);
    }
    myMirror->mt_Flags = ((PPStruct->PP_Flags) | PPF_ASYNC);

    LONG status = myWaitForPPC(PowerPCBase, PPStruct);

    if (stackPP)
    {
        FreeVec32(stackPP);
    }
    return status;
}

/********************************************************************************************
*
*	LONG WaitForPPC(struct PowerPC* message)
*
********************************************************************************************/

/*
 * THE PPC TASK OF A CALL HAS CRASHED (ID_FAIL, from CommonExcError in kernel.c). The call
 * fails. The entry goes with the outermost call: a RunPPC made inside a Run68K callback
 * leaves it, for the call or the MirrorTask that runs the callback still uses it and finds
 * mt_Crashed when the callback is back.
 */
static LONG callCrashed(struct ExecBase* SysBase, struct MirrorTask* myMirror)
{
    if (!(myMirror->mt_Depth))
    {
        commonRemTask(NULL, 1, SysBase);
    }
    return (PPERR_MISCERR);
}

LIBFUNC68K LONG myWaitForPPC(struct PrivatePPCBase* PowerPCBase __asm("a6"), struct PPCArgs* PPStruct __asm("a0"))
{
    struct MsgFrame* myFrame;
    struct ExecBase* SysBase            = PowerPCBase->pp_PowerPCBase.PPC_SysLib;
    struct Task* thisTask               = SysBase->ThisTask;

    ULONG Signals;

    /* M7: found under Forbid, as RunPPC's is (FindMirror, support68k.c). */
    struct MirrorTask* myMirror = FindMirror(PowerPCBase, thisTask);

    if (myMirror)
    {
        if ((myMirror->mt_Flags) & PPF_ASYNC)
        {
            ((myMirror->mt_Flags) ^= PPF_ASYNC);
        }
        else
        {
            /*
             * M6: WAITERR, NOT ASYNCERR. A WaitForPPC with no asynchronous
             * call out is PPERR_WAITERR, "WaitFor[PPC/68K] after synchron
             * call" (powerpc.h:102); ASYNCERR is the other way round, a
             * synchronous call after an asynchronous one (:101), which
             * myCRunPPC gives. 17.13b answers WAITERR for a task with no
             * entry and for one with no call out (powerpc.s:3824-3825,
             * :3834-3837); WarpOS answers it for both as well
             * (powerpc.s:951-952, :957-959, :970). tests/runppc68k.
             */
            return (PPERR_WAITERR);
        }

        /*
         * Bits 0-11 do NOT cross, in either direction. 0x010 / 0x100 /
         * 0x400 are SIGF_SINGLE / SIGF_DOS / SIGF_WAIT, which are the
         * PPC side's OWN bits -- SIGF_DOS is each PPC task's message
         * port and SIGF_WAIT its WaitTime expiry -- so relaying them
         * from here forges a port wake and a timer expiry. Sonnet masks
         * both directions the same way: ~0xfff out of SigRecvd, low 12
         * kept on whichever side received them (powerpc.s:3744,
         * ppcfunctions.p:3663). An earlier revision of this file let
         * 0x510 through; FIXES.md item 19 records why that was wrong.
         *
         * The "+" rather than "|" is the original's, powerpc.s:3732:
         * "add.w #$fff,d6 / not.l d6" -- so a port bit below 12 carries
         * instead of merging. Exec never allocates one there.
         */
        ULONG andTemp = ~(0xfff
                          + (1 << (ULONG)myMirror->mt_Port->mp_SigBit));


        while (1)
        {
            while (1)
            {
                /*
                 * NO PRIORITY KLUDGE HERE -- P3 (REVIEW-LIB.md, 10 Nov 2026; the
                 * user's option B). This raised a negative priority to 0, for good,
                 * on every pass. 17.13b does the opposite: it lowers a priority of
                 * 0 or more to 0, "to prevent high pri stuff blocking the system
                 * like Heretic II", and leaves a negative one alone
                 * (powerpc.s:3851-3856). WarpOS has no such thing: its Wait_PPC runs
                 * the PPC's 68k calls on the caller's process at the caller's own
                 * priority (powerpc.s:4019-4167), and since V14 the PPC side ignores
                 * task priorities (WarpUP History.txt:469-471, "Use the NICE
                 * values"; here prirule.h). So a program keeps the priority it set.
                 * Should a game ever block the system through this, 17.13b's test
                 * is "if (pri >= 0) pri = 0". tests/runppc68k.c.
                 */

                /*  Only wait when the port is empty -- see the long note
                **  in support68k.c's copy of this loop. Wait has already
                **  cleared the port bit by the time it returns, so a
                **  queued frame must not depend on that bit surviving. */
                /*  The mask is the whole of tc_SigAlloc above bit 11, as
                **  the original's "move.l TC_SIGALLOC(a0),d0 / and.l
                **  #TOTALSIGNALS,d0" (powerpc.s:4059-4060): with the two
                **  masks kept identical by assignment (below), everything
                **  in it is a bit one side or the other allocated. */
                Signals = IsListEmpty((struct List*)
                                      &myMirror->mt_Port->mp_MsgList)
                            ? Wait((ULONG)thisTask->tc_SigAlloc & 0xfffff000)
                            : (ULONG)(1 << (ULONG)myMirror->mt_Port->mp_SigBit);

                /*
                 * THE "else" IS THE ORIGINAL'S OWN SHAPE -- do not
                 * "fix" it again. FIXES.md item 19, 22 Oct 2026.
                 *
                 * I changed this to forward unconditionally, reasoning
                 * that Wait() returns every pending signal at once so a
                 * signal arriving together with a frame took the break
                 * and its ID_LLPP was never sent. The reasoning about
                 * Wait() is correct; the conclusion was not.
                 *
                 * powerpc.s:4053-4075 (Wait_PPC_common, WARPMODE) does
                 * exactly this: "and.l d5,d0 / bne.w .run" takes the
                 * frame branch when the rendezvous bit is present and
                 * does NOT forward on that pass. The other signals are
                 * not lost there either -- .nosyssig ends with
                 * "not.l d5 / and.l d5,d1 / or.l d1,TC_SIGRECVD(a0)",
                 * keeping them on the 68k task for the next crossing's
                 * CallPPC to carry (:3971-3978). The line below,
                 * "tc_SigRecvd |= (Signals & andTemp)", is our
                 * equivalent of that.
                 *
                 * So forwarding early changes WHEN a signal arrives, not
                 * WHETHER. It was tested on hardware and did not help,
                 * and it is a divergence from the original with nothing
                 * to show for it, so it is reverted.
                 */
                if (Signals & (1 << (ULONG)myMirror->mt_Port->mp_SigBit))
                {
                    break;
                }
                else if (Signals & andTemp)
                {
                    struct MsgFrame* crossFrame = CreateMsgFrame(PowerPCBase);
                    crossFrame->mf_Identifier   = ID_LLPP;
                    crossFrame->mf_Signals      = (Signals & andTemp);
                    crossFrame->mf_Arg[0]       = (ULONG)thisTask;
                    SendMsgFrame(PowerPCBase, crossFrame);
                }
            }
            thisTask->tc_SigRecvd |= (Signals & andTemp);
            while (myFrame = (struct MsgFrame*)GetMsg(myMirror->mt_Port))
            {
                if (myFrame->mf_Identifier == ID_T68K)
                {
                    /*
                     * REMEMBER THE PPC TASK'S ALLOCATION TO WIDEN THE
                     * WAIT -- AND DO NOT ASSIGN IT OVER OURS. FIXES.md
                     * item 19.
                     *
                     * mf_Arg[0] carries the PPC task's tc_SigAlloc inbound
                     * (myRun68K, functionsppc.c:79) and this handler used
                     * to discard it. The wait at the top of this loop is
                     * "tc_SigAlloc & 0xfffff000", so a bit the PPC task
                     * allocated through AllocSignalPPC was never waited on
                     * here: a 68k Signal() of that bit never woke the
                     * mirror and was never forwarded to the PPC task.
                     *
                     * THE FIRST ATTEMPT AT THIS WROTE
                     * "thisTask->tc_SigAlloc = myFrame->mf_Arg[0];",
                     * copying the original's "move.l
                     * XPP_SIGALLOC(a3),TC_SIGALLOC(a0)" (powerpc.s:3240,
                     * :4082). IT BROKE ScummVM OUTRIGHT -- full screen
                     * stopped opening at all -- because it overwrites the
                     * MIRROR'S OWN allocations, including mt_Port's
                     * mp_SigBit, so the mirror stops being woken for
                     * frames.
                     *
                     * The original can afford the assignment because it
                     * allocates THE SAME BIT NUMBER on both sides:
                     * powerpc.s:3198-3211 reads CORE_SIGPPC's bit number
                     * and calls AllocSignal with that number on the 68k
                     * task, so copying the mask preserves the rendezvous
                     * bit. This library uses different numbers on the two
                     * sides -- SIGB_DOS hardcoded for the PPC task's frame
                     * port, an allocated bit for the mirror's -- so the
                     * copy destroys what it needs. That divergence is
                     * recorded in item 19 and this is what makes it
                     * load-bearing rather than cosmetic.
                     *
                     * So only the WAIT is widened, through a local. No
                     * allocation state on either side is touched, and
                     * nothing accumulates: a tc_SigAlloc OR would have
                     * grown monotonically on both sides and started
                     * refusing genuinely free bits in AllocSignal.
                     */
                    /*
                     * ASSIGN, BOTH WAYS, EVERY CROSSING -- the documented
                     * contract: "All signal allocations are kept coherent
                     * on both CPU's" (powerpc.doc:940). The original
                     * assigns the PPC mask over the 68k one here
                     * (powerpc.s:4082) and the 68k mask over the PPC one
                     * on the way back (powerpc.p:14975); Sonnet the same
                     * (powerpc.s:2536, ppcfunctions.p:10334). Neither ORs.
                     * An OR was tried for a day and ratcheted both masks
                     * up to one union; independent masks were tried for
                     * an evening and let the two sides allocate the same
                     * bit number. Assignment propagates frees as well as
                     * allocations.
                     *
                     * OR'd with our own port bit, because this library's
                     * rendezvous bits differ -- SIGB_DOS on the PPC task,
                     * an allocated bit here -- where the original uses
                     * the same number on both sides (powerpc.s:3198-3211)
                     * and so loses nothing by a plain copy. Without this
                     * one bit, a PPC mask received before the first DONE
                     * has carried ours back wipes it, which is what broke
                     * ScummVM outright when "=" was first tried alone.
                     */
                    thisTask->tc_SigAlloc = myFrame->mf_Arg[0]
                                          | (1 << (ULONG)myMirror->mt_Port->mp_SigBit);
                    thisTask->tc_SigRecvd |= myFrame->mf_Signals;

                    myMirror->mt_Depth += 1;        //a RunPPC in here is nested: callCrashed, above
                    Run68KCall(SysBase, &myFrame->mf_PPCArgs);
                    myMirror->mt_Depth -= 1;

                    if (!(myMirror->mt_PPCTask))    //it went during the call: nobody to answer
                    {
                        FreeMsgFrame(PowerPCBase, myFrame);
                        if (myMirror->mt_Crashed)
                        {
                            return (callCrashed(SysBase, myMirror));
                        }
                        continue;                   //its ID_END is on the port
                    }

                    /* not cleared: the copy below overwrites all 192 bytes (G1 D) */
                    struct MsgFrame* doneFrame = CreateMsgFrameNoClear(PowerPCBase);

                    copyLongs(SysBase, (APTR)myFrame, (APTR)doneFrame, sizeof(struct MsgFrame));

                    doneFrame->mf_Identifier = ID_DONE;

                    /*
                     * FETCH AND CLEAR ATOMICALLY -- FIXES.md item 20.
                     *
                     * This was a capture, three unrelated stores, and
                     * then "tc_SigRecvd ^= mf_Signals". exec can preempt
                     * between the capture and the clear, and if the SAME
                     * bit is signalled again in that window the xor
                     * clears it as well: one copy travels in the frame
                     * and the second is gone. Intermittent, needs signal
                     * traffic to hit, and invisible afterwards -- which
                     * is the shape of the fault being chased.
                     *
                     * The xor is also the wrong operator even without
                     * preemption: it SETS any bit of mf_Signals that
                     * tc_SigRecvd has lost in the meantime.
                     *
                     * SetSignal(0, mask) is exec's atomic fetch-and-
                     * clear: it returns the old tc_SigRecvd and clears
                     * the masked bits in one indivisible step.
                     */
                    doneFrame->mf_Signals    = SetSignal(0L, andTemp)
                                                   & andTemp;
                    doneFrame->mf_Arg[0]     = (ULONG)thisTask;
                    doneFrame->mf_Arg[1]     = thisTask->tc_SigAlloc;

                    SendMsgFrame(PowerPCBase, doneFrame);
                    FreeMsgFrame(PowerPCBase, myFrame);
                }
                else if (myFrame->mf_Identifier == ID_FPPC)
                {
                    thisTask->tc_SigRecvd |= myFrame->mf_Signals;

                    /*
                     * THE REGISTERS ONLY, PP_Regs and PP_FRegs. The reply
                     * frame was zeroed and only they were filled in
                     * (supportppc.c, StartTask's ID_FPPC), so the whole
                     * struct handed back PP_Code, PP_Offset, PP_Flags,
                     * PP_Stack and PP_StackSize as 0, and a caller that
                     * reused it jumped the PPC to 0 (REVIEW-LIB.md M2).
                     * 17.13b copies from PP_REGS on (powerpc.s:3906-3911):
                     * THIS MATCHES. The stack copy is freed by myCRunPPC,
                     * which made it; this is also the async callers' path,
                     * which have none.
                     */
                    copyLongs(SysBase, (APTR)(&myFrame->mf_PPCArgs.PP_Regs), (APTR)(&PPStruct->PP_Regs),
                              sizeof(PPStruct->PP_Regs) + sizeof(PPStruct->PP_FRegs));
                    FreeMsgFrame(PowerPCBase, myFrame);
                    return (PPERR_SUCCESS);
                }
                else if (myFrame->mf_Identifier == ID_FAIL)
                {
                    FreeMsgFrame(PowerPCBase, myFrame);
                    return (callCrashed(SysBase, myMirror));
                }
                else if (myFrame->mf_Identifier == ID_END)
                {
                    FreeMsgFrame(PowerPCBase, myFrame);
                    commonRemTask(NULL, 1, SysBase);
                    void (*RemTask_ptr)(struct Task* __asm("a1"), struct ExecBase* __asm("a6")) = OldRemTask;
                    RemTask_ptr(NULL, SysBase);
                    break;
                }
                else
                {
                    FreeMsgFrame(PowerPCBase, myFrame);
                    PrintError(SysBase, "68K mirror task received illegal command packet");
                }
            }
        }

    }
    return (PPERR_WAITERR);                 //M6: this task has no entry at all, so no call is out
}

/********************************************************************************************
*
*	ULONG CPUType = GetCPU(void)
*
*********************************************************************************************/

LIBFUNC68K ULONG myGetCPU(struct PrivatePPCBase* PowerPCBase __asm("a6"))
{
    UWORD cpuType = PowerPCBase->pp_CPUInfo >> 16;

    /* ENV:sonnet/ReportG4asG3 (and the G4-as-G3 test build, which forces
     * the flag): every G4 is a G3. */
    if ((PowerPCBase->pp_PowerPCBase.PPC_Flags & LIB_FLAGPPC_RG3) && PVR_IS_G4(PowerPCBase->pp_CPUInfo))
    {
        return (CPUF_G3);
    }

    switch (cpuType)
    {
        case 0x7000:
        {
            return (CPUF_G3);
        }
        /*
         * C13 (REVIEW-LIB.md): THE OTHER 745x/744x TOO, as GetInfo(GETINFO_CPU) (functionsppc.c) and
         * PVR_IS_G4 (constants.h) take them: 0x8001 (7445/7455), 0x8002 (7447/7457), 0x8003 (7447A)
         * and 0x8004 (7448) were answered 0 here. 17.13b's GetCPU knows 0x8000 alone
         * (powerpc.s:2741-2771): THIS DIVERGES, toward the library's own GetInfo. tests/getcpu.
         */
        case 0x8000:
        case 0x8001:
        case 0x8002:
        case 0x8003:
        case 0x8004:
        {
            return (CPUF_G4);
        }
        /*
         * C9: BOTH e300 CORES ARE A 603e, as GetInfo(GETINFO_CPU) answers
         * for both cards from the device ID (functionsppc.c). 17.13b knew
         * the MPC8343E's alone (powerpc.s:2754); the MPC8314E of the PCIe M1
         * came later and got 0 here. tests/getcpu.
         */
        case ID_MPC834X:                /* the MPC8343E's e300c1: K1, PCI M1 */
        case ID_MPC831X:                /* the MPC8314E's e300c3: PCIe M1 */
        {
            return (CPUF_603E);
        }
    }

    switch (cpuType & 0xfff)
    {
        case 8:
        {
            return (CPUF_G3);
        }
        case 0xc:
        {
            return (CPUF_G4);
        }
    }
    return 0;
}

/********************************************************************************************
*
*	ULONG PPCState = GetPPCState(void)
*
********************************************************************************************/

LIBFUNC68K ULONG myGetPPCState(struct PrivatePPCBase* PowerPCBase __asm("a6"))
{
    struct PPCArgs pa;
    LONG status;
    ULONG result = 0;

	pa.PP_Code      = PowerPCBase;
	pa.PP_Offset    = _LVOSetHardware;
	pa.PP_Flags     = 0;
	pa.PP_Stack     = 0;
	pa.PP_StackSize = 0;
	pa.PP_Regs[0]   = (ULONG) PowerPCBase;
    pa.PP_Regs[1]   = HW_PPCSTATE;

	if (!(status = myRunPPC(PowerPCBase, (APTR)&pa)))
    {
        result = pa.PP_Regs[0];
    }

    return result;
}

/********************************************************************************************
*
*	struct TaskPPC* CreatePPCTask(struct TagItem *TagItems)
*
*********************************************************************************************/


LIBFUNC68K struct TaskPPC* myCreatePPCTask(struct PrivatePPCBase* PowerPCBase __asm("a6"), struct TagItem* TagItems __asm("a0"))
{
    struct PPCArgs pa;

	pa.PP_Code      = PowerPCBase;
	pa.PP_Offset    = _LVOCreateTaskPPC;
	pa.PP_Flags     = 0;
	pa.PP_Stack     = 0;
	pa.PP_StackSize = 0;
	pa.PP_Regs[0]   = (ULONG) PowerPCBase;
    pa.PP_Regs[1]   = (ULONG) TagItems;

	myRunPPC(PowerPCBase, (APTR)&pa);

    return ((struct TaskPPC*)pa.PP_Regs[0]);
}

/********************************************************************************************
*
*	APTR memblock = AllocVec32(ULONG memsize, ULONG attributes)
*
********************************************************************************************/

LIBFUNC68K APTR myAllocVec32(struct PPCBase* PowerPCBase __asm("a6"), ULONG memsize __asm("d0"), ULONG attributes __asm("d1"))
{

    ULONG oldmemblock, memblock;
    struct Task *myTask;
    struct ExecBase *SysBase;

    if (PowerPCBase)
    {
        SysBase = PowerPCBase->PPC_SysLib;
    }
    else
    {
        SysBase = mySysBase;
    }

    attributes &= (MEMF_CLEAR | MEMF_REVERSE);
    attributes |= (MEMF_PUBLIC | MEMF_PPC);
    memsize += 0x38;

    if (memblock = (ULONG)AllocVec(memsize, attributes))
    {
        myTask = SysBase->ThisTask;
        myTask->tc_Flags |= TF_PPC;

        oldmemblock = memblock;
        memblock += 0x27;
        memblock &= -32L;
        *((ULONG*)(memblock - 4)) = oldmemblock;
    }
    return (APTR)memblock;
}

/********************************************************************************************
*
*	void FreeVec32(APTR memblock)
*
********************************************************************************************/

LIBFUNC68K void myFreeVec32(struct PPCBase* PowerPCBase __asm("a6"), APTR memblock __asm("a1"))
{
    ULONG oldmemblock;
    struct ExecBase *SysBase = PowerPCBase->PPC_SysLib;

    if (memblock)
    {
        oldmemblock = *((ULONG*)((ULONG)memblock - 4));
        FreeVec((APTR)oldmemblock);
    }
    return;
}

/********************************************************************************************
*
*	struct Message* AllocXMsg(ULONG bodysize, struct MsgPort* replyport)
*
********************************************************************************************/

LIBFUNC68K struct Message* myAllocXMsg(struct PPCBase* PowerPCBase __asm("a6"),
                            ULONG bodysize __asm("d0"), struct MsgPort* replyport __asm("a0"))
{
    struct Message* myXMsg;

    /*
     * F8 (REVIEW-LIB.md): THE HEADER IS PART OF THE MESSAGE. This added 31 to the
     * body and rounded to 32, so the block and mn_Length were sizeof(struct
     * Message), 20 bytes, short of header plus body: a body of 64 gave 64, where
     * the PPC side's AllocXMsgPPC gives 96 (functionsppc.c:3417). A program that
     * copied or forwarded a message by its mn_Length lost the last 20 bytes.
     * 17.13b adds the header, "add.l #MN_SIZE+31,d0 / and.l #-32,d0"
     * (powerpc.s:4226-4227), and writes that number to mn_Length (:4236); WarpOS
     * adds MN_SIZE (powerpc.s:1119) and the autodoc counts the body from the
     * header: THIS MATCHES 17.13b. Test: tests/xmsgfree.
     */
    bodysize += sizeof(struct Message) + 31;
    bodysize &= -32;

    myXMsg = (struct Message*)AllocVec32(bodysize, MEMF_PUBLIC|MEMF_PPC|MEMF_CLEAR);

    if (myXMsg)
    {
        myXMsg->mn_ReplyPort = replyport;
        myXMsg->mn_Length = bodysize;
        return myXMsg;
    }

    return NULL;
}


/********************************************************************************************
*
*	void FreeXMsg(struct Message* myXMsg) // a0
*
********************************************************************************************/

LIBFUNC68K void myFreeXMsg(struct PPCBase* PowerPCBase __asm("a6"), struct Message* myXMsg __asm("a0"))
{
    /*
     * F6: A PPC XMsg GOES TO THE PPC. AllocXMsgPPC's block is pooled PPC
     * memory with MAGIC_COOKIE at msg-16 (functionsppc.c myAllocVecPPC, the
     * line flushed by myAllocXMsgPPC); FreeVec32 took its size word at msg-4
     * for an AllocVec pointer and corrupted the memory list. Such a block, or
     * one with the type PutXMsgPPC sets (GortInt now keeps it on delivery,
     * support68k.c), is freed by FreeXMsgPPC through RunPPC, as WarpOS
     * (powerpc.s:1151-1154). FreeXMsgPPC frees a 68k block the 68k way, so a
     * stray one still ends right. 17.13b called FreeVec32 only (its
     * powerpc.s:4246-4249).
     */
    if ((myXMsg) && ((((ULONG*)myXMsg)[-4] == MAGIC_COOKIE) || (myXMsg->mn_Node.ln_Type == NT_XMSGPPC)))
    {
        struct PPCArgs pa;
        LONG i;

        for (i = 0; i < (LONG)(sizeof(pa) / 4); i++)
        {
            ((ULONG*)&pa)[i] = 0;
        }
        pa.PP_Code    = (APTR)PowerPCBase;
        pa.PP_Offset  = _LVOFreeXMsgPPC;
        pa.PP_Regs[0] = (ULONG)PowerPCBase;     //r3
        pa.PP_Regs[1] = (ULONG)myXMsg;          //r4
        myRunPPC((struct PrivatePPCBase*)PowerPCBase, &pa);
        return;
    }

    FreeVec32((APTR)myXMsg);
    return;
}

/********************************************************************************************
*
*	void SetCache68K(cacheflags, start, length) // d0,a0,d1
*
********************************************************************************************/

LIBFUNC68K void mySetCache68K(struct PPCBase* PowerPCBase __asm("a6"), ULONG cacheflags __asm("d0"),
                   APTR start __asm("a0"), ULONG length __asm("d1"))
{
    struct ExecBase* SysBase = PowerPCBase->PPC_SysLib;

    switch (cacheflags)
    {
        case CACHE_DCACHEOFF:
        {
            CacheControl(0,CACRF_EnableD);
            break;
        }
        case CACHE_DCACHEON:
        {
            CacheControl(CACRF_EnableD, CACRF_EnableD);
            break;
        }
        case CACHE_ICACHEOFF:
        {
            CacheControl(0, CACRF_EnableI);
            break;
        }
        case CACHE_ICACHEON:
        {
            CacheControl(CACRF_EnableI, CACRF_EnableI);
            break;
        }
        case CACHE_DCACHEFLUSH:
        case CACHE_DCACHEINV:
        {
            if(start && length)
            {
                CacheClearE(start, length, CACRF_ClearD);
            }
            else
            {
                CacheClearU();
            }
            break;

        }
        case CACHE_ICACHEINV:
        {
            if(start && length)
            {
                CacheClearE(start, length, CACRF_ClearI);
            }
            else
            {
                CacheClearU();
            }
            break;
        }
    }
    return;
}



/********************************************************************************************
*
*	void PowerDebugMode(ULONG debuglevel)
*
********************************************************************************************/

LIBFUNC68K void myPowerDebugMode(struct PrivatePPCBase* PowerPCBase __asm("a6"), ULONG debuglevel __asm("d0"))
{
    struct PPCArgs pa;

    if (debuglevel > 3)
    {
        return;
    }

	pa.PP_Code      = PowerPCBase;
	pa.PP_Offset    = _LVOSetHardware;
	pa.PP_Flags     = 0;
	pa.PP_Stack     = 0;
	pa.PP_StackSize = 0;
	pa.PP_Regs[0]   = (ULONG) PowerPCBase;
    pa.PP_Regs[1]   = HW_SETDEBUGMODE;
    pa.PP_Regs[8]   = debuglevel;

	myRunPPC(PowerPCBase, (APTR)&pa);

    return;
}


/********************************************************************************************
*
*	void SPrintF68K(STRPTR Formatstring, APTR values) // a0,a1
*
********************************************************************************************/

#define RawPutChar(MyChar) RawPutCharExec(SysBase, (MyChar))

void PutChProc(UBYTE mychar __asm("d0"), APTR PutChData __asm("a3"))
{
    struct ExecBase* SysBase = (struct ExecBase*)PutChData;
    RawPutChar(mychar);
    return;
}

LIBFUNC68K void mySPrintF68K(struct PPCBase* PowerPCBase __asm("a6"), STRPTR Formatstring __asm("a0"),
                  APTR values __asm("a1"))
{
    struct ExecBase *SysBase = PowerPCBase->PPC_SysLib;

    RawDoFmt(Formatstring, values, &PutChProc, (APTR)SysBase);
    return;
}


/********************************************************************************************
*
*	void PutXMsg(struct MsgPort* MsgPortPPC, struct Message* message)
*
********************************************************************************************/

LIBFUNC68K void myPutXMsg(struct PrivatePPCBase* PowerPCBase __asm("a6"), struct MsgPort* MsgPortPPC __asm("a0"),
               struct Message* message __asm("a1"))
{
    message->mn_Node.ln_Type = NT_XMSG68K;
    struct MsgFrame* myFrame = CreateMsgFrame(PowerPCBase);

    myFrame->mf_Message.mn_Node.ln_Type = NT_MESSAGE;
    myFrame->mf_Message.mn_Length = MSGLEN;
    myFrame->mf_Identifier = ID_XPPC;
    myFrame->mf_Arg[0] = (ULONG)MsgPortPPC;
    myFrame->mf_Arg[1] = (ULONG)message;

    SendMsgFrame(PowerPCBase, myFrame);
    return;
}


/********************************************************************************************
*
*	void CausePPCInterrupt(void)
*
********************************************************************************************/

LIBFUNC68K void myCausePPCInterrupt(struct PrivatePPCBase* PowerPCBase __asm("a6"))
{
    switch (PowerPCBase->pp_DeviceID)
    {
        case DEVICE_HARRIER:
        {
            writememL(PowerPCBase->pp_BridgeMsgs, PMEP_MGIM0, -1);
            break;
        }
        case DEVICE_MPC8343E:
        {
            writememL(PowerPCBase->pp_BridgeConfig, IMMR_IDR, IMMR_IDR_IDR0);
            break;
        }
        case DEVICE_MPC8314E:
        {
            /*
             * E9: THE PCIe M1's CausePPCInterrupt. A count in PPC RAM (kf_Doorbell, a cache
             * line of its own) goes up by one, and then PEX_IMBCR[READY] is set, the interrupt
             * a posted frame raises (PEX_CSMISR[IMB], MPC8315E RM Rev. 2, PDF pages 755-756 and
             * 767-768). The kernel's PCIe arm compares the count with the one it has acted on
             * and runs the EXCF_INTERRUPT handlers when they differ. The mailbox data register
             * is not used: a frame post overwrites it. A count, not a flag, so that no store of
             * the PPC can wipe a doorbell. The write of the count comes before the write of
             * READY, in the order of the posted writes. 17.13b has no PCIe M1 (powerpc.s:4411-4433
             * handles the K1, the Harrier and the MPC107) and WarpOS's CausePPCInterrupt is Phase5's
             * InvokeInterrupt (powerpc.s:1446-1458): NO COUNTERPART.
             */
            struct killFIFO* bellFIFO = (struct killFIFO*)((ULONG)(PowerPCBase->pp_PPCMemBase + FIFO_END));

            bellFIFO->kf_Doorbell = bellFIFO->kf_Doorbell + 1;
            writememL(PowerPCBase->pp_BridgeConfig, IMMR_PEX_IMBCR, swap32(PEX_IMBCR_READY));
            break;
        }
        case DEVICE_MPC107:
        {
            writememL(PowerPCBase->pp_BridgeMsgs, MPC107_IMR0, -1);
            break;
        }
    }
}

