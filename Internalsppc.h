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


#include <exec/types.h>

struct timeval;

/*
 * THE THREE PPC HUNKS ARE COPIED TO OTHER ADDRESSES WITHOUT BEING RELOCATED (libinit.c), so every
 * function, static helpers included, needs one of these three, and code in one hunk never calls
 * code in another. checkppc.sh, run by the makefile, stops the build if either rule is broken.
 */
#define PPCFUNCTION __attribute__((section("functions")))
#define PPCKERNEL   __attribute__((section("kernel")))
#define PPCSETUP    __attribute__((section("setupppc")))

#ifdef __PPC__

/*
 * THE INLINE ASSEMBLY. Each of these is a full compiler barrier ("memory"), as the vbcc versions
 * were: vbcc treated them as function calls.
 */
#define PPCASM static inline __attribute__((always_inline, unused))

#define PPCASM_GET(name, insn) \
    PPCASM ULONG name(void) { ULONG res; __asm volatile (insn : "=r" (res) : : "memory"); return res; }
#define PPCASM_SET(name, insn) \
    PPCASM void name(ULONG value) { __asm volatile (insn : : "r" (value) : "memory"); }
#define PPCASM_ADR(name, insn) \
    PPCASM void name(ULONG address) { __asm volatile (insn : : "r" (address) : "memory"); }
#define PPCASM_NONE(name, insn) \
    PPCASM void name(void) { __asm volatile (insn : : : "memory"); }

PPCASM_NONE(illegal, ".long 0")                     //debug function

#endif  /* __PPC__ */

#define _LVOAllocVec32      -54
#define _LVOFreeVec32       -60
#define _LVOSprintF68K      -66
#define _LVOAllocVec        -684
#define _LVOAllocMem        -198
#define _LVOStricmp         -162
#define _LVOInsertPPC       -402
#define _LVOFindNamePPC     -444
#define _LVOSystemStart     -870
#define _LVOStartTask       -876
#define _LVOEndTask         -882

#undef TASKPPCB_ATOMIC      //TasksPPC.h is wrong. See TasksPPC.i
#undef TASKPPCF_ATOMIC
#define TASKPPCB_EMULATOR   4
#define TASKPPCB_ATOMIC     5
#define TASKPPCB_ASYNC68K   12      //Q1: an async Run68K is out, WaitFor68K collects it
#define TASKPPCB_DELETED    13      //W3: DeleteTaskPPC has torn this task down
#define TASKPPCB_CREATORPPC 14
#define TASKPPCB_CRASHED    15
#define TASKPPCF_EMULATOR   (1L<<4)
#define TASKPPCF_ATOMIC     (1L<<5)
#define TASKPPCF_ASYNC68K   (1L<<12)
#define TASKPPCF_DELETED    (1L<<13)
#define TASKPPCF_CREATORPPC (1L<<14)
#define TASKPPCF_CRASHED    (1L<<15)

void        Reset  (void);
ULONG   GetExcTable(void);
ULONG   GetVecEntry(void);

#ifdef __PPC__

/* "sc": the kernel's VEC_SYSTEMCALL arm takes r3 and answers in r3 (KSystemCall). */
PPCASM ULONG SystemCall(APTR sc)
{
    register ULONG r3 __asm("r3") = (ULONG)sc;

    __asm volatile ("sc" : "+r" (r3) : : "r0", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "r12",
                    "ctr", "lr", "xer", "cr0", "cr1", "cr5", "cr6", "cr7", "memory");
    return r3;
}

PPCASM ULONG getLeadZ(ULONG value)
{
    ULONG res;

    __asm ("cntlzw %0,%1" : "=r" (res) : "r" (value));
    return res;
}

PPCASM_GET(getPVR,      "mfpvr %0")
#ifdef G4_EARLY_VEC
/* THE EARLY-VEC TEST BUILD (build.ps1 -G4EarlyVec; FIXES.md "THE EARLY-VEC
 * VARIANT", 29 Oct 2026). vor v0,v0,v0 as a raw word, so it needs no AltiVec
 * mnemonics from the assembler. It changes nothing, and with VEC still off it
 * takes the AltiVec Unavailable exception: the per-task switch-on, at a place
 * of the library's choosing. 7400/7410 ONLY. */
PPCASM_NONE(vecProbe,   ".long 0x10000484")
#endif
PPCASM_GET(getSDR1,     "mfsdr1 %0")
PPCASM_SET(setSDR1,     "mtsdr1 %0")
PPCASM_SET(setIABR,     "mtspr 1010,%0")
PPCASM_SET(setDABR,     "mtspr 1013,%0")
PPCASM_SET(setSPRG0,    "mtsprg0 %0")
PPCASM_SET(setSRR0,     "mtsrr0 %0")
PPCASM_SET(setSRR1,     "mtsrr1 %0")
PPCASM_SET(setMSR,      "sync\n\tmtmsr %0\n\tisync\n\tsync")
PPCASM_GET(getMSR,      "mfmsr %0")
PPCASM_GET(getHID0,     "mfspr %0,1008")
PPCASM_GET(getHID1,     "mfspr %0,1009")
PPCASM_SET(setHID0,     "sync\n\tmtspr 1008,%0\n\tsync\n\tisync")

