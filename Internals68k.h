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

void illegal(void) = "\tillegal\n";           //debug function

ULONG swap32(__reg("d0")ULONG) = "\trol.w\t#8,d0\n\tswap\td0\n\trol.w\t#8,d0\n";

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

#define LIBFUNC68K __entry
#define FUNC68K __entry
#define PATCH68K __saveds

PATCH68K BPTR   patchLoadSeg   (__reg("d1") STRPTR name, __reg("a6") struct DosLibrary* DOSBase);
PATCH68K BPTR   patchNewLoadSeg(__reg("d1") STRPTR file, __reg("d2") struct TagItem* tags,
                       __reg("a6") struct DosLibrary* DOSBase);
PATCH68K APTR   patchAllocMem  (__reg("d0") ULONG byteSize, __reg("d1") ULONG attributes,
                       __reg("a6") struct ExecBase* SysBase);
PATCH68K APTR   patchAddTask   (__reg("a1") struct Task* myTask, __reg("a2") APTR initialPC,
                       __reg("a3") APTR finalPC, __reg("a6") struct ExecBase* SysBase);
PATCH68K void   patchRemTask   (__reg("a1") struct Task* myTask, __reg("a6") struct ExecBase* SysBase);
PATCH68K void   DefaultExitCode(void);
PATCH68K struct MsgPort* patchCreateProc   (__reg("d1") STRPTR name, __reg("d2") LONG pri, __reg("d3") BPTR segList,
                       __reg("d4") LONG stackSize, __reg("a6") struct DosLibrary* DOSBase);
PATCH68K struct Process* patchCreateNewProc(__reg("d1") struct TagItem* tags, __reg("a6") struct DosLibrary* DOSBase);
PATCH68K LONG   patchRunCommand(__reg("d1") BPTR seg, __reg("d2") LONG stackSize, __reg("d3") STRPTR params,
                       __reg("d4") LONG paramLen, __reg("a6") struct DosLibrary* DOSBase);
PATCH68K LONG   patchSystemTagList(__reg("d1") STRPTR command, __reg("d2") struct TagItem* tags,
                       __reg("a6") struct DosLibrary* DOSBase);
#define SYSEXIT_SLOTS   16                      //different ROM final PCs patchAddTask can keep; functions68k.s makes as many routines
extern APTR     SysExitStubs[SYSEXIT_SLOTS];    //functions68k.s: slot n's final PC routine, given to a process whose own is in ROM (P2)
PATCH68K void   SysExitHelper  (void);   //its cleanup, called with every register saved

void DPutChProc(__reg("d0") UBYTE mychar, __reg("a3") APTR PutChData);

ULONG  readmemL (__reg("a0") ULONG base, __reg("d0") ULONG offset) = "\tmove.l\t0(a0,d0.l),d0\n";
VOID   writememL(__reg("a0") ULONG base, __reg("d0") ULONG offset, __reg("d1") ULONG value) = "\tmove.l\td1,0(a0,d0.l)\n";
VOID   cinv(__reg("a0") ULONG mem) = "\tdc.w\t$f448\n";

struct PPCBase* LibInit(__reg("d0") struct PPCBase *ppcbase,
              __reg("a0") BPTR seglist, __reg("a6") struct ExecBase* __sys);

BPTR   myExpunge(__reg("a6") struct PPCBase* PowerPCBase);

void   getENVs      (struct InternalConsts* myConsts);
ULONG  findRadeonMem(struct InternalConsts* myConsts, ULONG* usable);
void   PrintCrtErr  (struct InternalConsts* myConsts, UBYTE* crterrtext);
void   PrintError   (struct ExecBase* SysBase, UBYTE* errortext);
void   PrintErrorArgs(struct ExecBase* SysBase, UBYTE* errortext, APTR args);     //PrintError, args for the %s and %ld in the text
void   MasterControl(void);
void   Run68KCode   (__reg("a6") struct ExecBase* SysBase, __reg("a0") struct PPCArgs* PPStruct);
void   Run68KCall   (struct ExecBase* SysBase, struct PPCArgs* args);     //Run68KCode, with an A1200 TX's buffer for Read() and Write()
void   commonRemTask(__reg("a1") struct Task* myTask, __reg("d0") ULONG flag, __reg("a6") struct ExecBase* SysBase);
ULONG  ChangeStackRamLib(__reg("d0") ULONG size, __reg("a6")struct ExecBase* SysBase);

