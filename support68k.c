// Copyright (c) 2019-2020, 2024 Dennis van der Boon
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

#include <exec/exec.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <utility/tagitem.h>
#include <dos/dostags.h>
#include <powerpc/powerpc.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/prometheus.h>
#include <dos/doshunks.h>
#include <hardware/custom.h>
#include <hardware/intbits.h>

#include "constants.h"
#include "libstructs.h"
#include "Internals68k.h"

extern APTR OldLoadSeg, OldNewLoadSeg, OldAllocMem, OldAddTask, OldRemTask;
extern APTR OldCreateProc, OldCreateNewProc, OldRunCommand, OldSystemTagList;
extern ULONG a1200Mediator;
extern struct ExecBase* mySysBase;
extern struct PPCBase* myPPCBase;

/* the original final PCs patchAddTask replaced, one per ROM address; a slot, once
 * filled, keeps its address (ROM code is never unloaded). Slot n's routine is
 * SysExitStubs[n], functions68k.s. */
APTR  SysExitPC[SYSEXIT_SLOTS];

/*
 * Q10: SET WHILE GortInt SERVES THE MESSAGE QUEUE. ZenInt, the vertical-blank
 * server of the K1 and the M1s, runs at level 3 and can interrupt GortInt, an
 * INT2 server at level 2; a second GortInt inside the first would serve the
 * frames behind the one in hand first. ZenInt leaves the queue alone while
 * this is set, and a GortInt entered while it is set returns at once. A 68k
 * variable, so that testing it costs GortInt no read across the bus: the
 * library's base is in the card's memory. Zero at load (BSS).
 */
static volatile ULONG gortBusy;

UBYTE powerlib[] = "powerpc.library\0";
UBYTE ppclib[] = "ppc.library\0";
UBYTE ampname[]  = "AmigaAMP\0";
UBYTE testlongs[] = "2005_68K_PPCsk_0sk_1\0\0\0\0";
UBYTE CrashMessage[] =	 
            "Task name: '%s'  Task address: %08lx\n"
			"Exception: %s\n\n"
			"SRR0: %08lx    SRR1:  %08lx     MSR:   %08lx    HID0: %08lx\n"
			"PVR:  %08lx    DAR:   %08lx     DSISR: %08lx    SDR1: %08lx\n"
			"DEC:  %08lx    TBU:   %08lx     TBL:   %08lx    XER:  %08lx\n"
			"CR:   %08lx    FPSCR: %08lx     LR:    %08lx    CTR:  %08lx\n\n"
			"R0-R3:   %08lx %08lx %08lx %08lx   IBAT0: %08lx %08lx\n"
			"R4-R7:   %08lx %08lx %08lx %08lx   IBAT1: %08lx %08lx\n"
			"R8-R11:  %08lx %08lx %08lx %08lx   IBAT2: %08lx %08lx\n"
			"R12-R15: %08lx %08lx %08lx %08lx   IBAT3: %08lx %08lx\n"
			"R16-R19: %08lx %08lx %08lx %08lx   DBAT0: %08lx %08lx\n"
			"R20-R23: %08lx %08lx %08lx %08lx   DBAT1: %08lx %08lx\n"
			"R24-R27: %08lx %08lx %08lx %08lx   DBAT2: %08lx %08lx\n"
			"R28-R31: %08lx %08lx %08lx %08lx   DBAT3: %08lx %08lx\n\n\0";

UBYTE msgPanic[] = "Kernel Panic!\0";

UBYTE excSysReset[]    = "System Reset\0";
UBYTE excMCheck[]      = "Machine Check\0";
UBYTE excDAccess[]     = "Data Storage\0";
UBYTE excIAccess[]     = "Instruction Storage\0";
UBYTE excInterrupt[]   = "External\0";
UBYTE excAlign[]       = "Alignment\0";
UBYTE excProgram[]     = "Program\0";
UBYTE excFPUn[]        = "FPU Unavailable\0";
UBYTE excDecrementer[] = "Decrementer\0";
UBYTE excAltivecUnav[] = "AltiVec Unavailable\0";
UBYTE excSC[]          = "System Call\0";
UBYTE excTrace[]       = "Trace\0";
UBYTE excFPAssist[]    = "Floating Point Assist\0";
UBYTE excPerfMon[]     = "Performance Monitor\0";
UBYTE excIABR[]        = "Instruction Breakpoint\0";
UBYTE excSysMan[]      = "System Management\0";
UBYTE excAVAssist[]    = "AltiVec Assist\0";
UBYTE excTherMan[]     = "Thermal Management\0";
UBYTE excUnsupported[] = "Unsupported\0";

ULONG ExcStrings[24]   = {(ULONG)&excUnsupported, (ULONG)&excUnsupported, (ULONG)&excMCheck,
                          (ULONG)&excDAccess, (ULONG)&excIAccess, (ULONG)&excInterrupt,
                          (ULONG)&excAlign, (ULONG)&excProgram, (ULONG)&excFPUn, (ULONG)&excDecrementer,
                          (ULONG)&excAltivecUnav, (ULONG)&excUnsupported, (ULONG)&excSC,
                          (ULONG)&excTrace, (ULONG)&excFPAssist, (ULONG)&excPerfMon,
                          (ULONG)&excUnsupported, (ULONG)&excUnsupported, (ULONG)&excUnsupported,
                          (ULONG)&excIABR, (ULONG)&excSysMan, (ULONG)&excUnsupported,
                          (ULONG)&excAVAssist, (ULONG)&excTherMan};


UBYTE FRun68K[]                      = "Run68K\0";
UBYTE FWaitFor68K[]                  = "WaitFor68K\0";
UBYTE FAllocVecPPC[]                 = "AllocVecPPC\0";
UBYTE FFreeVecPPC[]                  = "FreeVecPPC\0";
UBYTE FCreateTaskPPC[]               = "CreateTaskPPC\0";
UBYTE FDeleteTaskPPC[]               = "DeleteTaskPPC\0";
UBYTE FFindTaskPPC[]                 = "FindTaskPPC\0";
UBYTE FInitSemaphorePPC[]            = "InitSemaphorePPC\0";
UBYTE FFreeSemaphorePPC[]            = "FreeSemaphorePPC\0";
UBYTE FAddSemaphorePPC[]             = "AddSemaphorePPC\0";
UBYTE FRemSemaphorePPC[]             = "RemSemaphorePPC\0";
UBYTE FObtainSemaphorePPC[]          = "ObtainSemaphorePPC\0";
UBYTE FAttemptSemaphorePPC[]         = "AttemptSemaphorePPC\0";
UBYTE FReleaseSemaphorePPC[]         = "ReleaseSemaphorePPC\0";
UBYTE FFindSemaphorePPC[]            = "FindSemaphorePPC\0";
UBYTE FAllocSignalPPC[]              = "AllocSignalPPC\0";
UBYTE FFreeSignalPPC[]               = "FreeSignalPPC\0";
UBYTE FSetSignalPPC[]                = "SetSignalPPC\0";
UBYTE FSignalPPC[]                   = "SignalPPC\0";
UBYTE FWaitPPC[]                     = "WaitPPC\0";
UBYTE FSetTaskPriPPC[]               = "SetTaskPriPPC\0";
UBYTE FSignal68K[]                   = "Signal68K\0";
UBYTE FSetCache[]                    = "SetCache\0";
UBYTE FSetExcHandler[]               = "SetExcHandler\0";
UBYTE FRemExcHandler[]               = "RemExcHandler\0";
UBYTE FSetHardware[]                 = "SetHardware\0";
UBYTE FModifyFPExc[]                 = "ModifyFPExc\0";
UBYTE FWaitTime[]                    = "WaitTime\0";
UBYTE FChangeStack[]                 = "ChangeStack\0";
UBYTE FChangeMMU[]                   = "ChangeMMU\0";
UBYTE FGetInfo[]                     = "GetInfo\0";
UBYTE FCreateMsgPortPPC[]            = "CreateMsgPortPPC\0";
UBYTE FDeleteMsgPortPPC[]            = "DeleteMsgPortPPC\0";
UBYTE FAddPortPPC[]                  = "AddPortPPC\0";
UBYTE FRemPortPPC[]                  = "RemPortPPC\0";
UBYTE FFindPortPPC[]                 = "FindPortPPC\0";
UBYTE FWaitPortPPC[]                 = "WaitPortPPC\0";
UBYTE FPutMsgPPC[]                   = "PutMsgPPC\0";
UBYTE FGetMsgPPC[]                   = "GetMsgPPC\0";
UBYTE FReplyMsgPPC[]                 = "ReplyMsgPPC\0";
UBYTE FCopyMemPPC[]                  = "CopyMemPPC\0";
UBYTE FAllocXMsgPPC[]                = "AllocXMsgPPC\0";
UBYTE FFreeXMsgPPC[]                 = "FreeXMsgPPC\0";
UBYTE FPutXMsgPPC[]                  = "PutXMsgPPC\0";
UBYTE FGetSysTimePPC[]               = "GetSysTimePPC\0";
UBYTE FSetReplyPortPPC[]             = "SetReplyPortPPC\0";
UBYTE FSnoopTask[]                   = "SnoopTask\0";
UBYTE FEndSnoopTask[]                = "EndSnoopTask\0";
UBYTE FGetHALInfo[]                  = "GetHALInfo\0";
UBYTE FSetScheduling[]               = "SetScheduling\0";
UBYTE FFindTaskByID[]                = "FindTaskByID\0";
UBYTE FSetNiceValue[]                = "SetNiceValue\0";
UBYTE FTrySemaphorePPC[]             = "TrySemaphorePPC\0";
UBYTE FSetExceptPPC[]                = "SetExceptPPC\0";
UBYTE FObtainSemaphoreSharedPPC[]    = "ObtainSemaphoreSharedPPC\0";
UBYTE FAttemptSemaphoreSharedPPC[]   = "AttemptSempahoreSharedPPC\0";
UBYTE FProcurePPC[]                  = "ProcurePPC\0";
UBYTE FVacatePPC[]                   = "VacatePPC\0";
UBYTE FCreatePoolPPC[]               = "CreatePoolPPC\0";
UBYTE FDeletePoolPPC[]               = "DeletePoolPPC\0";
UBYTE FAllocPooledPPC[]              = "AllocPooledPPC\0";
UBYTE FFreePooledPPC[]               = "FreePooledPPC\0";
UBYTE FRawDoFmtPPC[]                 = "RawDoFmtPPC\0";
UBYTE FPutPublicMsgPPC[]             = "PutPublicMsgPPC\0";
UBYTE FAddUniquePortPPC[]            = "AddUniquePortPPC\0";
UBYTE FAddUniqueSemaphorePPC[]       = "AddUniqueSemaphorePPC\0";

UBYTE FAllocatePPC[]                 = "AllocatePPC\0";
UBYTE FDeallocatePPC[]               = "DeallocatePPC\0";

#if 0
UBYTE FSPrintF[]                     = "SPrintF\0";
UBYTE FInsertPPC[]                   = "InsertPPC\0";
UBYTE FAddHeadPPC[]                  = "AddHeadPPC\0";
UBYTE FAddTailPPC[]                  = "AddtailPPC\0";
UBYTE FRemovePPC[]                   = "RemovePPC\0";
UBYTE FRemHeadPPC[]                  = "RemHeadPPC\0";
UBYTE FRemTailPPC[]                  = "RemTailPPC\0";
UBYTE FEnqueuePPC[]                  = "EnqueuePPC\0";
UBYTE FFindNamePPC[]                 = "FindNamePPC\0";
UBYTE FFindTagItemPPC[]              = "FindTagItemPPC\0";
UBYTE FGetTagDataPPC[]               = "GetTagItemPPC\0";
UBYTE FNextTagItemPPC[]              = "NextTagItemPPC\0";
UBYTE FSuper[]                       = "Super\0";
UBYTE FUser[]                        = "User\0";
UBYTE FLockTaskList[]                = "LockTaskList\0";
UBYTE FUnLockTaskList[]              = "UnlockTaskList\0";
UBYTE FSetExcMMU[]                   = "SetExcMMU\0";
UBYTE FClearExcMMU[]                 = "ClearExcMMU\0";
UBYTE FFreeAllMem[]                  = "FreeAllMem\0";
UBYTE FAddTimePPC[]                  = "AddTimePPC\0";
UBYTE FSubTimePPC[]                  = "SubTimePPC\0";
UBYTE FCmpTimePPC[]                  = "CmpTimePPC\0";
UBYTE FNewListPPC[]                  = "NewListPPC\0";
UBYTE FCauseInterrupt[]              = "CauseInterrupt\0";
UBYTE FAllocPrivateMem[]             = "AllocPrivateMem\0";
UBYTE FFreePrivateMem[]              = "FreePrivateMem\0";
UBYTE FResetPPC[]                    = "ResetPPC\0";
UBYTE FIsExceptionMode[]             = "IsExceptionMode\0";
UBYTE FRun68KLowLevel[]              = "Run68KLowLevel\0";
#endif