PPCASM void setSRIn(ULONG keyVal, ULONG segVal)
{
    __asm volatile ("mtsrin %0,%1" : : "r" (keyVal), "r" (segVal) : "memory");
}

PPCASM ULONG getSRIn(ULONG address)
{
    ULONG res;

    __asm volatile ("mfsrin %0,%1" : "=r" (res) : "r" (address) : "memory");
    return res;
}

//C4, C6: flash invalidate of an L1 cache that is ENABLED in hid0 (the e300 invalidates only an enabled cache).
//The bit (HID0 DCFI 0x400, ICFI 0x800, both 0xc00) is set and cleared by two consecutive mtspr, as the e300
//manuals say (MPC8349EA RM Table 7-2; MPC8315ERM Table 7-3). It discards modified lines without writing them back.
PPCASM void flashInv(ULONG hid0, ULONG bits)
{
    __asm volatile ("sync\n\tmtspr 1008,%0\n\tmtspr 1008,%1\n\tsync\n\tisync"
                    : : "r" (hid0 | bits), "r" (hid0) : "memory");
}
#define flashInvD(hid0)     flashInv((hid0), 0x400)
#define flashInvI(hid0)     flashInv((hid0), 0x800)
#define flashInvDI(hid0)    flashInv((hid0), 0xc00)

PPCASM_SET(setDEC,      "mtdec %0")
PPCASM_GET(getDEC,      "mfdec %0")
PPCASM_GET(getTBU,      "mftbu %0")
PPCASM_GET(getTBL,      "mftbl %0")
PPCASM_GET(getL2CR,     "mfspr %0,1017")
PPCASM_SET(setL2CR,     "mtspr 1017,%0\n\tsync")
PPCASM_NONE(tlbSync,    "tlbsync")
PPCASM_ADR(tlbIe,       "tlbie %0")
PPCASM_GET(getR1,       "mr %0,1")
PPCASM_GET(getR2,       "mr %0,2")
PPCASM_SET(storeR2,     "mr 2,%0")
PPCASM_ADR(dFlush,      "dcbf 0,%0")
PPCASM_ADR(iInval,      "icbi 0,%0")
PPCASM_ADR(dInval,      "dcbi 0,%0")
PPCASM_ADR(dZero,       "dcbz 0,%0")                //clears the whole 32-byte line
PPCASM_GET(getL2State,  "mfspr %0,1017")
PPCASM_SET(setL2State,  "mtspr 1017,%0\n\tsync")
PPCASM_NONE(sync,       "sync")
PPCASM_NONE(isync,      "isync")
PPCASM_NONE(mSync,      "sync\n\tisync")
PPCASM_NONE(TaskHalt,   "b .")
PPCASM_NONE(keepOrder,  "")                         //the stores before it stay before the stores after it

PPCASM void delayLoop(ULONG count)                  //count turns of the two instructions vbcc made of such a loop
{
    __asm volatile ("1:\taddic. %0,%0,-1\n\tbne 1b" : "+r" (count) : : "xer", "cr0", "memory");
}

/* The illegal instruction ends in CommonExcError, which prints the registers: the error is in r0 and r3. */
PPCASM void HaltError(ULONG error)
{
    register ULONG r3 __asm("r3") = error;

    __asm volatile ("mr 0,%0\n\t.long 0" : : "r" (r3) : "r0", "memory");
}

PPCASM void loadWord(ULONG address)                 //to bypass optimizations
{
    ULONG res;

    __asm volatile ("lwz %0,0(%1)" : "=r" (res) : "b" (address) : "memory");
}

PPCASM ULONG roll(ULONG value, ULONG shift)         //F2: by the register; rlwinm took "r4" as the number 4
{
    ULONG res;

    __asm ("rlwnm %0,%1,%2,0,31" : "=r" (res) : "r" (value), "r" (shift));
    return res;
}

#define PPCASM_LOAD(name, insn) \
    PPCASM ULONG name(ULONG base, ULONG offset) \
    { ULONG res; __asm volatile (insn " %0,%1,%2" : "=r" (res) : "b" (base), "r" (offset) : "memory"); return res; }
#define PPCASM_STORE(name, insn) \
    PPCASM void name(ULONG base, ULONG offset, LONG value) \
    { __asm volatile (insn " %2,%0,%1" : : "b" (base), "r" (offset), "r" (value) : "memory"); }

