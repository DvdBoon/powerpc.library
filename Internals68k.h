 // Copyright (c) 2019, 2020 Dennis van der Boon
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

#include <libraries/prometheus.h>

struct PciDevice;

#define ASM68K static inline __attribute__((always_inline, unused))

/*
 * The compiler moves no memory access across one of these, "memory" says: the
 * order of the source is the order the card sees.
 */
ASM68K void illegal(void)                       //debug function
{
    __asm volatile ("illegal" : : : "memory");
}

ASM68K void keepOrder(void)                     //the stores before it stay before the stores after it
{
    __asm volatile ("" : : : "memory");
}

ASM68K ULONG swap32(ULONG value)
{
    __asm ("rol.w #8,%0\n\tswap %0\n\trol.w #8,%0" : "+d" (value) : : "cc");
    return value;
}

static const APTR LibVectors[TOTAL_FUNCS+1];

/* The dummy warp.library's table reaches index 68, LVO -414, because iFUSION
 * calls four functions up there. Indices of the four, so the table and the
 * code that patches it cannot drift apart. */
#define WARPVEC_CALCTABLESIZE   45      /* LVO -276 */
#define WARPVEC_ADDADDRSPACE    46      /* LVO -282 */
#define WARPVEC_REMOVEADDRSPACE 63      /* LVO -384 */
#define WARPVEC_READRC          66      /* LVO -402 */
#define WARPVEC_COUNT           69

static const APTR WarpVectors[WARPVEC_COUNT+1];

#ifdef DEBUG
void kprintf(STRPTR format, ...);
#define D(x) do { kprintf x; } while (0)
#else
#define D(x) do { } while (0)
#endif

#define _LVOSetHardware         -540
#define _LVOCreateTaskPPC       -336
#define _LVOFreeXMsgPPC         -672    //F6: "lwz r0,-670(r3)", ppc-warpos inline/powerpc_protos.h:198, the entry's address word at LVO+2
#define _LVOLoadSeg             -150
#define _LVONewLoadSeg          -768
#define _LVOAllocMem            -198
#define _LVOAddTask             -282
#define _LVORemTask             -288
#define _LVORead                -42     //NDK 3.9 fd/dos_lib.fd, as the five below;
#define _LVOWrite               -48     //the four after this one are patched, on an A1200 TX only
#define _LVOCreateProc          -138
#define _LVOCreateNewProc       -498
#define _LVORunCommand          -504
#define _LVOSystemTagList       -606

/* called from outside the C code: by a program, by exec or dos, or from functions68k.s */
#define LIBFUNC68K __attribute__((used))
#define FUNC68K __attribute__((used))
#define PATCH68K __attribute__((used))

PATCH68K BPTR   patchLoadSeg   (STRPTR name __asm("d1"), struct DosLibrary* DOSBase __asm("a6"));
PATCH68K BPTR   patchNewLoadSeg(STRPTR file __asm("d1"), struct TagItem* tags __asm("d2"),
                       struct DosLibrary* DOSBase __asm("a6"));
PATCH68K APTR   patchAllocMem  (ULONG byteSize __asm("d0"), ULONG attributes __asm("d1"),
                       struct ExecBase* SysBase __asm("a6"));
PATCH68K APTR   patchAddTask   (struct Task* myTask __asm("a1"), APTR initialPC __asm("a2"),
                       APTR finalPC __asm("a3"), struct ExecBase* SysBase __asm("a6"));
PATCH68K void   patchRemTask   (struct Task* myTask __asm("a1"), struct ExecBase* SysBase __asm("a6"));
PATCH68K void   DefaultExitCode(void);
PATCH68K struct MsgPort* patchCreateProc   (STRPTR name __asm("d1"), LONG pri __asm("d2"), BPTR segList __asm("d3"),
                       LONG stackSize __asm("d4"), struct DosLibrary* DOSBase __asm("a6"));
PATCH68K struct Process* patchCreateNewProc(struct TagItem* tags __asm("d1"), struct DosLibrary* DOSBase __asm("a6"));
PATCH68K LONG   patchRunCommand(BPTR seg __asm("d1"), LONG stackSize __asm("d2"), STRPTR params __asm("d3"),
                       LONG paramLen __asm("d4"), struct DosLibrary* DOSBase __asm("a6"));
PATCH68K LONG   patchSystemTagList(STRPTR command __asm("d1"), struct TagItem* tags __asm("d2"),
                       struct DosLibrary* DOSBase __asm("a6"));