ULONG FuncStrings[68]   = {(ULONG)&FRun68K, (ULONG)&FWaitFor68K, (ULONG)&FAllocVecPPC,
                          (ULONG)&FFreeVecPPC, (ULONG)&FCreateTaskPPC, (ULONG)&FDeleteTaskPPC,
                          (ULONG)&FFindTaskPPC, (ULONG)&FInitSemaphorePPC, (ULONG)&FFreeSemaphorePPC,
                          (ULONG)&FAddSemaphorePPC, (ULONG)&FRemSemaphorePPC, (ULONG)&FObtainSemaphorePPC,
                          (ULONG)&FAttemptSemaphorePPC, (ULONG)&FReleaseSemaphorePPC, (ULONG)&FFindSemaphorePPC,
                          (ULONG)&FAllocSignalPPC, (ULONG)&FFreeSignalPPC, (ULONG)&FSetSignalPPC,
                          (ULONG)&FSignalPPC, (ULONG)&FWaitPPC, (ULONG)&FSetTaskPriPPC,
                          (ULONG)&FSignal68K, (ULONG)&FSetCache, (ULONG)&FSetExcHandler,
                          (ULONG)&FRemExcHandler, (ULONG)&FSetHardware, (ULONG)&FModifyFPExc,
                          (ULONG)&FWaitTime, (ULONG)&FChangeStack, (ULONG)&FChangeMMU,
                          (ULONG)&FGetInfo, (ULONG)&FCreateMsgPortPPC, (ULONG)&FDeleteMsgPortPPC,
                          (ULONG)&FAddPortPPC, (ULONG)&FRemPortPPC, (ULONG)&FFindPortPPC,
                          (ULONG)&FWaitPortPPC, (ULONG)&FPutMsgPPC, (ULONG)&FGetMsgPPC,
                          (ULONG)&FReplyMsgPPC, (ULONG)&FCopyMemPPC, (ULONG)&FAllocXMsgPPC,
                          (ULONG)&FFreeXMsgPPC, (ULONG)&FPutXMsgPPC, (ULONG)&FGetSysTimePPC,
                          (ULONG)&FSetReplyPortPPC, (ULONG)&FSnoopTask, (ULONG)&FEndSnoopTask,
                          (ULONG)&FGetHALInfo, (ULONG)&FSetScheduling, (ULONG)&FFindTaskByID,
                          (ULONG)&FSetNiceValue, (ULONG)&FTrySemaphorePPC, (ULONG)&FSetExceptPPC,
                          (ULONG)&FObtainSemaphoreSharedPPC, (ULONG)&FAttemptSemaphoreSharedPPC, (ULONG)&FProcurePPC,
                          (ULONG)&FVacatePPC, (ULONG)&FCreatePoolPPC, (ULONG)&FDeletePoolPPC,
                          (ULONG)&FAllocPooledPPC, (ULONG)&FFreePooledPPC, (ULONG)&FRawDoFmtPPC,
                          (ULONG)&FPutPublicMsgPPC, (ULONG)&FAddUniquePortPPC, (ULONG)&FAddUniqueSemaphorePPC,
                          (ULONG)&FAllocatePPC,(ULONG)FDeallocatePPC};

#ifdef DEBUG

ULONG dsi_Count = 0;

struct dsiInfo
{
    ULONG dsi_Lower;
    ULONG dsi_Upper;
    ULONG dsi_Total;
};

struct dsiInfo di[10];


ULONG countDSI(ULONG dsi_Address __asm("d0"))
{
    ULONG init = 0;
    ULONG result = 1;
    struct PPCBase* PowerPCBase = myPPCBase;

    if (!(dsi_Count))
    {
        struct ExecBase* SysBase = mySysBase;
        struct MemHeader* currMem = (struct MemHeader*)SysBase->MemList.lh_Head;
        struct MemHeader* nextMem;

        while (nextMem = (struct MemHeader*)currMem->mh_Node.ln_Succ)
        {
            di[init].dsi_Lower = (ULONG)(currMem->mh_Lower);
            di[init].dsi_Upper = (ULONG)(currMem->mh_Upper);
            di[init].dsi_Total = 0;

            if (init++ == 9)
            {
                break;
            }
            currMem = nextMem;
        }

        while (init < 10)
        {
            di[init].dsi_Lower = 0;
            di[init].dsi_Upper = 0;
            di[init].dsi_Total = 0;
            init++;
        }
    }

    init = 0;

    while (di[init].dsi_Lower)
    {
        if ((di[init].dsi_Lower <= dsi_Address) && (di[init].dsi_Upper >= dsi_Address))
        {
            di[init].dsi_Total += 1;
            break;
        }
        init++;
    }

    if (!(di[init].dsi_Lower))
    {
        if (dsi_Address != 4)
        {
            di[9].dsi_Total += 1;
            result = 0;
            mySPrintF68K((struct PPCBase*)PowerPCBase, "Detected DSI hit outside of memory bounds at %08lx\n\0", (APTR)&dsi_Address);
        }
    }

    dsi_Count += 1;

    if (!(dsi_Count & 0x3ff))
    {
        mySPrintF68K((struct PPCBase*)PowerPCBase, "Overview of previous 1024 DSI hits\n\0",0);

        init = 0;
        while (di[init].dsi_Lower)
        {
             mySPrintF68K((struct PPCBase*)PowerPCBase, "DSI Count %08lx - %08lx: %ld\n\0", (APTR)&di[init]);
             init += 1;
        }

        if (di[9].dsi_Total)
        {
             mySPrintF68K((struct PPCBase*)PowerPCBase, "DSI Count unknown: %ld\n\0", (APTR)&di[9].dsi_Total);
        }

        mySPrintF68K((struct PPCBase*)PowerPCBase, "End of report\n\0",0);

        dsi_Count = 0;
    }
    return result;
}

#endif


/********************************************************************************************
*
*	Task patch functions. To remove PPC tasks and free memory when the 68K part is ended
*
*********************************************************************************************/

/*
 * M7 (REVIEW-LIB.md): THE MIRROR LIST IS WALKED UNDER FORBID. RunPPC, WaitForPPC
 * and commonRemTask followed pp_MirrorList from its head without a lock, while an
 * exiting process took its own entry off under Disable and freed it after the
 * Enable (DeleteMsgPort, FreeVec). A walker that exec had switched out standing
 * on that entry resumed on freed memory. The entry is an AllocVec block, which
 * keeps a size longword in front of it, so FreeMem wrote the chunk size, 32, over
 * mln_Succ: the walker took the low-memory vector area for the next node and
 * followed code words as pointers (a bus error or a Guru on most machines); with
 * the chunk reused it read 0 and the walk ended early, and RunPPC then made a
 * second entry and a second PPC task for its caller, and WaitForPPC answered
 * PPERR_WAITERR with a call still out. A reader under Forbid cannot be switched
 * out while it holds a pointer into the list, and a remover's Forbid section
 * cannot overlap a reader's, so the free after the Permit meets no reader.
 *
 * 17.13b walks without a lock in three places (powerpc.s:3592-3603 RunPPC,
 * :3822-3832 WaitForPPC, :3121-3128 the RemTask exit code), removes under
 * Disable (:3135-3140) and frees after the Enable (:3142-3146); WarpOS walks its
 * Core list between Forbid and Permit (FindCoreEntry, powerpc.s:3673-3695) and
 * removes under Forbid (:5046-5049): THIS DIVERGES from 17.13b and MATCHES
 * WarpOS. The entry returned is the caller's own, which only the caller's exit
 * frees, so the caller uses it outside the Forbid. Test: tests/mirrorrace.
 */
struct MirrorTask* FindMirror(struct PrivatePPCBase* PowerPCBase, struct Task* task)
{
    struct ExecBase* SysBase = PowerPCBase->pp_PowerPCBase.PPC_SysLib;
    struct MirrorTask* found = NULL;
    struct MirrorTask* currMir;
    struct MirrorTask* nxtMir;

    Forbid();

    currMir = (struct MirrorTask*)PowerPCBase->pp_MirrorList.mlh_Head;

    while (nxtMir = (struct MirrorTask*)currMir->mt_Node.mln_Succ)
    {
        if (currMir->mt_Task == task)
        {
            found = currMir;
            break;
        }
        currMir = nxtMir;
    }

    Permit();

    return found;
}

void commonRemTask(struct Task* myTask __asm("a1"), ULONG flag __asm("d0"), struct ExecBase* SysBase __asm("a6"))
{
    if (!(myTask))
    {
        myTask = SysBase->ThisTask;
    }

    if (myTask->tc_Node.ln_Type == NT_PROCESS)
    {
        struct PrivatePPCBase* PowerPCBase = (struct PrivatePPCBase*)myPPCBase;
        struct MirrorTask* currMir;
        struct MirrorTask* nxtMir;
        struct MirrorTask* found = NULL;

        /*
         * M7: THE ENTRY IS FOUND AND TAKEN OFF IN ONE FORBID SECTION, and what
         * needs the 68k's time comes after it -- the END frame (CreateMsgFrame
         * can wait for the PPC to free a frame, Q4), DeleteMsgPort and FreeVec. A
         * second remover of the same task (the owner exiting while another
         * process kills it) finds nothing, where it used to find the entry still
         * listed while this one was waiting for a frame, and freed it twice.
         * 17.13b sends the END frame first and removes after it (powerpc.s:3130-3140);
         * the entry is off the list before the PPC task is told now.
         */
        Forbid();

        currMir = (struct MirrorTask*)PowerPCBase->pp_MirrorList.mlh_Head;

        while (nxtMir = (struct MirrorTask*)currMir->mt_Node.mln_Succ)
        {
            if (currMir->mt_Task == myTask)
            {
                Remove((struct Node*)currMir);
                found = currMir;
                break;
            }
            currMir = nxtMir;
        }

        Permit();

        if (found)
        {
            /*
             * ONLY A PPC TASK THAT EXISTS IS ENDED -- M3 (REVIEW-LIB.md).
             * HandleMsgs (kernel.c) routes ID_END through mf_PPCTask: NULL
             * was dereferenced there. RunPPC fills mt_PPCTask in as it sends
             * the first call, and GortInt clears it when the PPC task has
             * crashed or ended by itself: no frame then goes to a task that
             * Kryten has freed. NO COUNTERPART in WarpOS, whose entry
             * always holds its PPC process (CreatePPCProc runs before
             * CreateCoreEntry, powerpc.s:3754-3755, :3816) and whose RemTask
             * patch signals it (:5039-5041).
             */
            if ((!(flag)) && (found->mt_PPCTask))
            {
                struct MsgFrame* myFrame = CreateMsgFrame(PowerPCBase);
                myFrame->mf_Identifier = ID_END;
                myFrame->mf_PPCTask = found->mt_PPCTask;
                SendMsgFrame(PowerPCBase, myFrame);
            }
            /*
             * THE PORT IS myTask's (after a patch by Michal Schulz, 25 Dec 2026).
             * DeleteMsgPort frees mp_SigBit in the task that calls it. In a
             * RemTask of another task that is the remover, which lost a bit of its
             * own with that number. Signal -1 is harmless to free (exec autodoc,
             * FreeSignal), and the port's bit goes with its task.
             *
             * FRAMES STILL ON IT GO BACK to the frame pool; deleted with the port
             * they were lost to it. The entry is off the list, so GortInt adds no
             * more (MirrorOfFrame). 17.13b does neither (powerpc.s:3142-3143), and
             * WarpOS frees the bit in the remover too (powerpc.s:5043-5045): THIS
             * DIVERGES from both. Test: tests/mirrorend.
             */
            struct MsgFrame* oldFrame;

            while (oldFrame = (struct MsgFrame*)GetMsg(found->mt_Port))
            {
                FreeMsgFrame(PowerPCBase, oldFrame);
            }
            if (myTask != SysBase->ThisTask)
            {
                found->mt_Port->mp_SigBit = -1;
            }
            DeleteMsgPort(found->mt_Port);
            FreeVec(found);
        }
    }
    return;
}

/********************************************************************************************/

/*
 * P2 (REVIEW-LIB.md, 10 Nov 2026): THE CLEANUP OF SysExitCode.
 *
 * patchAddTask gives every process whose own final PC lies in the Kickstart
 * ROM ($F80000-$FFFFFF) one of the routines SysExitStubs, in functions68k.s, so
 * that the process's PPC mirror is removed before the original runs. dos's exit
 * routine takes the process's return code in d0 and expects the stack as the
 * process's last rts left it. This used to be one C function: it set d0 to 0
 * for commonRemTask, which left d0 as it liked (still 0, unless a mirror was
 * freed), and entered the original with jsr, which put a return address and
 * three saved registers (16 bytes) on the stack. Now each routine saves d0-a6,
 * calls this routine, restores d0-a6 and enters the original by push and rts,
 * as 17.13b's ExitCode2 does (powerpc.s:3106-3111). WarpOS has no counterpart:
 * its AddTask patch only supplies a termination routine for a NULL final PC
 * (powerpc.s:4996-5012). tests/patches68k.c.
 */
PATCH68K void SysExitHelper(void)
{
    struct ExecBase* SysBase = myPPCBase->PPC_SysLib;

    commonRemTask(SysBase->ThisTask, 0, SysBase);

    return;
}

/********************************************************************************************/

PATCH68K void patchRemTask(struct Task* myTask __asm("a1"), struct ExecBase* SysBase __asm("a6"))
{
    void (*RemTask_ptr)(struct Task* __asm("a1"), struct ExecBase* __asm("a6")) = OldRemTask;

    commonRemTask (myTask, 0, SysBase);

    RemTask_ptr(myTask, SysBase);

    return;
}

/********************************************************************************************/

/*
 * THE FINAL PC OF A PROCESS THAT BROUGHT NONE (Michal Schulz, 25 Dec 2026). Such a process
 * got patchRemTask, the SetFunction replacement, which takes a1 = task and a6 = SysBase. As
 * a final PC it is reached by the process's last rts, with whatever the program left in both:
 * another task was removed, or a call went through a base that is not exec's. No register is
 * valid here: SysBase comes from address 4 and the task is the running one. 17.13b's ExitCode
 * passes a1 and a6 on as they are (powerpc.s:3099-3104, :3168): THIS DIVERGES; WarpOS's
 * TaskTermination does this (powerpc.s:5009-5012): THIS MATCHES. tests/patches68k.c, P2.6.
 */
PATCH68K void DefaultExitCode(void)
{
    struct ExecBase* SysBase = *((struct ExecBase**)4);

    patchRemTask(NULL, SysBase);

    return;
}

/********************************************************************************************/