PPCASM_LOAD(loadPCI,            "lwbrx")
PPCASM_LOAD(loadPCI16,          "lhbrx")
PPCASM_STORE(storePCI,          "stwbrx")
PPCASM_STORE(storePCI16,        "sthbrx")
PPCASM_STORE(storePCI8,         "stbx")
PPCASM_LOAD(readmemLongPPC,     "lwzx")
PPCASM_STORE(writememLongPPC,   "stwx")

/*
 * THE BATs, by SPR number: 528 + 2n = IBATnU, 529 + 2n = IBATnL, 536 + 2n = DBATnU, 537 + 2n = DBATnL.
 *
 * mvfrBATn and mvtoBATn: the four words of a BATArray are IBATnU, IBATnL, DBATnU and DBATnL, in that
 * order, as WarpOS writes a BAT (BATSetup, powerpc.p:588-625). S7, REVIEW-LIB.md: the four mvtoBATn
 * wrote IBATnU four times and left the other three registers as they were. Reached only through
 * MoveToBAT, GetBATs and StoreBATs, whose caller is myChangeMMU's draft behind its stub (17.13b's
 * ChangeMMU is a stub too, ppcfunctions.p:8165).
 */
#define PPCASM_BAT(n) \
    PPCASM void setBAT##n(ULONG ibatl, ULONG ibatu, ULONG dbatl, ULONG dbatu) \
    { \
        __asm volatile ("mtspr 529+2*" #n ",%0\n\tmtspr 528+2*" #n ",%1\n\t" \
                        "mtspr 537+2*" #n ",%2\n\tmtspr 536+2*" #n ",%3" \
                        : : "r" (ibatl), "r" (ibatu), "r" (dbatl), "r" (dbatu) : "memory"); \
    } \
    PPCASM void mvfrBAT##n(struct BATArray* bat) \
    { \
        ULONG tmp; \
        __asm volatile ("mfspr %0,528+2*" #n "\n\tstw %0,0(%1)\n\tmfspr %0,529+2*" #n "\n\tstw %0,4(%1)\n\t" \
                        "mfspr %0,536+2*" #n "\n\tstw %0,8(%1)\n\tmfspr %0,537+2*" #n "\n\tstw %0,12(%1)" \
                        : "=&r" (tmp) : "b" (bat) : "memory"); \
    } \
    PPCASM void mvtoBAT##n(struct BATArray* bat) \
    { \
        ULONG tmp; \
        __asm volatile ("lwz %0,0(%1)\n\tmtspr 528+2*" #n ",%0\n\tlwz %0,4(%1)\n\tmtspr 529+2*" #n ",%0\n\t" \
                        "lwz %0,8(%1)\n\tmtspr 536+2*" #n ",%0\n\tlwz %0,12(%1)\n\tmtspr 537+2*" #n ",%0" \
                        : "=&r" (tmp) : "b" (bat) : "memory"); \
    }

PPCASM_BAT(0)
PPCASM_BAT(1)
PPCASM_BAT(2)
PPCASM_BAT(3)

PPCASM void mulInt64(struct UInt64* myint64, ULONG value1, ULONG value2)
{
    ULONG high, low;

    __asm ("mullw %1,%2,%3\n\tmulhw %0,%2,%3" : "=&r" (high), "=&r" (low) : "r" (value1), "r" (value2));
    myint64->ui_Low  = low;
    myint64->ui_High = high;
}

/*
 * A CALL OUT OF THE LIBRARY, into code this file's compiler did not make: an exception handler, a
 * task hook, a snoop function, a RawDoFmtPPC putchproc, or a function reached through the LVO table.
 *
 * gcc's frames are SVR4 frames: the word at 4(r1) is free for the callee's link register, and the
 * caller's own variables start at 8(r1). A WarpOS function keeps its link register at 8(r1) of its
 * CALLER's frame and may store its arguments from 24(r1) on (powerpc.p:11, LINKAREASIZE; vbcc and
 * StormC do the same), so called directly it would overwrite the variables of a gcc function.
 * CallExternal puts a 64-byte area for it below the frame.
 *
 * toc goes to r2 as WarpOS's convention has it, and the library's own r2 is put back. The whole
 * condition register counts as changed, for hand-written code that does not keep cr2-cr4.
 */
PPCASM ULONG CallExternal(APTR code, ULONG toc, ULONG arg1, ULONG arg2, ULONG arg3, ULONG arg4)
{
    register ULONG r3  __asm("r3")  = arg1;
    register ULONG r4  __asm("r4")  = arg2;
    register ULONG r5  __asm("r5")  = arg3;
    register ULONG r6  __asm("r6")  = arg4;
    register ULONG r11 __asm("r11") = toc;
    register APTR  r12 __asm("r12") = code;

    __asm volatile ("stwu 1,-64(1)\n\t"
                    "stw 2,56(1)\n\t"
                    "mr 2,11\n\t"
                    "mtctr 12\n\t"
                    "bctrl\n\t"
                    "lwz 2,56(1)\n\t"
                    "addi 1,1,64"
                    : "+r" (r3), "+r" (r4), "+r" (r5), "+r" (r6), "+r" (r11), "+r" (r12)
                    : : "r0", "r7", "r8", "r9", "r10", "ctr", "lr", "xer",
                    "cr0", "cr1", "cr2", "cr3", "cr4", "cr5", "cr6", "cr7", "memory");
    return r3;
}