#define SYSEXIT_SLOTS   16                      //different ROM final PCs patchAddTask can keep; functions68k.s makes as many routines
extern APTR     SysExitStubs[SYSEXIT_SLOTS];    //functions68k.s: slot n's final PC routine, given to a process whose own is in ROM (P2)
PATCH68K void   SysExitHelper  (void);   //its cleanup, called with every register saved

void DPutChProc(UBYTE mychar __asm("d0"), APTR PutChData __asm("a3"));

ASM68K ULONG readmemL(ULONG base, ULONG offset)
{
    ULONG value;

    __asm volatile ("move.l %1,%0" : "=d" (value) : "m" (*(volatile ULONG*)(base + offset)) : "cc", "memory");
    return value;
}

ASM68K void writememL(ULONG base, ULONG offset, ULONG value)
{
    __asm volatile ("move.l %1,%0" : "=m" (*(volatile ULONG*)(base + offset)) : "d" (value) : "cc", "memory");
}

ASM68K void cinv(ULONG mem)                     //cinvl dc,(a0)
{
    register ULONG a0 __asm("a0") = mem;

    __asm volatile (".word 0xf448" : : "a" (a0) : "memory");
}

/* A 68k library function by its address, for ID_LL68. Assembler, because GCC 6.5 fails on this call written in C. */
ASM68K ULONG CallLibrary68K(APTR code, ULONG arg_d0, ULONG arg_d1, ULONG arg_a0, ULONG arg_a1, ULONG base)
{
    register ULONG d0 __asm("d0") = arg_d0;
    register ULONG d1 __asm("d1") = arg_d1;
    register ULONG a0 __asm("a0") = arg_a0;
    register ULONG a1 __asm("a1") = arg_a1;
    register APTR  a3 __asm("a3") = code;
    register ULONG a6 __asm("a6") = base;

    __asm volatile ("jsr (%4)" : "+d" (d0), "+d" (d1), "+a" (a0), "+a" (a1) : "a" (a3), "a" (a6) : "cc", "memory");
    return d0;
}

/* exec's private RawPutChar */
ASM68K void RawPutCharExec(struct ExecBase* SysBase, UBYTE character)
{
    register struct ExecBase* a6 __asm("a6") = SysBase;
    register ULONG d0 __asm("d0") = character;

    __asm volatile ("jsr -516(%%a6)" : "+d" (d0) : "a" (a6) : "d1", "a0", "a1", "cc", "memory");
}

struct PPCBase* LibInit(struct PPCBase *ppcbase __asm("d0"),
              BPTR seglist __asm("a0"), struct ExecBase* __sys __asm("a6"));

BPTR   myExpunge(struct PPCBase* PowerPCBase __asm("a6"));

void   getENVs      (struct InternalConsts* myConsts);
ULONG  findRadeonMem(struct InternalConsts* myConsts, ULONG* usable);
void   PrintCrtErr  (struct InternalConsts* myConsts, UBYTE* crterrtext);
void   PrintError   (struct ExecBase* SysBase, UBYTE* errortext);
void   PrintErrorArgs(struct ExecBase* SysBase, UBYTE* errortext, APTR args);     //PrintError, args for the %s and %ld in the text
void   MasterControl(void);
void   Run68KCode   (struct ExecBase* SysBase __asm("a6"), struct PPCArgs* PPStruct __asm("a0"));
void   Run68KCall   (struct ExecBase* SysBase, struct PPCArgs* args);     //Run68KCode, with an A1200 TX's buffer for Read() and Write()
void   commonRemTask(struct Task* myTask __asm("a1"), ULONG flag __asm("d0"), struct ExecBase* SysBase __asm("a6"));
ULONG  ChangeStackRamLib(ULONG size __asm("d0"), struct ExecBase* SysBase __asm("a6"));

ULONG  GortInt      (APTR data __asm("a1"), APTR code __asm("a5"));

struct MsgFrame*  CreateMsgFrame(struct PrivatePPCBase* PowerPCBase);
struct MsgFrame*  CreateMsgFrameNoClear(struct PrivatePPCBase* PowerPCBase);
void              SendMsgFrame  (struct PrivatePPCBase* PowerPCBase, struct MsgFrame* msgFrame);
void              FreeMsgFrame  (struct PrivatePPCBase* PowerPCBase, struct MsgFrame* msgFrame);
struct MsgFrame*  GetMsgFrame   (struct PrivatePPCBase* PowerPCBase);
struct MirrorTask* FindMirror (struct PrivatePPCBase* PowerPCBase, struct Task* task);