/*
 * SysExit (13 Dec 2026, the user: "Fix it for 17.17 with the ROM check"). Two
 * faults of 17.13b's AddTask patch (StartCode, powerpc.s:3156-3171), carried
 * over until now:
 *
 *  - it took a zero high byte for ROM, but that is every address below 16 MB:
 *    chip RAM, Zorro II memory and $C00000 memory too, so a routine of a
 *    program's own there was caught as well. Now only $F80000-$FFFFFF, the
 *    Kickstart ROM. An address outside it keeps its own final PC, as before
 *    for 16 MB and up;
 *  - it kept the original in one variable (RemSysTask, powerpc.s:4548), which
 *    every caught AddTask overwrote: a process ended in the final PC of the
 *    last process added, whatever its own was, and in freed memory if that
 *    one's program was gone. Now each different ROM address gets a slot and its
 *    own routine (SysExitStubs[n] enters SysExitPC[n]); a slot is filled once,
 *    under Forbid, and never changes. If all SYSEXIT_SLOTS hold other
 *    addresses, the process keeps its own final PC.
 *
 * 17.13b: DIVERGES (both). tests/patches68k.c, P2.4 and P2.5.
 */
#define ROM_START       0x00F80000UL
#define ROM_END         0x00FFFFFFUL

PATCH68K APTR patchAddTask(struct Task* myTask __asm("a1"), APTR initialPC __asm("a2"),
                  APTR finalPC __asm("a3"), struct ExecBase* SysBase __asm("a6"))
{
    APTR (*AddTask_ptr)(struct Task* __asm("a1"), APTR __asm("a2"),
    APTR __asm("a3"), struct ExecBase* __asm("a6")) = OldAddTask;

    if (myTask->tc_Node.ln_Type == NT_PROCESS)
    {
        if (!(finalPC))
        {
            finalPC = (APTR)&DefaultExitCode;
        }
        else if (((ULONG)finalPC >= ROM_START) && ((ULONG)finalPC <= ROM_END))
        {
            ULONG slot;

            Forbid();
            for (slot = 0; slot < SYSEXIT_SLOTS; slot++)
            {
                if ((!(SysExitPC[slot])) || (SysExitPC[slot] == finalPC))
                {
                    SysExitPC[slot] = finalPC;
                    break;
                }
            }
            Permit();

            if (slot < SYSEXIT_SLOTS)
            {
                finalPC = SysExitStubs[slot];
            }
        }
    }

    /*
     * A process that a PPC program starts on an A1200 TX is a PPC process too,
     * but its structure is in Amiga memory (below), so patchAllocMem cannot tell
     * from its address. Both flags are set only inside CreateProc or CreateNewProc.
     */
    if ((SysBase->ThisTask->tc_Flags & (TF_WARN | TF_PPC)) == (TF_WARN | TF_PPC))
    {
        APTR added;

        Forbid();
        if (added = (*AddTask_ptr)(myTask, initialPC, finalPC, SysBase))
        {
            myTask->tc_Flags |= TF_PPC;         //before it runs for the first time
        }
        Permit();

        return added;
    }

    return ((*AddTask_ptr)(myTask, initialPC, finalPC, SysBase));
}

/********************************************************************************************
*
*	A1200 TX: stacks, task structures and Read() buffers in Amiga memory
*
*********************************************************************************************/

/*
 * ONLY ON AN A1200 WITH A MEDIATOR TX (a1200Mediator, libinit.c). The 68k sees PCI
 * memory there through windows that mmu.library moves when an access misses, so
 * what the 68k uses all the time belongs in Amiga memory (the user, 24 Dec 2026:
 * "68k was kept outside of ppc memor as much as possible as that is what is
 * moving the window").
 *
 * 17.13b patches the same four functions there (powerpc.s:3174-3225; on for every
 * A1200, :1778-1783). DIVERGES in these points (the user: "if you can do better
 * patches, be my guest"):
 *
 *  - the flags are put back as they were. 17.13b clears TB_WARN, also when the
 *    call was made inside another one, and RunCommand's caller loses TB_PPC for
 *    good: what a PPC program allocates after it has run a command is then in
 *    Amiga memory, which the PPC cannot reach;
 *  - the new process gets TF_PPC in patchAddTask, before it runs. 17.13b sets it
 *    after the call and on its result (ReturnPatch2, :3213-3224), which is a
 *    message port for CreateProc and can be 0 for both.
 *
 * A process started by SystemTagList does not get TF_PPC: MATCHES (ReturnPatch,
 * :3205-3211). WarpOS has no such patches. tests/a1200tx.c.
 */

/*
 * Sets the flags of mask in the running task to those in flags; returns what they
 * were. Under Disable: exec's own flags are in the same byte, and an interrupt
 * may set one between the read and the write.
 */
static UBYTE swapTaskFlags(struct ExecBase* SysBase, UBYTE mask, UBYTE flags)
{
    struct Task* myTask = SysBase->ThisTask;
    UBYTE oldFlags;

    Disable();
    oldFlags = myTask->tc_Flags;
    myTask->tc_Flags = (UBYTE)((oldFlags & ~mask) | flags);
    Enable();

    return (UBYTE)(oldFlags & mask);
}

PATCH68K struct MsgPort* patchCreateProc(STRPTR name __asm("d1"), LONG pri __asm("d2"), BPTR segList __asm("d3"),
                  LONG stackSize __asm("d4"), struct DosLibrary* DOSBase __asm("a6"))
{
    struct MsgPort* (*CreateProc_ptr)(STRPTR __asm("d1"), LONG __asm("d2"), BPTR __asm("d3"),
                  LONG __asm("d4"), struct DosLibrary* __asm("a6")) = OldCreateProc;

    struct MsgPort* newPort;
    UBYTE oldFlags = swapTaskFlags(mySysBase, TF_WARN, TF_WARN);

    newPort = (*CreateProc_ptr)(name, pri, segList, stackSize, DOSBase);

    swapTaskFlags(mySysBase, TF_WARN, oldFlags);

    return newPort;
}

PATCH68K struct Process* patchCreateNewProc(struct TagItem* tags __asm("d1"), struct DosLibrary* DOSBase __asm("a6"))
{
    struct Process* (*CreateNewProc_ptr)(struct TagItem* __asm("d1"), struct DosLibrary* __asm("a6")) = OldCreateNewProc;

    struct Process* newProcess;
    UBYTE oldFlags = swapTaskFlags(mySysBase, TF_WARN, TF_WARN);

    newProcess = (*CreateNewProc_ptr)(tags, DOSBase);

    swapTaskFlags(mySysBase, TF_WARN, oldFlags);

    return newProcess;
}

/*
 * The command runs on this process, so TF_WARN would hold for all it allocates.
 * TF_PPC is off instead: the stack that RunCommand makes is in Amiga memory, and
 * the command gets TF_PPC when it opens this library.
 */
PATCH68K LONG patchRunCommand(BPTR seg __asm("d1"), LONG stackSize __asm("d2"), STRPTR params __asm("d3"),
                  LONG paramLen __asm("d4"), struct DosLibrary* DOSBase __asm("a6"))
{
    LONG (*RunCommand_ptr)(BPTR __asm("d1"), LONG __asm("d2"), STRPTR __asm("d3"),
                  LONG __asm("d4"), struct DosLibrary* __asm("a6")) = OldRunCommand;

    LONG result;
    UBYTE oldFlags = swapTaskFlags(mySysBase, TF_PPC, 0);

    result = (*RunCommand_ptr)(seg, stackSize, params, paramLen, DOSBase);

    swapTaskFlags(mySysBase, TF_PPC, oldFlags);

    return result;
}

/* a Shell and its commands: no TF_PPC for the new process, see above */
PATCH68K LONG patchSystemTagList(STRPTR command __asm("d1"), struct TagItem* tags __asm("d2"),
                  struct DosLibrary* DOSBase __asm("a6"))
{
    LONG (*SystemTagList_ptr)(STRPTR __asm("d1"), struct TagItem* __asm("d2"), struct DosLibrary* __asm("a6")) = OldSystemTagList;

    LONG result;
    UBYTE oldFlags = swapTaskFlags(mySysBase, TF_WARN | TF_PPC, TF_WARN);

    result = (*SystemTagList_ptr)(command, tags, DOSBase);

    swapTaskFlags(mySysBase, TF_WARN | TF_PPC, oldFlags);

    return result;
}

/*
 * RunPPC's COPIES between the caller's PPCArgs and a message frame, and from one
 * frame to another: `size` bytes, a multiple of 4. A frame is in PPC memory and the
 * PPCArgs can be. On an A1200 TX the 68k reaches that through windows that
 * openpci.library moves when an access misses, and an instruction that reads and
 * writes memory needs its source and its destination in reach at once. So there every
 * longword goes through a register (MyCopy, functions68k.s) and an access needs one
 * place at a time.
 *
 * On an A1200 TX this MATCHES 17.13b, which copies like that on every machine
 * (powerpc.s:3795-3797, :3909-3911, :4087). Everywhere else it is exec's
 * CopyMemQuick, as in 17.15. A precaution: no fault was seen from it.
 */
void copyLongs(struct ExecBase* SysBase, APTR source, APTR destination, ULONG size)
{
    if (a1200Mediator)
    {
        MyCopy(source, destination, (size / 4) - 1);
    }
    else
    {
        CopyMemQuick(source, destination, size);
    }
}

/*
 * EVERY 68k CALL THE PPC MAKES WITH Run68K comes through here. On an A1200 TX a
 * dos.library Read() into PPC memory and a Write() from it go by way of a buffer in
 * Amiga memory: the disk's driver uses that, and the 68k copies.
 *
 * 17.13b does this for Read() (powerpc.s:3991-4024, :4053-4064). DIVERGES: it buffers
 * a call at offset -42 of any library, keeps the one buffer of all tasks in a global,
 * does not test the allocation, copies the full size after a short read, and
 * leaves the buffer's address in the d2 the PPC gets back; Write() it leaves as it
 * is. Without Amiga memory for the buffer the call goes straight to PPC memory, as
 * on every other machine.
 */
void Run68KCall(struct ExecBase* SysBase, struct PPCArgs* args)
{
    LONG offset = args->PP_Offset;

    if ((a1200Mediator) && (args->PP_Code == (APTR)myPPCBase->PPC_DosLib) && ((offset == _LVORead) || (offset == _LVOWrite)))
    {
        ULONG place = args->PP_Regs[2];         //d2
        LONG  size  = (LONG)args->PP_Regs[3];   //d3

        if ((size > 0) && (TypeOfMem((APTR)place) & MEMF_PPC))
        {
            UBYTE oldFlags = swapTaskFlags(SysBase, TF_WARN, TF_WARN);
            APTR  buffer   = AllocVec(size, MEMF_PUBLIC);

            swapTaskFlags(SysBase, TF_WARN, oldFlags);

            if ((buffer) && (!(TypeOfMem(buffer) & MEMF_PPC)))
            {
                LONG done;

                if (offset == _LVOWrite)
                {
                    CopyMem((APTR)place, buffer, size);
                }
                args->PP_Regs[2] = (ULONG)buffer;
                Run68KCode(SysBase, args);
                args->PP_Regs[2] = place;

                done = (LONG)args->PP_Regs[0];
                if ((offset == _LVORead) && (done > 0) && (done <= size))
                {
                    CopyMem(buffer, (APTR)place, done);
                }
                FreeVec(buffer);

                return;
            }
            FreeVec(buffer);                    //in PPC memory after all, or none (0 is allowed)
        }
    }

    Run68KCode(SysBase, args);
}

/********************************************************************************************
*
*	Allocate memory patch to load PPC (related) code to PPC memory
*
*********************************************************************************************/

/*
 * P1 (REVIEW-LIB.md, 10 Nov 2026): this is 17.13b's NewAlloc again
 * (powerpc.s:3251-3340), with its TB_WARN test for the A1200 (:3265-3266) since
 * 24 Dec 2026; only an A1200 TX ever sets that flag (TF_WARN, above). The port to
 * C had lost four things:
 *
 *  - the filter let every request through that had FAST in it, whatever else it
 *    asked for (powerpc.s:3252-3260, "If FAST requested, redirect"); here a
 *    request without PUBLIC returned at once, so a task that asked for
 *    MEMF_FAST alone never got PPC memory;
 *  - a task with no name made the walk read at 0xFFFFFFFB (a NULL pointer, then
 *    -5); 17.13b exits there (powerpc.s:3288-3289). Here a task with no name
 *    skips the name tests and keeps the tagging test at the end, as a CLI
 *    process with no command name always did;
 *  - the walk stopped ON the NUL, so the four bytes compared were the ones
 *    before the last character, for every task that is not a CLI process;
 *    17.13b steps past the NUL and reads at -5, the last four
 *    (powerpc.s:3292-3294). A name under four characters is not compared
 *    (17.13b would read before the string);
 *  - the AmigaAMP routine, for a name ending in "aAMP" (powerpc.s:3232-3249 and
 *    :3297-3298).
 *
 * WarpOS has no AllocMem patch. tests/patches68k.c.
 */
PATCH68K APTR patchAllocMem(ULONG byteSize __asm("d0"), ULONG attributes __asm("d1"),
                   struct ExecBase* SysBase __asm("a6"))
{
    APTR (*AllocMem_ptr)(ULONG __asm("d0"), ULONG __asm("d1"), struct ExecBase* __asm("a6")) = OldAllocMem;

    USHORT testAttr = (USHORT)attributes;

    if (testAttr && !(testAttr & MEMF_FAST))
    {
        if ( (testAttr & MEMF_CHIP) || !(testAttr & MEMF_PUBLIC))
        {
            return ((*AllocMem_ptr)(byteSize, attributes, SysBase));
        }
    }

    struct Task* myTask = SysBase->ThisTask;

    if (myTask->tc_Flags & TF_WARN)             //a stack, a task structure or a Read()/Write() buffer on an A1200 TX
    {
        return ((*AllocMem_ptr)(byteSize, attributes, SysBase));
    }

    char * myName = NULL;
    ULONG nameLen = 0;

    ULONG highTaskByte = (ULONG)(myTask) & 0xf0000000;

    if (highTaskByte)
    {
        highTaskByte &= 0xe0000000;
        struct PrivatePPCBase *privBase = (struct PrivatePPCBase*) myPPCBase;
        ULONG highBaseByte = (ULONG)(privBase->pp_PPCMemBase) & 0xe0000000;
        if (!(highTaskByte ^= highBaseByte))
        {
            myTask->tc_Flags |= TF_PPC;
        }
    }

    struct Process* myProcess = (struct Process*)myTask;