/* a RawDoFmtPPC putchproc: the data and the character in, the new data out; the caller's TOC stays in r2 */
#define CallPutCh(proc, data, character) \
    ((APTR)CallExternal((APTR)(proc), getR2(), (ULONG)(data), (ULONG)(character), 0, 0))

/* The functions of this library that its kernel and setup hunks reach through the LVO table. */
#define CallLVO(lvo, arg1, arg2, arg3) \
    CallExternal((APTR)*((ULONG*)((ULONG)PowerPCBase + (lvo) + 2)), getR2(), (ULONG)PowerPCBase, (arg1), (arg2), (arg3))

#define AddTailPPC(list, node)          ((void)CallLVO(-414, (ULONG)(list), (ULONG)(node), 0))
#define RemovePPC(node)                 ((void)CallLVO(-420, (ULONG)(node), 0, 0))
#define RemHeadPPC(list)                ((struct Node*)CallLVO(-426, (ULONG)(list), 0, 0))
#define EnqueuePPC(list, node)          ((void)CallLVO(-438, (ULONG)(list), (ULONG)(node), 0))
#define CopyMemPPC(source, dest, size)  ((void)CallLVO(-660, (ULONG)(source), (ULONG)(dest), (ULONG)(size)))
#define NewListPPC(list)                ((void)CallLVO(-774, (ULONG)(list), 0, 0))

#endif  /* __PPC__ */