ULONG  GortInt      (__reg("a1") APTR data, __reg("a5") APTR code);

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

struct Library* warpOpen         (__reg("a6") struct Library* WarpBase);
BPTR            warpClose        (__reg("a6") struct Library* WarpBase);

struct Library* myOpen         (__reg("a6") struct PPCBase* PowerPCBase);
BPTR            myClose        (__reg("a6") struct PPCBase* PowerPCBase);
BPTR            myExpunge      (__reg("a6") struct PPCBase* PowerPCBase);
ULONG           myReserved     (void);
LONG            myRunPPC       (__reg("a6") struct PrivatePPCBase* PowerPCBase, __reg("a0") struct PPCArgs* PPStruct);
LONG            myCRunPPC       (__reg("a6") struct PrivatePPCBase* PowerPCBase, __reg("a0") struct PPCArgs* PPStruct);
LONG            myWaitForPPC   (__reg("a6") struct PrivatePPCBase* PowerPCBase, __reg("a0") struct PPCArgs* PPStruct);
ULONG           myGetCPU       (__reg("a6") struct PrivatePPCBase* PowerPCBase);
ULONG           myGetPPCState  (__reg("a6") struct PrivatePPCBase* PowerPCBase);
struct TaskPPC* myCreatePPCTask(__reg("a6") struct PrivatePPCBase* PowerPCBase, __reg("a0") struct TagItem* TagItems);

APTR            myAllocVec32 (__reg("a6") struct PPCBase* PowerPCBase, __reg("d0") ULONG memsize, __reg("d1") ULONG attributes);
void            myFreeVec32  (__reg("a6") struct PPCBase* PowerPCBase, __reg("a1") APTR memblock);
struct Message* myAllocXMsg  (__reg("a6") struct PPCBase* PowerPCBase,
                              __reg("d0") ULONG bodysize, __reg("a0") struct MsgPort* replyport);
void            myFreeXMsg   (__reg("a6") struct PPCBase* PowerPCBase, __reg("a0") struct Message* myXMsg);
void            mySetCache68K(__reg("a6") struct PPCBase* PowerPCBase, __reg("d0") ULONG cacheflags,
                              __reg("a0") APTR start, __reg("d1") ULONG length);
void         myPowerDebugMode(__reg("a6") struct PrivatePPCBase* PowerPCBase, __reg("d0") ULONG debuglevel);
void         PutChProc       (__reg("d0") UBYTE mychar, __reg("a3") APTR PutChData);
void         mySPrintF68K    (__reg("a6") struct PPCBase* PowerPCBase, __reg("a0") STRPTR Formatstring,
                              __reg("a1") APTR values);
void         myPutXMsg       (__reg("a6") struct PrivatePPCBase* PowerPCBase, __reg("a0") struct MsgPort* MsgPortPPC,
                              __reg("a1") struct Message* message);
void      myCausePPCInterrupt(__reg("a6") struct PrivatePPCBase* PowerPCBase);

ULONG ZenInt(__reg("a1") APTR data, __reg("a5") APTR code);
ULONG GortInt(__reg("a1") APTR data, __reg("a5") APTR code);

VOID  MyCopy(__reg("a0") APTR source, __reg("a1") APTR destination, __reg("d0") ULONG size);
VOID  copyLongs(struct ExecBase* SysBase, APTR source, APTR destination, ULONG size);
VOID  GetClock(__reg("a0") ULONG memory);