    if ((myTask->tc_Node.ln_Type != NT_PROCESS) || ((myTask->tc_Node.ln_Type == NT_PROCESS) && ((myProcess->pr_CLI == NULL))))
    {
        char* nameStart = myTask->tc_Node.ln_Name;

        if (nameStart)
        {
            char* nameEnd = nameStart;

            while (nameEnd[0] != 0)
            {
                nameEnd ++;
            }
            nameLen = nameEnd - nameStart;

            if (nameLen >= 4)
            {
                myName = nameEnd - 4;
            }
        }
    }
    else
    {
        struct CommandLineInterface* myCLI;

        if (myCLI = (struct CommandLineInterface *)((ULONG)(myProcess->pr_CLI << 2)))
        {
            if (myName = (char *)(ULONG)(myCLI->cli_CommandName << 2))
            {
                UBYTE offset = myName[0] - 3;
                nameLen = (UBYTE)myName[0];
                if (!(offset & 0x80))
                {
                    myName += offset;
                }
            }
        }
    }

    ULONG testValue;
    ULONG longnum = 0;

    if (myName)
    {
        ULONG lastFour = *((ULONG*)myName);

        while (testValue = *((ULONG*)testlongs + longnum))
        {
            if (testValue == lastFour)
            {
                attributes |= MEMF_PPC;
                return ((*AllocMem_ptr)(byteSize, attributes, SysBase));
            }
        longnum += 1;
        }

        if (lastFour == 0x61414D50)                 //"aAMP", AmigaAMP (powerpc.s:3232-3249, :3297-3298)
        {
            if (!(myTask->tc_Flags & TF_PPC))       //a task tagged by this library goes to PPC memory
            {
                if ((byteSize != 0xC094) && (byteSize != 0x904) && (byteSize != 0x4D4))     //the sizes of AmigaAMP v3's buffers
                {
                    if (((LONG)byteSize < 0x4000) || ((byteSize & 0xFF) != 0x54))           //AmigaAMP v2's lazy patch: 0x4000 or more, ending in 0x54
                    {
                        return ((*AllocMem_ptr)(byteSize, attributes, SysBase));
                    }
                }
            }
            attributes |= MEMF_PPC;
            return ((*AllocMem_ptr)(byteSize, attributes, SysBase));
        }

        if ((lastFour == 0x70656564) || ((lastFour == 0x2e657865) && (nameLen >= 8) && (*((ULONG*)myName - 1) == 0x70616365)))
        {
            return ((*AllocMem_ptr)(byteSize, attributes, SysBase));
        }

    }

    if (myTask->tc_Flags & TF_PPC)
    {
        attributes |= MEMF_PPC;
    }
    return ((*AllocMem_ptr)(byteSize, attributes, SysBase));
}

/********************************************************************************************
*
*	Executable loading patches to load PPC (related) code to PPC memory
*   (AUTODOCS ARE WRONG, called with d1, d2, d3 and not d1, a0, d0)
*
*********************************************************************************************/

/*
 * AN A1200 TX: THE DISK FILLS AMIGA MEMORY ONLY (24 Dec 2026; the user, for someone with
 * an A1200 TX: "after opening the powerpc.library, any following command does not want to
 * run, not even 68k ones", with another error each time; then "go, make the fix"). The
 * addresses of the PPC memory exist there only for the 68k, by way of its MMU and two
 * small windows ("A1200 TX", above), and the loader let dos read a program straight into
 * them. In two parts, both on an A1200 TX only:
 *
 *  - loaderRead: what InternalLoadSeg wants in PPC memory is read into a buffer in Amiga
 *    memory, and the 68k copies it from there, as Run68KCall does for the PPC's Read();
 *  - namesInFile: a file is searched for the names BEFORE it is loaded. Without one it is
 *    marked and dos loads it, so a 68k program never goes through PPC memory. Before
 *    this it did so once, and when that load failed it was never marked, so it did so
 *    every time (17.13b: the same, powerpc.s:3411). A file with a name in it is loaded
 *    and then searched as on every other machine: the name can lie in a part of the file
 *    that is not loaded, a symbol for one.
 *
 * 17.13b: DIVERGES in both, it reads straight and searches after loading, on an A1200 too
 * (InternalRead, powerpc.s:3490; FindPower, :3426). tests/a1200tx.c.
 */
#define LOAD_BUFFER     32768
#define LOAD_KEEP       16      //in front of the buffer: the end of the part before, for a name that lies across two parts
#define LOAD_NAMEMAX    15      //the longest of the names, "powerpc.library"

/* Amiga memory, never PPC memory: when the fast memory is used up exec would give that too. FreeVec it. */
static APTR allocAmiga(struct ExecBase* SysBase, ULONG size)
{
    UBYTE oldFlags = swapTaskFlags(SysBase, TF_WARN, TF_WARN);
    APTR  block    = AllocVec(size, MEMF_PUBLIC);

    if ((block) && (TypeOfMem(block) & MEMF_PPC))
    {
        FreeVec(block);
        block = AllocVec(size, MEMF_PUBLIC | MEMF_CHIP);
    }

    swapTaskFlags(SysBase, TF_WARN, oldFlags);

    return block;
}

/* Read() into PPC memory by way of Amiga memory; the same results as Read() */
static LONG loaderRead(struct ExecBase* SysBase, struct DosLibrary* DOSBase, BPTR file, UBYTE* place, LONG length)
{
    LONG   part   = (length < LOAD_BUFFER) ? length : LOAD_BUFFER;
    LONG   done   = 0;
    UBYTE* buffer = (UBYTE*)allocAmiga(SysBase, part);

    if (!(buffer))
    {
        SetIoErr(ERROR_NO_FREE_STORE);
        return -1;
    }

    while (done < length)
    {
        LONG wanted = length - done;
        LONG got;

        if (wanted > part)
        {
            wanted = part;
        }

        got = Read(file, buffer, wanted);

        if (got < 0)
        {
            done = -1;
            break;
        }
        if (!(got))                             //the end of the file
        {
            break;
        }

        CopyMem(buffer, place + done, got);
        done += got;
    }

    FreeVec(buffer);

    return done;
}

/* is this name at this place, with left bytes to go? */
static BOOL nameHere(UBYTE* place, LONG left, UBYTE* name)
{
    while (*name)
    {
        if ((!(left)) || (*place != *name))
        {
            return FALSE;
        }
        place++;
        name++;
        left--;
    }
    return TRUE;
}

/*
 * FALSE for a program file that has none of the names myLoader looks for. TRUE when it
 * has one, and also when that cannot be told (no program file, a read error, no memory):
 * myLoader then goes on as on every other machine, and reports what is wrong.
 */
static BOOL namesInFile(struct ExecBase* SysBase, struct DosLibrary* DOSBase, BPTR file)
{
    UBYTE* buffer = (UBYTE*)allocAmiga(SysBase, LOAD_KEEP + LOAD_BUFFER);
    UBYTE* data   = buffer + LOAD_KEEP;
    LONG   kept   = 0;
    LONG   got;
    BOOL   first  = TRUE;
    BOOL   found  = FALSE;

    if (!(buffer))
    {
        return TRUE;
    }

    while ((!(found)) && ((got = Read(file, data, LOAD_BUFFER)) > 0))
    {
        UBYTE* place = data - kept;
        LONG   left  = got + kept;
        LONG   i;

        if (first)
        {
            if ((got < 4) || (*((ULONG*)data) != HUNK_HEADER))
            {
                break;                          //first stays TRUE: no program file
            }
            first = FALSE;
        }

        while (left)
        {
            UBYTE letter = *place;

            if ((letter == 'R') || (letter == 'p') || (letter == 'A'))
            {
                if ((nameHere(place, left, (UBYTE*)"RACE")) || (nameHere(place, left, powerlib)) ||
                    (nameHere(place, left, ppclib)) || (nameHere(place, left, ampname)))
                {
                    found = TRUE;
                    break;
                }
            }
            place++;
            left--;
        }

        left = got + kept;                      //the end of this part, in front of the next one
        kept = (left < (LOAD_NAMEMAX - 1)) ? left : (LOAD_NAMEMAX - 1);
        for (i = 0; i < kept; i++)
        {
            data[i - kept] = data[got - kept + i];
        }
    }

    FreeVec(buffer);

    return (BOOL)((found) || (first) || (got < 0));
}

LONG ReadFunc(BPTR readhandle __asm("d1"), APTR buffer __asm("d2"), LONG length __asm("d3"), struct DosLibrary* DOSBase __asm("a6"))
{
    LONG result;
    struct ExecBase* SysBase = mySysBase;

    ULONG* myBuffer = (ULONG*)buffer;

    if ((a1200Mediator) && (length > 0) && (TypeOfMem(buffer) & MEMF_PPC))
    {
        result = loaderRead(SysBase, DOSBase, readhandle, (UBYTE*)buffer, length);
    }
    else
    {
        result = Read(readhandle, buffer, length);
    }

    if (!(myPPCBase->PPC_Flags & LIB_FLAGPPC_DHP))
    {
        if ((myBuffer[0] == HUNK_HEADER) && (myBuffer[1] == NULL) && (myBuffer[3] == NULL) && (myBuffer[2] - myBuffer[4] - 1 == NULL))
        {
            /*
             * THE TWO EXCEPTIONS 17.13b HAS (powerpc.s:3506-3522): programs
             * whose first hunk is not marked FAST, so they load entirely into
             * PPC memory. 17.15 added a third, the hunk sizes of one build of
             * the Radeon driver (0x9468, 0x4F3); removed on the user's word,
             * 4 Nov 2026. WarpOS has no loader patch at all.
             */
            if (((myBuffer[5] == 0x71E) && (myBuffer[6] == 0x710)) ||  //Cybermand
                ((myBuffer[5] == 0x84E) && (myBuffer[6] == 0xEE)))     //CyberPi
            {
                return result;
            }
            else if (!(myBuffer[5] & (1<<HUNKB_CHIP)))
            {
                myBuffer[5] |= (1<<HUNKB_FAST);
            }
        }
    }
    return result;
}

/********************************************************************************************/

APTR AllocFunc(ULONG size __asm("d0"), ULONG flags __asm("d1"), struct ExecBase* SysBase __asm("a6"))
{
    APTR memBlock;

    /*
     * A hunk asking for exactly FAST or CHIP (with PUBLIC) gets Amiga
     * memory, every other hunk PPC memory. This used to be skipped when
     * PPC_Flags bit 0x4 -- LIB_FLAGPPC_SCC, ENV:sonnet/SetCPUComm -- was set,
     * which sent every hunk to PPC memory. That test was a mistake (the
     * user, 31 Oct 2026): 17.13b made this choice on DisHunkPatch
     * (powerpc.s:3526-3528), and SetCPUComm is about cross-CPU signals,
     * which functionsppc.c still handles. Removed; this is what an unset
     * SetCPUComm always did.
     */
    if ((flags == (MEMF_PUBLIC | MEMF_FAST)) || (flags == (MEMF_PUBLIC | MEMF_CHIP)))
    {
        SysBase->ThisTask->tc_Flags &= ~TF_PPC;
        memBlock = AllocMem(size, flags);
        SysBase->ThisTask->tc_Flags |= TF_PPC;
        return memBlock;
    }
    SysBase->ThisTask->tc_Flags |= TF_PPC;
    flags = (flags & (MEMF_REVERSE | MEMF_CLEAR)) | MEMF_PUBLIC | MEMF_PPC;
    memBlock = AllocMem(size, flags);
    return memBlock;
}

void FreeFunc(APTR memory __asm("a1"), ULONG size __asm("d0"), struct ExecBase* SysBase __asm("a6"))
{
    FreeMem(memory, size);

    return;
}

/********************************************************************************************/