LONG myRun68K(struct PrivatePPCBase* PowerPCBase, struct PPCArgs* PPStruct);
LONG myCRun68K(struct PrivatePPCBase* PowerPCBase, struct PPCArgs* PPStruct);
LONG myWaitFor68K(struct PrivatePPCBase* PowerPCBase, struct PPCArgs* PPStruct);
LONG myWaitFor68KLVO(struct PrivatePPCBase* PowerPCBase, struct PPCArgs* PPStruct);
VOID mySPrintF(struct PrivatePPCBase* PowerPCBase, STRPTR Formatstring, APTR Values);
APTR myAllocVecPPC(struct PrivatePPCBase* PowerPCBase, ULONG size, ULONG flags, ULONG align);
LONG myFreeVecPPC(struct PrivatePPCBase* PowerPCBase, APTR memblock);
struct TaskPPC* myCreateTaskPPC(struct PrivatePPCBase* PowerPCBase, struct TagItem* taglist);
VOID myDeleteTaskPPC(struct PrivatePPCBase* PowerPCBase, struct TaskPPC* PPCtask);
struct TaskPPC* myFindTaskPPC(struct PrivatePPCBase* PowerPCBase, STRPTR name);
LONG myInitSemaphorePPC(struct PrivatePPCBase* PowerPCBase, struct SignalSemaphorePPC* SemaphorePPC);
VOID myFreeSemaphorePPC(struct PrivatePPCBase* PowerPCBase, struct SignalSemaphorePPC* SemaphorePPC);
LONG myAddSemaphorePPC(struct PrivatePPCBase* PowerPCBase, struct SignalSemaphorePPC* SemaphorePPC);
VOID myRemSemaphorePPC(struct PrivatePPCBase* PowerPCBase, struct SignalSemaphorePPC* SemaphorePPC);
VOID myObtainSemaphorePPC(struct PrivatePPCBase* PowerPCBase, struct SignalSemaphorePPC* SemaphorePPC);
LONG myAttemptSemaphorePPC(struct PrivatePPCBase* PowerPCBase, struct SignalSemaphorePPC* SemaphorePPC);
VOID myReleaseSemaphorePPC(struct PrivatePPCBase* PowerPCBase, struct SignalSemaphorePPC* SemaphorePPC);
struct SignalSemaphorePPC* myFindSemaphorePPC(struct PrivatePPCBase* PowerPCBase, STRPTR name);
VOID myInsertPPC(struct PrivatePPCBase* PowerPCBase, struct List* list, struct Node* node, struct Node* pred);
VOID myAddHeadPPC(struct PrivatePPCBase* PowerPCBase, struct List* list, struct Node* node);
VOID myAddTailPPC(struct PrivatePPCBase* PowerPCBase, struct List* list, struct Node* node);
VOID myRemovePPC(struct PrivatePPCBase* PowerPCBase, struct Node* node);
struct Node* myRemHeadPPC(struct PrivatePPCBase* PowerPCBase, struct List* list);
struct Node* myRemTailPPC(struct PrivatePPCBase* PowerPCBase, struct List* list);
VOID myEnqueuePPC(struct PrivatePPCBase* PowerPCBase, struct List* list, struct Node* node);
struct Node* myFindNamePPC(struct PrivatePPCBase* PowerPCBase, struct List* list, STRPTR name);
struct TagItem* myFindTagItemPPC(struct PrivatePPCBase* PowerPCBase, ULONG value, struct TagItem* taglist);
ULONG myGetTagDataPPC(struct PrivatePPCBase* PowerPCBase, ULONG tagvalue, ULONG tagdefault, struct TagItem* taglist);
struct TagItem* myNextTagItemPPC(struct PrivatePPCBase* PowerPCBase, struct TagItem** tagitem);
LONG myAllocSignalPPC(struct PrivatePPCBase* PowerPCBase, LONG signum);
VOID myFreeSignalPPC(struct PrivatePPCBase* PowerPCBase, LONG signum);
ULONG mySetSignalPPC(struct PrivatePPCBase* PowerPCBase, ULONG signals, ULONG mask);
VOID mySignalPPC(struct PrivatePPCBase* PowerPCBase, struct TaskPPC* task, ULONG signals);
ULONG myWaitPPC(struct PrivatePPCBase* PowerPCBase, ULONG signals);
LONG mySetTaskPriPPC(struct PrivatePPCBase* PowerPCBase, struct TaskPPC* task, LONG pri);
VOID mySignal68K(struct PrivatePPCBase* PowerPCBase, struct Task* task, ULONG signals);
VOID mySetCache(struct PrivatePPCBase* PowerPCBase, ULONG flags, APTR start, ULONG length);
VOID KSetCache(struct PrivatePPCBase* PowerPCBase, ULONG flags, APTR start, ULONG length);
APTR mySetExcHandler(struct PrivatePPCBase* PowerPCBase, struct TagItem* taglist);
VOID myRemExcHandler(struct PrivatePPCBase* PowerPCBase, APTR xlock);
ULONG mySuper(struct PrivatePPCBase* PowerPCBase);
VOID myUser(struct PrivatePPCBase* PowerPCBase, ULONG key);
ULONG mySetHardware(struct PrivatePPCBase* PowerPCBase, ULONG flags, APTR param);
VOID myModifyFPExc(struct PrivatePPCBase* PowerPCBase, ULONG fpflags);
ULONG myWaitTime(struct PrivatePPCBase* PowerPCBase, ULONG signals, ULONG time);
struct TaskPtr* myLockTaskList(struct PrivatePPCBase* PowerPCBase);
VOID myUnLockTaskList(struct PrivatePPCBase* PowerPCBase);
VOID mySetExcMMU(struct PrivatePPCBase* PowerPCBase);
VOID myClearExcMMU(struct PrivatePPCBase* PowerPCBase);
VOID myChangeMMU(struct PrivatePPCBase* PowerPCBase, ULONG mode);
VOID myGetInfo(struct PrivatePPCBase* PowerPCBase, struct TagItem* taglist);
struct MsgPortPPC* myCreateMsgPortPPC(struct PrivatePPCBase* PowerPCBase);
VOID myDeleteMsgPortPPC(struct PrivatePPCBase* PowerPCBase, struct MsgPortPPC* port);
VOID myAddPortPPC(struct PrivatePPCBase* PowerPCBase, struct MsgPortPPC* port);
VOID myRemPortPPC(struct PrivatePPCBase* PowerPCBase, struct MsgPortPPC* port);
struct MsgPortPPC* myFindPortPPC(struct PrivatePPCBase* PowerPCBase, STRPTR port);
struct Message* myWaitPortPPC(struct PrivatePPCBase* PowerPCBase, struct MsgPortPPC* port);
VOID myPutMsgPPC(struct PrivatePPCBase* PowerPCBase, struct MsgPortPPC* port, struct Message* message);
struct Message* myGetMsgPPC(struct PrivatePPCBase* PowerPCBase, struct MsgPortPPC* port);
VOID myReplyMsgPPC(struct PrivatePPCBase* PowerPCBase, struct Message* message);
VOID myFreeAllMem(struct PrivatePPCBase* PowerPCBase);
VOID myCopyMemPPC(struct PrivatePPCBase* PowerPCBase, APTR source, APTR dest, ULONG size);
VOID CopyMemQuickPPC(struct PrivatePPCBase* PowerPCBase, APTR source, APTR dest, ULONG size);
VOID CopyMemQuickVMX(struct PrivatePPCBase* PowerPCBase, APTR source, APTR dest, ULONG size);
VOID CopyMemAltivec(APTR dest, APTR source, ULONG size);
struct Message* myAllocXMsgPPC(struct PrivatePPCBase* PowerPCBase, ULONG length, struct MsgPortPPC* port);
VOID myFreeXMsgPPC(struct PrivatePPCBase* PowerPCBase, struct Message* message);
VOID myPutXMsgPPC(struct PrivatePPCBase* PowerPCBase, struct MsgPort* port, struct Message* message);
VOID myGetSysTimePPC(struct PrivatePPCBase* PowerPCBase, struct timeval* timeval);
VOID myAddTimePPC(struct PrivatePPCBase* PowerPCBase, struct timeval* dest, struct timeval* source);
VOID mySubTimePPC(struct PrivatePPCBase* PowerPCBase, struct timeval* dest, struct timeval* source);
LONG myCmpTimePPC(struct PrivatePPCBase* PowerPCBase, struct timeval* dest, struct timeval* source);
struct MsgPortPPC* mySetReplyPortPPC(struct PrivatePPCBase* PowerPCBase, struct Message* message, struct MsgPortPPC* port);
ULONG mySnoopTask(struct PrivatePPCBase* PowerPCBase, struct TagItem* taglist);
VOID myEndSnoopTask(struct PrivatePPCBase* PowerPCBase, ULONG id);
VOID myGetHALInfo(struct PrivatePPCBase* PowerPCBase, struct TagItem* taglist);
VOID mySetScheduling(struct PrivatePPCBase* PowerPCBase, struct TagItem* taglist);
struct TaskPPC* myFindTaskByID(struct PrivatePPCBase* PowerPCBase, LONG id);
LONG mySetNiceValue(struct PrivatePPCBase* PowerPCBase, struct TaskPPC* task, LONG nice);
LONG myTrySemaphorePPC(struct PrivatePPCBase* PowerPCBase, struct SignalSemaphorePPC* SemaphorePPC, ULONG timeout);
VOID myNewListPPC(struct PrivatePPCBase* PowerPCBase, struct List* list);