struct InitData *SetupPKiller (struct InternalConsts* myConsts, ULONG devfuncnum, struct PciDevice* ppcdevice, PCIBoard* pppcdevice, ULONG initPointer);
struct InitData *SetupKiller  (struct InternalConsts* myConsts, ULONG devfuncnum, struct PciDevice* ppcdevice, PCIBoard* pppcdevice, ULONG initPointer);
struct InitData *SetupHarrier (struct InternalConsts* myConsts, ULONG devfuncnum, struct PciDevice* ppcdevice, PCIBoard* pppcdevice, ULONG initPointer);
struct InitData *SetupMPC107  (struct InternalConsts* myConsts, ULONG devfuncnum, struct PciDevice* ppcdevice, PCIBoard* pppcdevice, ULONG initPointer, ULONG DMAMemory);

struct Library* warpOpen         (struct Library* WarpBase __asm("a6"));
BPTR            warpClose        (struct Library* WarpBase __asm("a6"));

struct Library* myOpen         (struct PPCBase* PowerPCBase __asm("a6"));
BPTR            myClose        (struct PPCBase* PowerPCBase __asm("a6"));
BPTR            myExpunge      (struct PPCBase* PowerPCBase __asm("a6"));
ULONG           myReserved     (void);
LONG            myRunPPC       (struct PrivatePPCBase* PowerPCBase __asm("a6"), struct PPCArgs* PPStruct __asm("a0"));
LONG            myCRunPPC       (struct PrivatePPCBase* PowerPCBase __asm("a6"), struct PPCArgs* PPStruct __asm("a0"));
LONG            myWaitForPPC   (struct PrivatePPCBase* PowerPCBase __asm("a6"), struct PPCArgs* PPStruct __asm("a0"));
ULONG           myGetCPU       (struct PrivatePPCBase* PowerPCBase __asm("a6"));
ULONG           myGetPPCState  (struct PrivatePPCBase* PowerPCBase __asm("a6"));
struct TaskPPC* myCreatePPCTask(struct PrivatePPCBase* PowerPCBase __asm("a6"), struct TagItem* TagItems __asm("a0"));

APTR            myAllocVec32 (struct PPCBase* PowerPCBase __asm("a6"), ULONG memsize __asm("d0"), ULONG attributes __asm("d1"));
void            myFreeVec32  (struct PPCBase* PowerPCBase __asm("a6"), APTR memblock __asm("a1"));
struct Message* myAllocXMsg  (struct PPCBase* PowerPCBase __asm("a6"),
                              ULONG bodysize __asm("d0"), struct MsgPort* replyport __asm("a0"));
void            myFreeXMsg   (struct PPCBase* PowerPCBase __asm("a6"), struct Message* myXMsg __asm("a0"));
void            mySetCache68K(struct PPCBase* PowerPCBase __asm("a6"), ULONG cacheflags __asm("d0"),
                              APTR start __asm("a0"), ULONG length __asm("d1"));
void         myPowerDebugMode(struct PrivatePPCBase* PowerPCBase __asm("a6"), ULONG debuglevel __asm("d0"));
void         PutChProc       (UBYTE mychar __asm("d0"), APTR PutChData __asm("a3"));
void         mySPrintF68K    (struct PPCBase* PowerPCBase __asm("a6"), STRPTR Formatstring __asm("a0"),
                              APTR values __asm("a1"));
void         myPutXMsg       (struct PrivatePPCBase* PowerPCBase __asm("a6"), struct MsgPort* MsgPortPPC __asm("a0"),
                              struct Message* message __asm("a1"));
void      myCausePPCInterrupt(struct PrivatePPCBase* PowerPCBase __asm("a6"));

ULONG GortEntry(void);                         //functions68k.s: the two interrupt servers, with the Z flag as exec wants it
ULONG ZenEntry(void);
ULONG ZenInt(APTR data __asm("a1"), APTR code __asm("a5"));
ULONG GortInt(APTR data __asm("a1"), APTR code __asm("a5"));

VOID  MyCopy(APTR source __asm("a0"), APTR destination __asm("a1"), ULONG size __asm("d0"));
VOID  copyLongs(struct ExecBase* SysBase, APTR source, APTR destination, ULONG size);
VOID  GetClock(ULONG memory __asm("a0"));