BPTR myLoader(STRPTR name) // -1 = try normal 0 = fail
{
    struct FuncTable
    {
        APTR ReadFunc;
        APTR AllocFunc;
        APTR FreeFunc;
        ULONG Stack;
    };

    struct FuncTable myFuncTable;
    struct ExecBase* SysBase   = myPPCBase->PPC_SysLib;
    struct DosLibrary* DOSBase = myPPCBase->PPC_DosLib;
    BPTR myLock, mySeglist;
    struct FileInfoBlock* myFIB;
    LONG myProt;

    if (*((ULONG*)SysBase->ThisTask->tc_Node.ln_Name) == 0x44656649)    //DefI(cons)
    {
        return -1;
    }

    SysBase->ThisTask->tc_Flags &= ~TF_PPC;

    if (myLock = Open(name, MODE_OLDFILE))
    {
        /*
         * NIL: HAS NO HANDLER (24 Dec 2026, the user: "with argument nil, patches68k hangs
         * after printing 4.4", then "go, nil"). Its file handle has no port in fh_Type (NDK
         * 3.9 Examples/AsynchIO/asyncio.c:246, :466-467: "this takes care of NIL:"), and
         * ExamineFH on it never comes back (the user's run of tests/patches68k, 24 Dec 2026).
         * Such a file goes to dos's own loader.
         * 17.13b: DIVERGES, it calls ExamineFH on any file it opened (powerpc.s:3361-3373).
         */
        if (!(((struct FileHandle*)((ULONG)myLock << 2))->fh_Type))
        {
            Close(myLock);
            return -1;
        }

        if (myFIB = (struct FileInfoBlock*)AllocDosObject(DOS_FIB, NULL))
        {
            if (ExamineFH(myLock, myFIB))
            {
                myProt = myFIB->fib_Protection;
                FreeDosObject(DOS_FIB, (APTR)myFIB);
                if (myProt & 0x20000)
                {                    
                    Close(myLock);
                    return -1;
                }
                else
                {
                    if ((a1200Mediator) && (!(myProt & 0x10000)))       //an A1200 TX, a file without a mark
                    {
                        if (!(namesInFile(SysBase, DOSBase, myLock)))
                        {
                            Close(myLock);
                            SetProtection(name, myProt | 0x20000);
                            return -1;
                        }
                        if (Seek(myLock, 0, OFFSET_BEGINNING) == -1)
                        {
                            Close(myLock);
                            return -1;
                        }
                    }

                    SysBase->ThisTask->tc_Flags |= TF_PPC;
                    myFuncTable.ReadFunc  = (APTR)&ReadFunc;
                    myFuncTable.AllocFunc = (APTR)&AllocFunc;
                    myFuncTable.FreeFunc  = (APTR)&FreeFunc;
                    myFuncTable.Stack     = 0;
                    mySeglist = InternalLoadSeg(myLock, NULL, (LONG*)&myFuncTable, (LONG*)&myFuncTable.Stack);
                    if (mySeglist < 0)
                    {
                        /*
                         * AN OVERLAID FILE (P4, REVIEW-LIB.md, 10 Nov 2026).
                         * InternalLoadSeg returns -(seglist) and keeps the file
                         * open for the overlay manager; unloading the seglist is
                         * what closes it (NDK 3.9 dos.doc:2803-2804, :2845-2846,
                         * :5423-5424). So no Close here, and it is the seglist
                         * that is unloaded, not !mySeglist (which is 0), as in
                         * 17.13b (powerpc.s:3414-3416, :3469).
                         */
                        UnLoadSeg(-mySeglist);
                        SetProtection(name, myProt | 0x20000);
                        SysBase->ThisTask->tc_Flags &= ~TF_PPC;
                        return -1;
                    }
                    Close(myLock);
                    if (!(mySeglist))
                    {
                        return NULL;
                    }
                    else
                    {
                        if (myProt & 0x10000)
                        {
                            return mySeglist;
                        }
                        BPTR testSeglist = mySeglist;
                        while (testSeglist)
                        {
                            ULONG curPointer = (ULONG)testSeglist << 2;
                            UBYTE* mySegData = (UBYTE*)(curPointer + 4);
                            LONG mySegSize   = (*((ULONG*)(curPointer - 4)));
                            testSeglist = (*((ULONG*)(curPointer)));

                            for (int i=mySegSize; i >= 0; i--)
                            {
                                ULONG* myLongData = (ULONG*)mySegData;
                                if (myLongData[0] == 0x52414345)            // "RACE"
                                {
                                    SetProtection(name, myProt | 0x10000);
                                    return mySeglist;
                                }
                                for (int i=0; i<20; i++)
                                {
                                    if (mySegData[i] == powerlib[i])
                                    {
                                        if (powerlib[i+1] == 0)
                                        {
                                            SetProtection(name, myProt | 0x10000);
                                            return mySeglist;
                                        }
                                    }
                                    else
                                    {
                                        break;
                                    }
                                }
                                for (int i=0; i<20; i++)
                                {
                                    if (mySegData[i] == ppclib[i])
                                    {
                                        if (ppclib[i+1] == 0)
                                        {
                                            SetProtection(name, myProt | 0x10000);
                                            return mySeglist;
                                        }
                                    }
                                    else
                                    {
                                        break;
                                    }
                                }
                                for (int i=0; i<20; i++)
                                {
                                    if (mySegData[i] == ampname[i])
                                    {
                                        if (ampname[i+1] == 0)
                                        {
                                            SetProtection(name, myProt | 0x10000);
                                            return mySeglist;
                                        }
                                    }
                                    else
                                    {
                                        break;
                                    }
                                }
                                mySegData += 1;
                            }
                        }
                        UnLoadSeg(mySeglist);
                        SetProtection(name, myProt | 0x20000);
                        SysBase->ThisTask->tc_Flags &= ~TF_PPC;
                    }
                }
            }
            else
            {
                /* ExamineFH failed (a handler that cannot examine a handle): free the FIB and the handle (P4) */
                FreeDosObject(DOS_FIB, (APTR)myFIB);
                Close(myLock);
            }
        }
        else
        {
            /* AllocDosObject failed: 17.13b closes the handle here too (powerpc.s:3369, :3406) (P4) */
            Close(myLock);
        }
    }
    return -1;
}

/********************************************************************************************/

PATCH68K BPTR patchLoadSeg(STRPTR name __asm("d1"), struct DosLibrary* DOSBase __asm("a6"))
{
    BPTR (*LoadSeg_ptr)(STRPTR __asm("d1"), struct DosLibrary* __asm("a6")) = OldLoadSeg;

    BPTR mySegList;

    mySegList = myLoader(name);

    if (mySegList == -1)
    {
        return ((*LoadSeg_ptr)(name, DOSBase));
    }
    return mySegList;
}

/********************************************************************************************/

PATCH68K BPTR patchNewLoadSeg(STRPTR file __asm("d1"), struct TagItem* tags __asm("d2"),
                     struct DosLibrary* DOSBase __asm("a6"))
{
    BPTR (*NewLoadSeg_ptr)(STRPTR __asm("d1"), struct TagItem* __asm("d2"), struct DosLibrary* __asm("a6")) = OldNewLoadSeg;

    BPTR mySegList;
    if (tags)
    {
        return ((*NewLoadSeg_ptr)(file, tags, DOSBase));
    }

    mySegList = myLoader(file);

    if (mySegList == -1)
    {
        return ((*NewLoadSeg_ptr)(file, tags, DOSBase));
    }
    return mySegList;
}

/********************************************************************************************
*
*	Process that handles messages from the PPC.
*
*********************************************************************************************/

FUNC68K void MirrorTask(void)
{
	struct PrivatePPCBase* PowerPCBase = (struct PrivatePPCBase*)myPPCBase;
	struct ExecBase* SysBase = PowerPCBase->pp_PowerPCBase.PPC_SysLib;
    struct DosLibrary* DOSBase = PowerPCBase->pp_PowerPCBase.PPC_DosLib;
	struct MsgFrame* myFrame;
    struct MsgPort* mirrorPort;
    struct MirrorTask* myMirror = NULL;

    struct Task* myTask = SysBase->ThisTask;

    /*
     * THE DIRECTORY LOCK DOS GAVE THIS PROCESS, put back before every return.
     * DOS unlocks pr_CurrentDir when a CreateNewProc process ends. A PPC task
     * may CurrentDir() a lock it does not own onto its mirror -- iFUSION's
     * poll task sets the Shell's own lock, emulate.c:1233, and never DupLocks
     * it -- and that lock would be freed with the mirror: after one run the
     * Shell reported iFUSION "not an executable" until a reset. The
     * original's mirrors come from CreateProc (powerpc.s:2162), whose exit
     * unlocks nothing, which is why the original leaves the Shell intact.
     * FIXES.md "THE MIRROR'S DIRECTORY LOCK", 23 Oct 2026.
     */
    BPTR startDir = ((struct Process*)myTask)->pr_CurrentDir;

    /*
     * THE PORT IS MADE AFTER THE WAIT FOR CTRL_F, NOT BEFORE IT -- REVIEW-LIB.md P6.
     *
     * MasterControl ORs the PPC task's tc_SigAlloc into this process's own
     * (the ID_T68K arm, support68k.c) and sends CTRL_F only after that.
     * CreateMsgPort AllocSignal()s the port's bit on this process, and exec
     * hands out bit 31 first (portbit=1f on every line of the 22 Oct log,
     * FIXES.md item 19). Made BEFORE the OR, the port took bit 31 -- the bit
     * a PPC task gets from its first AllocSignalPPC(-1) as well, which counts
     * down from 31 too. The two sides then shared bit 31, andTemp (below) left
     * the port's bit out of everything that crosses, and a signal on it was
     * dropped for as long as the pair lived: the symptom of item 19, for a
     * task that reserved its bit before its first Run68K. Which of the two
     * ran first was the scheduler's; commit b0e3fc4 records the order that
     * hung on the user's hardware. Its "|=" in MasterControl closed that hang
     * and left the shared bit.
     *
     * 17.13b has the order by construction: its MirrorTask waits on its message
     * port for the creator's message before it calls CreateMsgPort
     * (powerpc.s:2120-2129), and MsgMir68 assigns the PPC task's signals to
     * TC_SIGALLOC before it sends that message (:2096-2098). Waiting for the
     * CTRL_F that MasterControl sends after its OR is the same order here, so
     * the bit allocated below is chosen against the PPC task's mask and cannot
     * be one it reserved.
     *
     * The flag clearing stays with the call it surrounds. A CreateMsgPort that
     * fails now returns after the Wait, so MasterControl's Signal finds this
     * process alive; before, it could return first and leave the Signal to hit
     * a process that had already gone.
     */
    ULONG mySignal = Wait(SIGBREAKF_CTRL_F);

    myTask->tc_Flags &= ~TF_PPC;

    if (!(mirrorPort = CreateMsgPort()))
    {
        PrintError(SysBase, "General memory allocation error");
        ((struct Process*)myTask)->pr_CurrentDir = startDir;
        return;
    }

    /*
     * THE ENTRY IS NEEDED: GortInt gives a frame for a port that is on no entry back
     * (MirrorOfFrame). When memory is short, wait and try again, as MasterControl does for
     * this process (P5). With TF_PPC clear, in Amiga memory, as RunPPC's entries: GortInt
     * reads them in the interrupt.
     */
    while (!(myMirror = (struct MirrorTask*)AllocVec(sizeof(struct MirrorTask),
                                                     (MEMF_PUBLIC | MEMF_CLEAR))))
    {
        Delay(50);
    }

    myTask->tc_Flags |= TF_PPC;

    if (myFrame = (struct MsgFrame*)myTask->tc_UserData)
    {
        PutMsg(mirrorPort, (struct Message*)myFrame);
    }

    /*
     * REGISTER THE PAIRING IN pp_MirrorList -- FIXES.md item 19.
     *
     * A grep of lib/ for pp_MirrorList finds one AddHead, in functions68k.c's
     * RunPPC at :218, which registers the 68k process that CALLED it. A
     * mirror spawned here by MasterControl for a self-started PPC task got
     * its pointers written on the PPC task (functionsppc.c:166-167 and
     * kernel.c:1265-1266) and no list entry, so the pairing was recorded in
     * one direction only.
     *
     * The 22 Oct sigstate log shows it directly: "SDL subtask" with
     * pt_Mirror68K=08e51058 and pt_MirrorPort=08c2eb18, its mirror running as
     * "SDL subtask_68K" -- and a pp_MirrorList holding one entry, for
     * ScummVM. Three places walk that list to resolve a task and none could
     * see this mirror: RunPPC at functions68k.c:181, which would build a
     * SECOND entry for the same task; the PPF_ASYNC check at :332; and the
     * cleanup at support68k.c:335, which sends ID_END to the PPC partner and
     * deletes the port when a mirror dies.
     *
     * HERE is the place, not MasterControl: the port is created by the
     * CreateMsgPort above, and the PPC task becomes known only when the first
     * frame arrives with the CTRL_F. Both are in hand at this point.
     *
     * This makes RunPPC from inside a mirror REUSE the entry rather than
     * duplicate it: functions68k.c:184 breaks out on a match with nxtMirror
     * non-NULL, which skips the creation block and uses the entry found. It
     * returns PPERR_ASYNCERR only for an entry marked PPF_ASYNC, and AllocVec
     * with MEMF_CLEAR leaves mt_Flags zero.
     */
    myMirror->mt_Task    = myTask;
    myMirror->mt_Port    = mirrorPort;
    myMirror->mt_PPCTask = myFrame ? myFrame->mf_PPCTask : NULL;

    Disable();

    AddHead((struct List*)&PowerPCBase->pp_MirrorList,
            (struct Node*)myMirror);

    Enable();

    /* bits 0-11 do not cross; 0x010/0x100/0x400 are the PPC side's own
     * SIGF_SINGLE/SIGF_DOS/SIGF_WAIT. The reasoning, and the "+", are in
     * functions68k.c's copy of this expression */
    ULONG andTemp = ~(0xfff + (1 << (ULONG)mirrorPort->mp_SigBit));


    while (1)
    {
        /*  ONLY WAIT WHEN THE PORT IS EMPTY.
        **
        **  exec's Wait clears the bits it returns, so the port bit is gone
        **  before the first GetMsg below. That is safe on its own, because
        **  PutMsg's Signal sets the bit wherever this task happens to be --
        **  a message arriving during or after the drain re-sets it and the
        **  next Wait returns at once. It costs a spurious wake, never a
        **  lost message, PROVIDED nothing else on this task ever clears the
        **  bit. A sigdump snapshot of a ScummVM full screen stall shows the
        **  state that violates it: mirrorport queued=1, task in WAIT, port
        **  bit clear. Testing the list makes the loop independent of the
        **  signal, so a queued frame is serviced whatever happened to the
        **  bit. */
        mySignal = IsListEmpty((struct List*)&mirrorPort->mp_MsgList)
                     ? Wait((ULONG)myTask->tc_SigAlloc & 0xfffff000)
                     : (ULONG)(1 << (ULONG)mirrorPort->mp_SigBit);

        /* THE "else" BELOW IS THE ORIGINAL'S OWN SHAPE -- see the long note
         * in functions68k.c's identical loop. Forwarding unconditionally was
         * tried on 22 Oct and reverted: powerpc.s:4053-4075 takes the frame
         * branch the same way and keeps the other signals on the 68k task
         * for the next crossing, so the change moved WHEN a signal arrives,
         * not WHETHER, and it did not help on hardware. */
        if (mySignal & (1 << (ULONG)mirrorPort->mp_SigBit))
        {
            myTask->tc_SigRecvd |= (mySignal & andTemp);
            while (myFrame = (struct MsgFrame*)GetMsg(mirrorPort))
            {
            if (myFrame->mf_Identifier == ID_T68K)
            {
                /*
                 * WIDEN THE WAIT WITH THE PPC TASK'S ALLOCATION, the same
                 * change as functions68k.c's ID_T68K handler -- FIXES.md item
                 * 19, and the comment there carries the full reasoning,
                 * including why ASSIGNING this over tc_SigAlloc (as the
                 * original does at powerpc.s:3240) broke ScummVM outright
                 * here: it destroys the mirror's own mp_SigBit allocation,
                 * which the original never risks because it gives both sides
                 * the same bit number.
                 */
                /* assign, both ways, every crossing, keeping our own port
                 * bit -- the reasoning and the citations are in
                 * functions68k.c's copy of this handler */
                myTask->tc_SigAlloc = myFrame->mf_Arg[0]
                                    | (1 << (ULONG)mirrorPort->mp_SigBit);
                myTask->tc_SigRecvd |= myFrame->mf_Signals;
                myFrame->mf_MirrorPort = mirrorPort;

                myMirror->mt_Depth += 1;        //a RunPPC in here is nested: callCrashed, functions68k.c
                Run68KCall(SysBase, &myFrame->mf_PPCArgs);
                myMirror->mt_Depth -= 1;

                if (!(myMirror->mt_PPCTask))    //it went during the call: nobody to answer
                {
                    FreeMsgFrame(PowerPCBase, myFrame);
                    if (myMirror->mt_Crashed)   //the ID_FAIL may be taken by that RunPPC
                    {
                        commonRemTask(NULL, 1, SysBase);
                        ((struct Process*)myTask)->pr_CurrentDir = startDir;
                        return;
                    }
                    continue;                   //its ID_END is on the port
                }

                /* not cleared: the copy below overwrites all 192 bytes (G1 D) */
                struct MsgFrame* doneFrame = CreateMsgFrameNoClear(PowerPCBase);

                copyLongs(SysBase, (APTR)myFrame, (APTR)doneFrame, sizeof(struct MsgFrame));

                doneFrame->mf_Identifier = ID_DONE;

                /* atomic fetch-and-clear -- FIXES.md item 20, the same race
                 * as functions68k.c's ID_T68K handler, which carries the
                 * reasoning. A signal arriving between the capture and the
                 * clear was discarded by the xor. */
                doneFrame->mf_Signals    = SetSignal(0L, andTemp) & andTemp;
                doneFrame->mf_Arg[0]     = (ULONG)myTask;
                doneFrame->mf_Arg[1]     = myTask->tc_SigAlloc;

                SendMsgFrame(PowerPCBase, doneFrame);
                FreeMsgFrame(PowerPCBase, myFrame);
            }
            else if ((myFrame->mf_Identifier == ID_END) || (myFrame->mf_Identifier == ID_FAIL))
            {
                /* the PPC task ended, or crashed (ID_FAIL, CommonExcError in kernel.c) */
                FreeMsgFrame(PowerPCBase, myFrame);

                /* the entry registered above comes off the list, so that it
                 * holds only live mirrors, and the port goes with it. The port
                 * was left behind here: a late frame could still be put on it.
                 * GortInt gives such a frame back now (MirrorOfFrame). */
                commonRemTask(NULL, 1, SysBase);
                ((struct Process*)myTask)->pr_CurrentDir = startDir;
                return;
            }
            else
            {
                FreeMsgFrame(PowerPCBase, myFrame);
                PrintError(SysBase, "68K mirror task received illegal command packet");
            }
            }
        }
        else if (mySignal & andTemp)
        {
            struct MsgFrame* crossFrame = CreateMsgFrame(PowerPCBase);
            crossFrame->mf_Identifier   = ID_LLPP;
            crossFrame->mf_Signals      = (mySignal & andTemp);
            crossFrame->mf_Arg[0]       = (ULONG)myTask;
            SendMsgFrame(PowerPCBase, crossFrame);
        }
    }
}