/* warp.library LVOs, called with WarpBase in r3 rather than PowerPCBase.
 * See the block at the end of functionsppc.c. */
ULONG myCalcTableSize(struct WarpBase* WarpBase, ULONG size);
VOID  myAddAddrSpace(struct WarpBase* WarpBase, APTR pageTable,
                     ULONG start, ULONG end, ULONG physAddr,
                     ULONG protMode, ULONG cacheMode,
                     ULONG tableSize);
VOID  myRemoveAddrSpace(struct WarpBase* WarpBase, APTR pageTable,
                        ULONG start, ULONG end, ULONG tableSize,
                        ULONG vSpace);
ULONG myReadRC(struct WarpBase* WarpBase, APTR pageTable,
               ULONG tableSize, APTR logicalAddr, ULONG vSpace);
ULONG mySetExceptPPC(struct PrivatePPCBase* PowerPCBase, ULONG signals, ULONG mask, ULONG flag);
VOID myObtainSemaphoreSharedPPC(struct PrivatePPCBase* PowerPCBase, struct SignalSemaphorePPC* SemaphorePPC);
LONG myAttemptSemaphoreSharedPPC(struct PrivatePPCBase* PowerPCBase, struct SignalSemaphorePPC* SemaphorePPC);
VOID myProcurePPC(struct PrivatePPCBase* PowerPCBase, struct SignalSemaphorePPC* SemaphorePPC, struct SemaphoreMessage* SemaphoreMessage);
VOID myVacatePPC(struct PrivatePPCBase* PowerPCBase, struct SignalSemaphorePPC* SemaphorePPC, struct SemaphoreMessage* SemaphoreMessage);
VOID myCauseInterrupt(struct PrivatePPCBase* PowerPCBase);
APTR myCreatePoolPPC(struct PrivatePPCBase* PowerPCBase, ULONG flags, ULONG puddle_size, ULONG trehs_size);
VOID myDeletePoolPPC(struct PrivatePPCBase* PowerPCBase, APTR poolheader);
APTR myAllocPooledPPC(struct PrivatePPCBase* PowerPCBase,APTR poolheader, ULONG size);
VOID myFreePooledPPC(struct PrivatePPCBase* PowerPCBase, APTR poolheader, APTR ptr, ULONG size);
APTR myRawDoFmtPPC(struct PrivatePPCBase* PowerPCBase, STRPTR formatstring, APTR datastream, APTR (*putchproc)(), APTR putchdata);
LONG myPutPublicMsgPPC(struct PrivatePPCBase* PowerPCBase, STRPTR portname, struct Message* message);
LONG myAddUniquePortPPC(struct PrivatePPCBase* PowerPCBase, struct MsgPortPPC* port);
LONG myAddUniqueSemaphorePPC(struct PrivatePPCBase* PowerPCBase, struct SignalSemaphorePPC* SemaphorePPC);
BOOL myIsExceptionMode(struct PrivatePPCBase* PowerPCBase);
VOID myAllocPrivateMem(void);
VOID myFreePrivateMem(void);
VOID myResetPPC(void);
LONG myChangeStack(struct PrivatePPCBase* PowerPCBase, ULONG NewStackSize);     //E4: CHSTACK_SUCCESS/CHSTACK_NOMEM, as WarpOS's r3 status
ULONG myRun68KLowLevel(struct PrivatePPCBase* PowerPCBase, ULONG Code, LONG Offset, ULONG a0, ULONG a1, ULONG d0, ULONG d1);
VOID printDebug(struct PrivatePPCBase* PowerPCBase, struct DebugArgs* args);
APTR AllocVec68K(struct PrivatePPCBase* PowerPCBase, ULONG size, ULONG flags);
VOID FreeVec68K(struct PrivatePPCBase* PowerPCBase, APTR memBlock);
LONG LockMutexPPC(ULONG mutex);
VOID FreeMutexPPC(ULONG mutex);
ULONG CheckExcSignal(struct PrivatePPCBase* PowerPCBase, struct TaskPPC* myTask, ULONG signal);
VOID GetBATs(struct PrivatePPCBase* PowerPCBase, struct TaskPPC* task);
VOID StoreBATs(struct PrivatePPCBase* PowerPCBase, struct TaskPPC* task);
VOID MoveToBAT(ULONG BATnumber, struct BATArray* batArray);
VOID MoveFromBAT(ULONG BATnumber, struct BATArray* batArray);
struct MsgFrame* CreateMsgFramePPC(struct PrivatePPCBase* PowerPCBase);
struct MsgFrame* GetMsgFramePPC(struct PrivatePPCBase* PowerPCBase);
VOID SendMsgFramePPC(struct PrivatePPCBase* PowerPCBase, struct MsgFrame* msgFrame);
VOID FreeMsgFramePPC(struct PrivatePPCBase* PowerPCBase, struct MsgFrame* msgFrame);
struct MsgFrame* KCreateMsgFramePPC(struct PrivatePPCBase* PowerPCBase);
struct MsgFrame* KGetMsgFramePPC(struct PrivatePPCBase* PowerPCBase);
VOID KSendMsgFramePPC(struct PrivatePPCBase* PowerPCBase, struct MsgFrame* msgFrame);
VOID KFreeMsgFramePPC(struct PrivatePPCBase* PowerPCBase, struct MsgFrame* msgFrame);
ULONG KSystemCall(struct PrivatePPCBase* PowerPCBase, struct SysCall* sc);   /* kernel.c; libinit.c stores its address */
ULONG KCachedLine(struct PrivatePPCBase* PowerPCBase, ULONG line);           /* kernel.c: may the PPC cache this line? (C2) */
ULONG KICachedLine(struct PrivatePPCBase* PowerPCBase, ULONG line);          /* kernel.c: may its instruction cache? (BAT3) */
ULONG CallKernel(struct PrivatePPCBase* PowerPCBase, struct SysCall* sc);    /* supportppc.c: "sc", or KSystemCall in a handler */
LONG StricmpPPC(STRPTR string1, STRPTR string2);
VOID CauseDECInterrupt(struct PrivatePPCBase* PowerPCBase);
VOID MergeIntMsgs(struct PrivatePPCBase* PowerPCBase, struct MsgPortPPC* port);
VOID InsertOnPri(struct PrivatePPCBase* PowerPCBase, struct List* list, struct TaskPPC* myTask);
VOID HandleMsgs(struct PrivatePPCBase* PowerPCBase);
VOID HandleDeferred(struct PrivatePPCBase* PowerPCBase);
VOID SwitchPPC(struct PrivatePPCBase* PowerPCBase, struct iframe* iframe);
void TaskCheck(struct PrivatePPCBase* PowerPCBase);
VOID SystemStart(struct PrivatePPCBase* PowerPCBase);
void DispatchPPC(struct PrivatePPCBase* PowerPCBase, struct MsgFrame* newtask);
void StartTask(struct PrivatePPCBase* PowerPCBase, struct MsgFrame* myFrame);
void KillTask(struct PrivatePPCBase* PowerPCBase, struct MsgFrame* myFrame);
ULONG CommonExcHandler(struct PrivatePPCBase* PowerPCBase, struct iframe* iframe, struct List* excList);
void CommonExcError(struct PrivatePPCBase* PowerPCBase, struct iframe* iframe);
VOID CPUStats(struct PrivatePPCBase* PowerPCBase);
VOID FlushDCache(struct PrivatePPCBase* PowerPCBase, ULONG withL2);
VOID L2InvWait(VOID);
VOID EndTask(VOID);
ULONG GetLen(STRPTR string);
STRPTR CopyStr(APTR source, APTR dest);
ULONG SmallExcHandler(struct ExcData* data, struct iframe* iframe);
ULONG DoAlign(struct iframe* iframe, ULONG SRR0);
ULONG DoDataStore(struct iframe* iframe, ULONG SRR0, struct DataMsg* data);
ULONG FinDataStore(ULONG value, struct iframe* iframe, ULONG SRR0, struct DataMsg* data);
VOID SwapStack(ULONG oldspupper, ULONG newspupper);
APTR AllocatePPC(struct PrivatePPCBase* PowerPCBase, struct MemHeader* memHeader, ULONG byteSize, ULONG flags);
ULONG DeallocatePPC(struct PrivatePPCBase* PowerPCBase, struct MemHeader* memHeader, APTR memoryBlock, ULONG byteSize);
VOID PerformPad(struct RDFData* rdfData, ULONG flag, APTR (*putchproc)(), LONG prependNum);
VOID MakeHex(struct RDFData* rdfData, ULONG flag, LONG value);
VOID MakeDecimal(struct RDFData* rdfData, BOOL sign, LONG value);
LONG AdjustParam(struct RDFData* rdfData, ULONG flag);
LONG AdjustParamInt(struct RDFData* rdfData);
ULONG getNum(struct RDFData* rdfData);
VOID SetFPExc(VOID);
VOID FinalCalc(ULONG counter, ULONG tbu, ULONG tbl, ULONG value1, ULONG value2, struct WaitTime* myWait);
ULONG Calculator(ULONG value1, ULONG value2, ULONG value3);
VOID FreeAllExcMem(struct PrivatePPCBase* PowerPCBase, struct ExcInfo* excInfo);
VOID AddExcList(struct PrivatePPCBase* PowerPCBase, struct ExcInfo* excInfo, struct ExcData* newData, ULONG* currExc, ULONG flag);
VOID LinkExcList(struct PrivatePPCBase* PowerPCBase, struct ExcInfo* excInfo);
VOID FPE_Enable(ULONG value);
VOID FPE_Disable(ULONG value);
VOID ForbidPPC(struct PrivatePPCBase* PowerPCBase);
VOID PermitPPC(struct PrivatePPCBase* PowerPCBase);
VOID RunCPP(struct iframe* frame, ULONG Code, APTR args);
VOID SetupRunPPC(struct PrivatePPCBase* PowerPCBase, struct MsgFrame* myFrame);
VOID FlushICache(VOID);
ULONG* GetDecTable(VOID);
ULONG* GetNiceTable(VOID);
ULONG SuperTrap(VOID);                  /* supportppc.s: Super()'s trap, warp.p:803-807 */
VOID  SuperLocation(VOID);              /* supportppc.s: the trapping mfpvr; kernel.c compares
                                         * SRR0 with its ADDRESS -- never called */