/********************************************************************************************/

FUNC68K void MasterControl(void)
{
	struct PrivatePPCBase* PowerPCBase = (struct PrivatePPCBase*)myPPCBase;
	struct ExecBase* SysBase = PowerPCBase->pp_PowerPCBase.PPC_SysLib;
    struct DosLibrary* DOSBase = PowerPCBase->pp_PowerPCBase.PPC_DosLib;
	struct MsgFrame* myFrame;
    struct MsgPort* mcPort;
	struct PPCZeroPage* myZP = (struct PPCZeroPage*)PowerPCBase->pp_PPCMemBase;

	if (!(mcPort = CreateMsgPort()))
    {
        PrintError(SysBase, "General memory allocation error");
        return;
    }

	PowerPCBase->pp_MasterControl = mcPort;

    ULONG mySignal = 0;

	while (!(mySignal & SIGBREAKF_CTRL_F))
	{
		mySignal = Wait(SIGBREAKF_CTRL_F);
	}

	struct Task* myTask = SysBase->ThisTask;

	//struct InternalConsts *myData = (struct InternalConsts*)myTask->tc_UserData;

    myZP->zp_Status = STATUS_INIT;

	while (1)
	{
		WaitPort(mcPort);

		while (myFrame = (struct MsgFrame*)GetMsg(mcPort))
		{
			myTask->tc_Flags |= TF_PPC;
			if (myFrame->mf_Message.mn_Node.ln_Type == NT_REPLYMSG)
			{
				if(myFrame->mf_Message.mn_Node.ln_Name)
				{
					struct MsgFrame* newFrame = CreateMsgFrame(PowerPCBase);
					newFrame->mf_Identifier = ID_XMSG;
					newFrame->mf_Arg[0] = (ULONG)myFrame;
					newFrame->mf_Message.mn_ReplyPort = (struct MsgPort*)myFrame->mf_Message.mn_Node.ln_Name;
					myFrame->mf_Message.mn_ReplyPort = (struct MsgPort*)myFrame->mf_Message.mn_Node.ln_Name;
					SendMsgFrame(PowerPCBase, newFrame);
				}
				else
				{
					PrintError(SysBase, "MasterControl received illegal reply message");
				}
			}
			else
			{
				switch (myFrame->mf_Identifier)
				{
					case ID_T68K:
					{
                        /*
                         * THE MIRROR'S NAME IS SIZED TO THE TASK'S, AND A START THAT FAILS IS
                         * TRIED AGAIN -- P5 (REVIEW-LIB.md).
                         *
                         * The name was built in a fixed 255-byte buffer through a UBYTE
                         * index. A PPC task name of 256 characters or more wrapped the index
                         * and never reached its end, so MasterControl looped for ever at
                         * priority 1 and starved every task at priority 0 or below; 251-255
                         * characters wrote past the buffer. WarpOS sizes it StrLen + 5
                         * (Create68KProc, powerpc.p:16008-16034), and 17.13b the same on its
                         * stack (MsgMir68, powerpc.s:2062-2075). The buffer is freed once the
                         * process exists: DOS copies NP_Name, which the stack buffer here and
                         * 17.13b's already relied on. It is taken with TF_PPC clear, in Amiga
                         * memory as that stack buffer was.
                         *
                         * A CreateNewProcTags that failed showed a requester and dropped the
                         * frame, so the PPC task waited in myWaitFor68K for ever. Now
                         * MasterControl waits a second and tries again. 17.13b retries at
                         * once (powerpc.s:2089), which spins at this priority for as long as
                         * memory is short; WarpOS does not check the process
                         * (powerpc.p:15966).
                         */
                        char *ppcName = myFrame->mf_PPCTask->tp_Task.tc_Node.ln_Name;
						char nameAppend[] = "_68K\0";
						ULONG nameLen = 0;
						char *Name68k;
						struct Process* myProc;

						while (ppcName[nameLen])
						{
							nameLen++;
						}

						myTask->tc_Flags &= ~TF_PPC;

						while (!(Name68k = AllocVec(nameLen + 5, MEMF_PUBLIC)))
						{
							Delay(50);
						}

						CopyMem(ppcName, Name68k, nameLen);
						CopyMem(&nameAppend, &Name68k[nameLen], 5);

						while (!(myProc = CreateNewProcTags(
						NP_Entry, (ULONG)&MirrorTask,
						NP_Name, (ULONG)Name68k,
						NP_Priority, 0,
						NP_StackSize, 0x20000,
						TAG_DONE)))
						{
							Delay(50);
						}

						FreeVec(Name68k);
						myTask->tc_Flags |= TF_PPC;

						myProc->pr_Task.tc_UserData = (APTR)myFrame;
						/*
						 * OR, NEVER ASSIGN -- FIXES.md item 19, and this was
						 * a RACE that hung a self-started PPC task.
						 *
						 * This was "=". MirrorTask called CreateMsgPort()
						 * BEFORE it waited for the CTRL_F below (it waits
						 * first since REVIEW-LIB.md P6, so this OR now
						 * always lands before its port is made), and
						 * CreateMsgPort AllocSignal()s a bit on that very
						 * Process. mf_Arg[0] is the PPC task's tc_SigAlloc,
						 * which for a CreateTaskPPC task is SYS_SIGALLOC =
						 * 0x0000FFFF (functionsppc.c:512). So when the
						 * assignment landed AFTER CreateMsgPort it wiped the
						 * port's own bit out of the mask -- and MirrorTask's
						 * loop waits on "tc_SigAlloc & 0xfffff000", which
						 * then evaluates to ZERO. Wait(0) blocks for ever,
						 * with the first frame already sitting on the port,
						 * so the PPC task's Run68K never returned.
						 *
						 * Landing BEFORE CreateMsgPort is harmless, because
						 * the bit is then allocated against the new mask and
						 * is present. That is the whole race, and it is why
						 * anything which perturbs the timing -- IDCMP traffic
						 * in windowed mode, or a disk write -- made the
						 * symptom disappear.
						 *
						 * ONLY THIS PATH IS AFFECTED, which matches where the
						 * user localised it: MasterControl's ID_T68K runs
						 * only for a PPC task that started itself and needs a
						 * 68k mirror made on demand. In the ordinary
						 * direction, a 68k program calling RunPPC, the mirror
						 * already exists and this code is never reached.
						 *
						 * The OR keeps both sides' allocations, which is what
						 * was intended: the mirror must know the bits the PPC
						 * task reserved, without forgetting its own. The same
						 * mistake, assigning over a task's own tc_SigAlloc,
						 * broke ScummVM outright when I made it in the
						 * ID_T68K handlers -- see the comment in
						 * functions68k.c.
						 *
						 * THIS ONE STAYS. It runs once, before the new mirror
						 * has made its port (P6: it waits for the CTRL_F
						 * sent below first): a seed, the 68k twin of the
						 * "tc_SigAlloc = mf_Arg[1]" that kernel.c gives a new
						 * PPC task. The per-crossing merges that made the two
						 * masks ratchet up to one union are the ones removed.
						 */
						myProc->pr_Task.tc_SigAlloc |= myFrame->mf_Arg[0];
						Signal((struct Task*)myProc, SIGBREAKF_CTRL_F);
						break;
					}
					case ID_LL68:
					{
                        ULONG result = CallLibrary68K((APTR)(myFrame->mf_PPCArgs.PP_Regs[0] + myFrame->mf_PPCArgs.PP_Regs[1]),
								myFrame->mf_PPCArgs.PP_Regs[4], myFrame->mf_PPCArgs.PP_Regs[5],
								myFrame->mf_PPCArgs.PP_Regs[2], myFrame->mf_PPCArgs.PP_Regs[3],
								myFrame->mf_PPCArgs.PP_Regs[0]);
						struct MsgFrame* newFrame = CreateMsgFrame(PowerPCBase);
						newFrame->mf_PPCArgs.PP_Regs[0] = result;
						newFrame->mf_Identifier = ID_DNLL;
                        newFrame->mf_PPCTask = myFrame->mf_PPCTask;

                        SendMsgFrame(PowerPCBase, newFrame);
                        FreeMsgFrame(PowerPCBase, myFrame);

						break;
					}
#if 0
					case ID_____:
					{
						
                        void (*FreeMem_ptr)(ULONG __asm("d0"), ULONG __asm("a1"), struct ExecBase* __asm("a6")) =
							 (APTR)(myFrame->mf_PPCArgs.PP_Regs[0] + myFrame->mf_PPCArgs.PP_Regs[1]);
						(*FreeMem_ptr)(myFrame->mf_PPCArgs.PP_Regs[4], myFrame->mf_PPCArgs.PP_Regs[3], SysBase);
						FreeMsgFrame(PowerPCBase, myFrame);
						break;
					}
#endif
					case ID_DBGS:
					{
                        struct DebugArgs* dbargs = (struct DebugArgs*)&myFrame->mf_PPCArgs;
                        ULONG numargs = dbargs->db_Function >> 8;
                        dbargs->db_Function = FuncStrings[(dbargs->db_Function & 0xff)];
                        switch (numargs)
                        {
                            case 1:
                            {
                                mySPrintF68K((struct PPCBase*)PowerPCBase, "%s -> %s(%08lx)\n\0", (APTR)dbargs);
                                break;
                            }
                            case 2:
                            {
                                mySPrintF68K((struct PPCBase*)PowerPCBase, "%s -> %s(%08lx, %08lx)\n\0", (APTR)dbargs);
                                break;
                            }
                            case 3:
                            {
                                mySPrintF68K((struct PPCBase*)PowerPCBase, "%s -> %s(%08lx, %08lx, %08lx)\n\0", (APTR)dbargs);
                                break;
                            }
                            case 4:
                            {
                                mySPrintF68K((struct PPCBase*)PowerPCBase, "%s -> %s(%08lx, %08lx, %08lx, %08lx)\n\0", (APTR)dbargs);
						        break;
                            }
                            default:
                            {
                                mySPrintF68K((struct PPCBase*)PowerPCBase, "%s -> %s()\n\0", (APTR)dbargs);
                               break;
                            }

                        }
                        FreeMsgFrame(PowerPCBase, myFrame);
						break;
					}
					case ID_DBGE:
					{
                        struct DebugArgs* dbargs = (struct DebugArgs*)&myFrame->mf_PPCArgs;
                        dbargs->db_Function = FuncStrings[(dbargs->db_Function & 0xff)];
                        mySPrintF68K((struct PPCBase*)PowerPCBase, "%s -> %s() = %08lx\n\0", (APTR)dbargs);
						FreeMsgFrame(PowerPCBase, myFrame);
						break;
					}
					case ID_CRSH:
					{
                        struct DosLibrary* DOSBase = PowerPCBase->pp_PowerPCBase.PPC_DosLib;
						FreeMsgFrame(PowerPCBase, myFrame);

                        /*
                         * MEMORY FREED TWICE: ONE REQUESTER WITH THE TASK'S NAME, NO WINDOW.
                         * FreePooledPPC stops the task itself (HaltError, functionsppc.c), so the
                         * SRR0 and LR in the window are addresses in this library. The name is
                         * what helps, and only the window had it. With no name (no task, see
                         * CommonExcError) the window opens as before. 17.13b opens its window for
                         * every crash and then this requester, without a name (powerpc.s:2232-2281):
                         * THIS DIVERGES. Test: tests/doublefree.
                         */
                        ULONG* crashData = (ULONG*)(PowerPCBase->pp_PPCMemBase + (ULONG)(FIFO_END + 0x100));
                        if ((crashData[19] == ERR_EMEM) && (crashData[0]))      //r0 and the task's name
                        {
                            D(("%s freed memory that is already free\n", crashData[0]));
                            PrintErrorArgs(SysBase, "%s freed memory that is already free.\nThis PPC task was stopped.", (APTR)crashData);
                            break;
                        }

						BPTR excWindow;
						if (!(excWindow = Open("CON:0/20/680/250/PowerPC Exception/AUTO/CLOSE/WAIT/INACTIVE", MODE_NEWFILE)))
						{
							PrintError(SysBase, "PPC crashed but could not output crash window");
							break;
						}
						if(!(*((ULONG*)(PowerPCBase->pp_PPCMemBase + (ULONG)(FIFO_END + 0x100)))))
						{
							*((ULONG*)(PowerPCBase->pp_PPCMemBase + (ULONG)(FIFO_END + 0x100))) = (ULONG)&msgPanic;
						}
                        ULONG* errorData = (ULONG*)(PowerPCBase->pp_PPCMemBase + (ULONG)(FIFO_END + 0x100));
                        errorData[2] = ExcStrings[(errorData[2])];

						VFPrintf(excWindow, (STRPTR)&CrashMessage, (LONG*)(PowerPCBase->pp_PPCMemBase + (ULONG)(FIFO_END + 0x100)));
#ifdef DEBUG
                        RawDoFmt((STRPTR)&CrashMessage, (APTR)errorData, &DPutChProc, (APTR)SysBase);
#endif
                        switch (*((ULONG*)(PowerPCBase->pp_PPCMemBase + (ULONG)(FIFO_END + 0x14c))))
						{
							case ERR_ESEM:
							{
								PrintError(SysBase, "PPC Semaphore in illegal state");
                                D(("PPC Semaphore in illegal state\n"));
								break;
							}
							case ERR_EFIF:
							{
								PrintError(SysBase, "PPC received an illegal command packet");
                                D(("PPC received an illegal command packet\n"));
								break;
							}
							case ERR_ESNC:
							{
								PrintError(SysBase, "Async Run68K function not supported");
                                D(("Async Run68K function not supported\n"));
								break;
							}
							case ERR_EMEM:
							{
								PrintError(SysBase, "PPC program freed memory that is already free");
                                D(("PPC program freed memory that is already free\n"));
								break;
							}
							case ERR_ECOR:
							{
								PrintError(SysBase, "PPC Memory corruption detected during freeing");
                                D(("PPC Memory corruption detected during freeing\n"));
								break;
							}
							case ERR_ETIM:
							{
								PrintError(SysBase, "PPC timed out while waiting on 68K");
                                D(("PPC timed out while waiting on 68K\n"));
								break;
							}
							case ERR_R68K:
							{
								PrintError(SysBase, "Illegal Run68K function execution detected");
                                D(("Illegal Run68K function execution detected\n"));
								break;
							}
						}
						break;
					}
					default:
					{
                        PrintError(SysBase, "68K received an illegal command packet");
                        D(("68K received an illegal command packet\n"));
						break;
					}
				}
			}
		}
	}
}

/********************************************************************************************
*
*	The mirror a frame is for, or NULL if it has ended (after a patch by Michal Schulz, 25 Dec
*	2026). GortInt put a frame on the port that its PPC task remembers, and wrote tc_SigAlloc
*	through that port's mp_SigTask, with no look at whether the port still exists. A program
*	that ends takes its entry off pp_MirrorList and then deletes its port (commonRemTask):
*	a frame of its PPC task that came later went through freed memory. A program that made an
*	asynchronous RunPPC and ended before the PPC was ready did it every time, with the ID_FPPC.
*	Now a frame whose mirror is not on the list goes back to the frame pool.
*
*	BY PORT AND PPC TASK: the memory of a deleted port can be the next program's port, and the
*	frame would answer a call of that program's.
*
*	This runs in the interrupt: no task runs during the walk. Both AddHeads on the list are
*	under Disable (myCRunPPC, MirrorTask), for exec's AddHead points the list at the node before
*	it sets the node's links. commonRemTask's Remove is under Forbid: one store takes the node
*	out of the forward chain. 17.13b puts the frame without a look (MsgT68k and MsgFPPC,
*	powerpc.s:2527-2549): THIS DIVERGES. NO COUNTERPART in WarpOS, whose two CPUs share the
*	entry's own memory. Test: tests/mirrorend.
*
*********************************************************************************************/

static struct MirrorTask* MirrorOfFrame(struct PrivatePPCBase* PowerPCBase, struct MsgPort* port, struct TaskPPC* ppcTask)
{
    struct MirrorTask* currMir = (struct MirrorTask*)PowerPCBase->pp_MirrorList.mlh_Head;
    struct MirrorTask* nxtMir;

    while (nxtMir = (struct MirrorTask*)currMir->mt_Node.mln_Succ)
    {
        if ((currMir->mt_Port == port) && (currMir->mt_PPCTask == ppcTask))
        {
            return currMir;
        }
        currMir = nxtMir;
    }
    return NULL;
}

/********************************************************************************************
*
*	Interrupt that gets called by the PPC card.
*
*********************************************************************************************/

FUNC68K ULONG GortInt(APTR data __asm("a1"), APTR code __asm("a5"))
{
    struct PrivatePPCBase* PowerPCBase = (struct PrivatePPCBase*)myPPCBase;
    struct ExecBase* SysBase = PowerPCBase->pp_PowerPCBase.PPC_SysLib;
	struct MsgFrame* myFrame;
	ULONG flag = 0;

    /*
     * Q10: ONE GortInt AT A TIME (gortBusy, above). Set before the first
     * frame is taken and cleared after the last, at the one exit below.
     */
    if (gortBusy)
    {
        return 0;
    }
    gortBusy = 1;

    switch (PowerPCBase->pp_DeviceID)
	{
		case DEVICE_HARRIER:
		{
			if (readmemL(PowerPCBase->pp_BridgeMsgs, PMEP_MIST))
            {
                flag = 1;
            }
            break;
		}
		case DEVICE_MPC107:
		{
			if ((readmemL(PowerPCBase->pp_BridgeMsgs, MPC107_OMISR)) & MPC107_OPQI)
            {
                flag = 1;
            }
            break;
		}
		case DEVICE_MPC8343E:
		{
            if ((data == (APTR)SUPERKEY) || (readmemL(PowerPCBase->pp_BridgeConfig, IMMR_OMISR) & IMMR_OMISR_OM0I))
			{
                writememL(PowerPCBase->pp_BridgeConfig, IMMR_OMISR, IMMR_OMISR_OM0I);
                flag = 1;
			}
            break;
		}
        case DEVICE_MPC8314E:
        {
            if ((data == (APTR)SUPERKEY) || (readmemL(PowerPCBase->pp_BridgeConfig, IMMR_PEX_OMBCR)))
			{
                writememL(PowerPCBase->pp_BridgeConfig, IMMR_PEX_OMBCR, 0);
                writememL(PowerPCBase->pp_BridgeConfig, IMMR_PEX_HISR, PEX_HISR_OMB);
                flag = 1;
			}
            break;
        }
		default:
		{
			break; //error
		}
	}
    if (flag)
    {
        while ((myFrame = GetMsgFrame(PowerPCBase)) != (APTR)-1)
		{
            switch (myFrame->mf_Identifier)
			{
				case ID_T68K:
				case ID_END:
				case ID_FAIL:
				{
                    struct MsgPort* mirrorPort;
                    if (mirrorPort = myFrame->mf_MirrorPort)
					{
                        struct MirrorTask* myMirror = MirrorOfFrame(PowerPCBase, mirrorPort, myFrame->mf_PPCTask);

                        if (!(myMirror))        //it has ended, and its port with it
                        {
                            FreeMsgFrame(PowerPCBase, myFrame);
                            break;
                        }
						if (myFrame->mf_Identifier != ID_T68K)
                        {
                            /* the PPC task is gone: nothing more is sent to it */
                            myMirror->mt_PPCTask = NULL;
                            if (myFrame->mf_Identifier == ID_FAIL)
                            {
                                myMirror->mt_Crashed = 1;
                            }
                        }
                        else
                        {
                            /* assign, keeping the mirror's port bit -- as
                             * Sonnet's MsgT68k does from the same place,
                             * powerpc.s:2536; see functions68k.c */
                            struct Task* sigTask = mirrorPort->mp_SigTask;
						    sigTask->tc_SigAlloc = myFrame->mf_Arg[0]
                                                 | (1 << (ULONG)mirrorPort->mp_SigBit);
						}
                        PutMsg(mirrorPort, &myFrame->mf_Message);
                    }
					else
					{
                        PutMsg(PowerPCBase->pp_MasterControl, &myFrame->mf_Message);
					}
					break;
				}
				case ID_FPPC:
				{
                    struct MsgPort* replyPort = myFrame->mf_Message.mn_ReplyPort;

                    if (!(MirrorOfFrame(PowerPCBase, replyPort, myFrame->mf_PPCTask)))
                    {
                        FreeMsgFrame(PowerPCBase, myFrame);     //the caller has ended: RunPPC's port, mt_Port
                        break;
                    }
					/* assign, keeping the caller's port bit -- Sonnet's
					 * MsgFPPC, powerpc.s:2546 */
					struct Task* sigTask = replyPort->mp_SigTask;
					sigTask->tc_SigAlloc = myFrame->mf_Arg[0]
					                     | (1 << (ULONG)replyPort->mp_SigBit);
					ReplyMsg(&myFrame->mf_Message);
					break;
				}
				case ID_XMSG:
				{
					struct MsgPort* xPort = (struct MsgPort*)myFrame->mf_Arg[0];
					struct Message* xMessage = (struct Message*)myFrame->mf_Arg[1];
					xMessage->mn_Node.ln_Name = (APTR)xMessage->mn_ReplyPort;
					xMessage->mn_ReplyPort = PowerPCBase->pp_MasterControl;
					FreeMsgFrame(PowerPCBase, myFrame);
					/*
					 * F6: THE RECEIVER SEES THE XMsg TYPE, NT_XMSGPPC, as on
					 * WarpOS, whose PutXMsg68K links the message without
					 * touching it (powerpc.s:6207-6212). exec's PutMsg sets
					 * NT_MESSAGE, so the type is put back before anyone sees
					 * the message: GortInt runs as an interrupt (libinit.c's
					 * server, and ZenInt's below), so no task or soft
					 * interrupt runs before it returns. myFreeXMsg
					 * (functions68k.c) reads it.
					 */
					PutMsg(xPort, xMessage);
					xMessage->mn_Node.ln_Type = NT_XMSGPPC;
					break;
				}
				case ID_SIG:
				{
					Signal((struct Task*)myFrame->mf_Arg[0], myFrame->mf_Signals);
					FreeMsgFrame(PowerPCBase, myFrame);
					break;
				}
				case ID_RX68:
				{
					struct Message* xMessage = (struct Message*)myFrame->mf_Arg[0];
					struct MsgPort* xPort = xMessage->mn_ReplyPort;
					FreeMsgFrame(PowerPCBase, myFrame);
					PutMsg(xPort, xMessage);
					break;
				}
				case ID_GETV:
				{
                    myFrame->mf_Arg[0] = *((volatile ULONG*)(myFrame->mf_Arg[1]));
#ifdef DEBUG
                    if (!(countDSI(myFrame->mf_Arg[1])))
                    {
                        myFrame->mf_Arg[0] = ERR_EMEM;
                    }
#endif
					myFrame->mf_Identifier = ID_DONE;
					FreeMsgFrame(PowerPCBase, myFrame);
					break;
				}
				case ID_PUTW:
				{
                    *((volatile ULONG*)(myFrame->mf_Arg[1])) = myFrame->mf_Arg[0];
					myFrame->mf_Identifier = ID_DONE;
#ifdef DEBUG
                    countDSI(myFrame->mf_Arg[1]);
#endif

					FreeMsgFrame(PowerPCBase, myFrame);
					break;
				}
				case ID_PUTH:
				{
                    *((volatile USHORT*)(myFrame->mf_Arg[1])) = (USHORT)myFrame->mf_Arg[0];
					myFrame->mf_Identifier = ID_DONE;
#ifdef DEBUG
                    countDSI(myFrame->mf_Arg[1]);
#endif
					FreeMsgFrame(PowerPCBase, myFrame);
					break;
				}
				case ID_PUTB:
				{
                    *((volatile UBYTE*)(myFrame->mf_Arg[1])) = (UBYTE)myFrame->mf_Arg[0];
					myFrame->mf_Identifier = ID_DONE;
#ifdef DEBUG
                    countDSI(myFrame->mf_Arg[1]);
#endif
					FreeMsgFrame(PowerPCBase, myFrame);
					break;
				}
				default:
				{
					PutMsg(PowerPCBase->pp_MasterControl, (struct Message*)myFrame);
                    break;
				}
			}
		}
    }
    /*
     * Q12: ALWAYS "NOT MINE", SO EXEC GOES ON DOWN THE INT2 CHAIN. GortInt
     * shares INT2 with the other cards' servers (the Radeon's vertical blank,
     * SCSI). A non-zero return ends exec's walk of the chain, so a server
     * behind GortInt was not called for an interrupt of its own that came
     * with the card's. Each server tests its own source, so going on costs a
     * few instructions. 17.13b's SonInt answers "handled" (powerpc.s:2351-2354);
     * the Radeon driver answers 0 for the same reason (its Interrupt.c:105-122).
     * flag still decides above whether the queue is drained. tests/int2scan.
     */
    gortBusy = 0;
    return 0;
}