VOID  NiceTable(VOID);                  /* supportppc.s: the NICE weighting table, 41 longwords --
                                         * a data label, only its ADDRESS is taken (libinit.c) */
ULONG* getTableFX(VOID);
ULONG* getTable100(VOID);
ULONG* getTable66(VOID);
ULONG* getTableVGer(VOID);              /* S6: the MPC7450's PLL table (setupppc.s), 17.13b's .PLL_CFG_VGER */
/* S8: finds the size of an external L2 by function. scratch: a block of L2_SCRATCH_BYTES, 32-byte aligned, that is
 * free; cz: filled with the L2SIZ bits and the size in 256-byte lines; l2Setting: the L2CR bits that are not the
 * size (clock, RAM type), without E, I, test support or data-only; allow2M: 1 on a 7400 or 7410. Returns with the
 * L2 disabled and flushed, its size bits NOT set: the caller writes the final L2CR, invalidates and enables. */
VOID getL2Size(ULONG scratch, APTR cz, ULONG l2Setting, ULONG allow2M);
VOID detectMem(struct MemSettings* ms);
#if 0
VOID writememLongPPC(ULONG Base, ULONG offset, ULONG value);
ULONG readmemLongPPC(ULONG Base, ULONG offset);
#endif


/* Each is one statement (do { } while (0)), so an unbraced if or else takes
 * all four calls, and (address) cannot be split by whatever expression is
 * passed. 31 Oct 2026; every call so far was safe without either. */
#define writePCI(address, value) \
    do { \
        storePCI(CONFIG_ADDR, 0, CMD_BASE | (address)); \
        sync();                                 \
        storePCI(CONFIG_DAT, 0, value); \
        sync();                                 \
    } while (0)

#define writePCI16(address, value) \
    do { \
        storePCI(CONFIG_ADDR, 0, CMD_BASE | (address)); \
        sync();                                 \
        storePCI16(CONFIG_DAT, 0, value); \
        sync();                                 \
    } while (0)

#define writePCI8(address, value) \
    do { \
        storePCI(CONFIG_ADDR, 0, CMD_BASE | (address)); \
        sync();                                 \
        storePCI8(CONFIG_DAT | ((address) & 0x3), 0, value); \
        sync();                                 \
    } while (0)