/********************************************************************************************
*
*	VBLANK Interrupt that supports unreliable (for now) messaging from K1/M1
*
*********************************************************************************************/

FUNC68K ULONG ZenInt(APTR data __asm("a1"), APTR code __asm("a5"))
{

    struct PrivatePPCBase* PowerPCBase = (struct PrivatePPCBase*)myPPCBase;
    struct Custom* custom = (struct Custom*)CUSTOMBASE;

	ULONG configBase;
	ULONG pending;

    /* Q10: this blank interrupted GortInt, which drains the queue itself */
    if (gortBusy)
    {
        return 0;
    }

    /*
     * Q11 A: IS THE CARD'S MESSAGE INTERRUPT PENDING? The K1 and the PCI M1
     * post through OMR0, which sets OMISR[OM0I]. The PCIe M1 posts by setting
     * PEX_OMBCR[READY], which sets PEX_HISR[OMB] (MPC8315E RM, PDF p. 758)
     * and leaves OMISR clear, so the OMISR test found nothing pending at every
     * blank there and this server took any waiting message. A pending
     * interrupt is GortInt's; a waiting message is picked up here only when
     * none is pending, on all three cards. 17.15 had a PCIe test commented
     * out here, on PEX_OMBCR, whose READY stays set after a lost interrupt.
     * PEX_HISR_OMB is the 68k's view, as GortInt writes it.
     */
	configBase = PowerPCBase->pp_BridgeConfig;
	if (PowerPCBase->pp_DeviceID == DEVICE_MPC8314E)
	{
		pending = readmemL(configBase, IMMR_PEX_HISR) & PEX_HISR_OMB;
	}
	else
	{
		pending = readmemL(configBase, IMMR_OMISR) & IMMR_OMISR_OM0I;
	}

	if (!pending)
	{
		struct killFIFO* myFIFO = (struct killFIFO*)((ULONG)(PowerPCBase->pp_PPCMemBase + FIFO_END));
		if (myFIFO->kf_MIOPT != myFIFO->kf_MIOPH)
		{
            custom->intena = INTF_PORTS;
            data = (APTR)SUPERKEY;
			GortInt(data, code);
			custom->intena = INTF_SETCLR|INTF_INTEN|INTF_PORTS;
		}
	}
	return 0;
}

/********************************************************************************************
*
*	Functions that creates a message for the PPC
*
*********************************************************************************************/

/*
 * G1 D: THE FRAME COMES BACK AS IT WAS LEFT, NOT CLEARED. CreateMsgFrame below clears all 192
 * bytes with 48 writes over PCI, about 33 us a call on both cards (a 68k write to PPC RAM costs
 * 0.69 us: tests/rtbreak, 12 Nov 2026). A reply frame is filled by a copy of the request that
 * overwrites every byte, so the two reply sites, the ID_T68K handlers of functions68k.c and of
 * MirrorTask, take this one. 17.13b clears no frame it creates (powerpc.s:2780-2818, read 12
 * Nov): the clearing is this library's own and the other callers keep it.
 */
struct MsgFrame* CreateMsgFrameNoClear(struct PrivatePPCBase* PowerPCBase)
{
    struct ExecBase* SysBase = PowerPCBase->pp_PowerPCBase.PPC_SysLib;
    struct killFIFO* myFIFO = (struct killFIFO*)((ULONG)(PowerPCBase->pp_PPCMemBase + FIFO_END));
    ULONG msgFrame = NULL;

    /*
     * NEVER AN EMPTY READ (Q4, REVIEW-LIB.md). An empty inbound free list
     * reads 0xFFFF_FFFF from the Harrier's MIIQ (its manual, 3-105) and, by
     * the I2O convention, from the MPC107's IFQPR; Killer's software ring is
     * empty when kf_MIIFH == kf_MIIFT. That read was returned as a frame, and
     * the clear below wrote zeros from 0xFFFFFFFF through 0xBB -- AbsExecBase
     * and the vectors; a second one spun here for ever, as it equalled
     * kf_CreatePrevious. Now an empty read is retried, with interrupts let in
     * between, and never becomes kf_CreatePrevious. Every caller is a task.
     * 17.13b has no empty test either (powerpc.s:2780-2818): THIS DIVERGES,
     * rightly. WarpOS has no fixed ring (AllocJob, powerpc.s:4395).
     */
    Disable();

    while (1)
    {
        switch (PowerPCBase->pp_DeviceID)
        {
            case DEVICE_HARRIER:
            {
                msgFrame = readmemL(PowerPCBase->pp_BridgeMsgs, PMEP_MIIQ);
                break;
            }
            case DEVICE_MPC8343E:
            case DEVICE_MPC8314E:
            {
                /*
                 * G1 D: EACH RING POINTER IS READ ONCE (see GetMsgFrame): kf_MIIFT, the 68k's own,
                 * was read three times a call. 17.13b reads it once (powerpc.s:2796-2804).
                 */
                ULONG tail = myFIFO->kf_MIIFT;

                if (*((volatile ULONG*)&myFIFO->kf_MIIFH) == tail)
                {
                    msgFrame = 0xFFFFFFFF;              //Q4: empty; the PPC writes kf_MIIFH
                }
                else
                {
                    msgFrame = *((ULONG*)tail);
                    keepOrder();
                    myFIFO->kf_MIIFT = (tail + 4) & 0xffff3fff;
                }
                break;
            }
            case DEVICE_MPC107:
            {
                msgFrame = readmemL(PowerPCBase->pp_BridgeMsgs, MPC107_IFQPR);
                break;
            }
        }
        if (msgFrame == 0xFFFFFFFF)
        {
            Enable();               //Q4: empty; interrupts in while the PPC frees one
            Disable();
            continue;
        }
        if (msgFrame != myFIFO->kf_CreatePrevious)
        {
            myFIFO->kf_CreatePrevious = msgFrame;
            break;
        }
    }
    Enable();

    return (struct MsgFrame*)msgFrame;
}

/*
 * The same frame with every one of its 48 longwords cleared, for a caller that fills in a few
 * fields and sends it, so that the receiver finds the rest zero, as it always did: RunPPC's, the
 * cross frames, MasterControl's (each caller read 12 Nov).
 */
struct MsgFrame* CreateMsgFrame(struct PrivatePPCBase* PowerPCBase)
{
    ULONG msgFrame = (ULONG)CreateMsgFrameNoClear(PowerPCBase);

    if (msgFrame)
    {
        ULONG clearFrame = msgFrame;
        for (int i=0; i<48; i++)
        {
            *((ULONG*)(clearFrame)) = 0;
            clearFrame += 4;
        }
    }
    return (struct MsgFrame*)msgFrame;
}

/********************************************************************************************
*
*	Function that sends a message to the PPC and subsequently interrupts the PPC
*
*********************************************************************************************/

void SendMsgFrame(struct PrivatePPCBase* PowerPCBase, struct MsgFrame* msgFrame)
{
    struct ExecBase* SysBase = PowerPCBase->pp_PowerPCBase.PPC_SysLib;

    Disable();

    switch (PowerPCBase->pp_DeviceID)
    {
        case DEVICE_HARRIER:
        {
            writememL(PowerPCBase->pp_BridgeMsgs, PMEP_MIIQ, (ULONG)msgFrame);
            break;
        }

        case DEVICE_MPC8343E:
        case DEVICE_MPC8314E:
        {
            struct killFIFO* myFIFO = (struct killFIFO*)((ULONG)(PowerPCBase->pp_PPCMemBase + FIFO_END));

            ULONG head = myFIFO->kf_MIIPH;          //G1 D: once, the 68k's own pointer (17.13b: powerpc.s:2842-2849)

            keepOrder();
            *((ULONG*)head) = (ULONG)msgFrame;
            keepOrder();                            //the frame, its slot, the pointer that announces it
            myFIFO->kf_MIIPH = (head + 4) & 0xffff3fff;
            if (PowerPCBase->pp_DeviceID == DEVICE_MPC8343E)
            {
                writememL(PowerPCBase->pp_BridgeConfig, IMMR_IMR0, (ULONG)msgFrame);
            }
            else
            {
                writememL(PowerPCBase->pp_BridgeConfig, IMMR_PEX_IMBDR, (ULONG)msgFrame);
                writememL(PowerPCBase->pp_BridgeConfig, IMMR_PEX_IMBCR, swap32(PEX_IMBCR_READY));
            }
            break;
        }

        case DEVICE_MPC107:
        {
            writememL(PowerPCBase->pp_BridgeMsgs, MPC107_IFQPR, (ULONG)msgFrame);
            break;
        }

        default:
        {
            break;
        }
    }

    Enable();

    return;
}

/********************************************************************************************
*
*	Function that frees a message send to the 68K processor by the PPC
*
*********************************************************************************************/

void FreeMsgFrame(struct PrivatePPCBase* PowerPCBase, struct MsgFrame* msgFrame)
{
    struct ExecBase* SysBase = PowerPCBase->pp_PowerPCBase.PPC_SysLib;

    Disable();

    msgFrame->mf_Identifier = ID_FREE;

    switch (PowerPCBase->pp_DeviceID)
    {
        case DEVICE_HARRIER:
        {
            ULONG msgOffset = readmemL(PowerPCBase->pp_BridgeConfig, XCSR_MIOFH);
            /*
             * THE SLOT BEFORE THE HEAD (Q8, REVIEW-LIB.md): a PPC waiting for
             * MIOFH to move (Q4) pops the slot at once. 17.13b writes the slot
             * (powerpc.s:2891), then MIOFH (:2892); this had them reversed.
             */
            writememL(PowerPCBase->pp_PPCMemBase, msgOffset, (ULONG)msgFrame);
            writememL(PowerPCBase->pp_BridgeConfig, XCSR_MIOFH, (msgOffset + 4) & 0xffff3fff);
            break;
        }
        case DEVICE_MPC8343E:
        case DEVICE_MPC8314E:
        {
            struct killFIFO* myFIFO = (struct killFIFO*)((ULONG)(PowerPCBase->pp_PPCMemBase + FIFO_END));

            ULONG head = myFIFO->kf_MIOFH;          //G1 D: once, the 68k's own pointer (17.13b: powerpc.s:2897-2903)

            keepOrder();
            *((ULONG*)head) = (ULONG)msgFrame;
            keepOrder();                            //the frame, its slot, the pointer that announces it
            myFIFO->kf_MIOFH = (head + 4) & 0xffff3fff;
            break;
        }
        case DEVICE_MPC107:
        {
            writememL(PowerPCBase->pp_BridgeMsgs, MPC107_OFQPR, (ULONG)msgFrame);
            break;
        }
    }

    Enable();

    return;
}

/********************************************************************************************
*
*	Function that receives a message from the FIFO which was send to the 68K by the PPC
*
*********************************************************************************************/

struct MsgFrame* GetMsgFrame(struct PrivatePPCBase* PowerPCBase)
{
    struct ExecBase* SysBase = PowerPCBase->pp_PowerPCBase.PPC_SysLib;
    struct killFIFO* myFIFO = (struct killFIFO*)((ULONG)(PowerPCBase->pp_PPCMemBase + FIFO_END));
    ULONG msgFrame;

    Disable();

    while (1)
    {
        /*
         * EVERY PASS STARTS EMPTY (M1, REVIEW-LIB.md). The Harrier and Killer
         * arms leave msgFrame alone on an empty queue, and it was set to -1
         * once, before the loop: a pass that read a duplicate of
         * kf_GetPrevious and then found the queue empty kept the duplicate
         * and went round for ever, under Disable. 17.13b sets -1 on every
         * empty pass (powerpc.s:2937-2939, :2948-2950): THIS MATCHES. NO
         * COUNTERPART in WarpOS, which has no frame queues.
         */
        msgFrame = -1;

        switch (PowerPCBase->pp_DeviceID)
        {
            case DEVICE_HARRIER:
            {
                if (readmemL(PowerPCBase->pp_BridgeConfig, XCSR_MIOPT) ==
                    readmemL(PowerPCBase->pp_BridgeConfig, XCSR_MIOPH))
                {
                    break;
                }
                else
                {
                    ULONG msgOffset = readmemL(PowerPCBase->pp_BridgeConfig, XCSR_MIOPT);
                    msgFrame = readmemL(PowerPCBase->pp_PPCMemBase, msgOffset);
                    writememL(PowerPCBase->pp_BridgeConfig, XCSR_MIOPT, (msgOffset + 4) & 0xffff3fff);
                }
                break;
            }
            case DEVICE_MPC8343E:
            case DEVICE_MPC8314E:
            {
                /*
                 * G1 D: EACH RING POINTER IS READ ONCE. A field of this structure is a read over
                 * PCI, 0.98 us on the PCI M1 and 1.87 us on the PCIe M1 behind its adapter
                 * (tests/rtbreak, 12 Nov 2026), and the compiler does not merge them: kf_MIOPT
                 * was read three times a call. 17.13b reads it once (powerpc.s:2943-2957): this
                 * MATCHES it now. kf_MIOPT is the 68k's own, so one read is exact; kf_MIOPH is
                 * the PPC's and is read once, through a volatile access.
                 */
                ULONG tail = myFIFO->kf_MIOPT;

                if (tail == *((volatile ULONG*)&myFIFO->kf_MIOPH))
                {
                    break;
                }
                else
                {
                    msgFrame = *((ULONG*)tail);
                    keepOrder();
                    myFIFO->kf_MIOPT = (tail + 4) & 0xffff3fff;
                }
                break;
            }
            case DEVICE_MPC107:
            {
                msgFrame = readmemL(PowerPCBase->pp_BridgeMsgs, MPC107_OFQPR);
                break;
            }
        }
        if (msgFrame == -1)
        {
            break;
        }
        else if (msgFrame != myFIFO->kf_GetPrevious)
        {
            myFIFO->kf_GetPrevious = msgFrame;
            break;
        }
    }

    Enable();

    return (struct MsgFrame*)msgFrame;
}

