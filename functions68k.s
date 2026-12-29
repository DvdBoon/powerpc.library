| Copyright (c) 2019, 2020 Dennis van der Boon
|
| Permission is hereby granted, free of charge, to any person obtaining a copy
| of this software and associated documentation files (the "Software"), to deal
| in the Software without restriction, including without limitation the rights
| to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
| copies of the Software, and to permit persons to whom the Software is
| furnished to do so, subject to the following conditions:
|
| The above copyright notice and this permission notice shall be included in all
| copies or substantial portions of the Software.
|
| THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
| IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
| FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
| AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
| LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
| OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
| SOFTWARE.

| This goes through the C preprocessor (-x assembler-with-cpp, see the makefile). The numbers below
| are those of the NDK's exec/exec_lib.i, exec/execbase.i, exec/tasks.i, exec/memory.i,
| dos/dosextens.i and of powerpc/powerpc.i, which GNU as cannot read.

#define _LVOFindTask        -294
#define _LVOCopyMem         -624
#define _LVOCacheClearU     -636
#define _LVOAllocVec        -684

#define AttnFlags           0x128
#define AFB_FPU40           6
#define LN_TYPE             8
#define NT_PROCESS          13
#define TC_SPREG            0x36
#define TC_SPLOWER          0x3a
#define TC_SPUPPER          0x3e
#define pr_StackSize        0x84
#define pr_StackBase        0x90
#define MEMF_PUBLIC         1

#define PP_CODE             0
#define PP_OFFSET           4
#define PP_STACKPTR         12
#define PP_STACKSIZE        16
#define PP_REGS             20
#define PP_FREGS            80

            .text
            .globl _ChangeStackRamLib, _Run68KCode, _myRunPPC, _MyCopy, _GetClock
            .globl _SysExitHelper, _SysExitPC
            .globl _myCRunPPC, _SysExitStubs
            .globl _GortEntry, _ZenEntry, _GortInt, _ZenInt

|********************************************************************************************

|d0 = longwords - 1. A read and then a write, never both in one instruction: see copyLongs
|(support68k.c). 17.13b's loops do the same (powerpc.s:3795-3797, :3909-3911, :4087).
_MyCopy:    move.l (a0)+,d1
            move.l d1,(a1)+
            dbf d0,_MyCopy
            rts

_GetClock:  move.b 0xbfe701,2(a0)
            move.b 0xbfe601,3(a0)
            move.w #0,0(a0)
            rts

|********************************************************************************************
|
| The final PC of a process whose own lies in the Kickstart ROM: patchAddTask (support68k.c)
| gives it routine n of the table below and keeps the original in SysExitPC[n], one slot per
| different ROM address (17.13b kept one, RemSysTask, for every process). dos's exit routine
| takes the process's return code in d0 and expects the stack as the process's last rts left
| it, so every register is saved around the C cleanup, which clobbers d0 and leaves its own
| frame on the stack, and the original is entered by push and rts. This is 17.13b's ExitCode2
| (powerpc.s:3106-3111) once per slot; it was a C function that called the original with jsr,
| so dos got d0 = 0 and 16 extra bytes (REVIEW-LIB.md P2). SYSEXIT_SLOTS (Internals68k.h)
| must equal the number of SYSEXITSTUB lines.
|
|********************************************************************************************

            .macro SYSEXITSTUB n
_SysExitCode\n:
            movem.l d0-a6,-(a7)
            jsr _SysExitHelper
            movem.l (a7)+,d0-a6
            move.l _SysExitPC+4*\n,-(a7)
            rts
            .endm

            SYSEXITSTUB 0
            SYSEXITSTUB 1
            SYSEXITSTUB 2
            SYSEXITSTUB 3
            SYSEXITSTUB 4
            SYSEXITSTUB 5
            SYSEXITSTUB 6
            SYSEXITSTUB 7
            SYSEXITSTUB 8
            SYSEXITSTUB 9
            SYSEXITSTUB 10
            SYSEXITSTUB 11
            SYSEXITSTUB 12
            SYSEXITSTUB 13
            SYSEXITSTUB 14
            SYSEXITSTUB 15

_SysExitStubs:
            .long _SysExitCode0,_SysExitCode1,_SysExitCode2,_SysExitCode3
            .long _SysExitCode4,_SysExitCode5,_SysExitCode6,_SysExitCode7
            .long _SysExitCode8,_SysExitCode9,_SysExitCode10,_SysExitCode11
            .long _SysExitCode12,_SysExitCode13,_SysExitCode14,_SysExitCode15

|********************************************************************************************

_myRunPPC:  movem.l d1-a6,-(a7)
            bsr _myCRunPPC
            movem.l (a7)+,d1-a6
            rts

|********************************************************************************************
|
| The two interrupt servers. exec looks at the Z flag to see whether a server took the
| interrupt, not at d0, and a C compiler promises nothing about the flags at an rts.
|
|********************************************************************************************

_GortEntry: jsr _GortInt
            tst.l d0
            rts

_ZenEntry:  jsr _ZenInt
            tst.l d0
            rts

|********************************************************************************************

_ChangeStackRamLib:
            movem.l d1-a6,-(a7)
            move.l d0,d6
            sub.l a1,a1
            jsr _LVOFindTask(a6)
            tst.l d0
            beq PatchExit

            move.l d0,a3
            move.l TC_SPUPPER(a3),d0
            move.l TC_SPLOWER(a3),d1
            sub.l d1,d0
            cmp.l d6,d0                      |don't make stack smaller!
            blt.s DoStackMagic

            moveq.l #-1,d0
            bra.s PatchExit

DoStackMagic:
            move.l d6,d0
            move.l #MEMF_PUBLIC,d1
            jsr _LVOAllocVec(a6)

            tst.l d0
            beq.s PatchExit

            move.l d0,-(a7)
            add.l d6,d0
            move.l d0,-(a7)
            move.l TC_SPUPPER(a3),d1
            move.l TC_SPREG(a3),d2
            move.l d2,a0
            sub.l d2,d1
            sub.l d1,d0
            move.l d0,a1
            move.l a1,-(a7)
            move.l d1,d0

            jsr _LVOCopyMem(a6)              |Copy stack to new spot

            move.l (a7)+,TC_SPREG(a3)
            move.l (a7)+,d0
            move.l TC_SPUPPER(a3),d2
            move.l d0,TC_SPUPPER(a3)
            move.l (a7)+,TC_SPLOWER(a3)
            move.l a7,d1
            move.l d0,d3
            sub.l d1,d2
            sub.l d2,d3
            cmp.b #NT_PROCESS,LN_TYPE(a3)
            bne.s NotAProc

		    lsr.l #2,d0
            move.l d0,pr_StackBase(a3)
            move.l d6,pr_StackSize(a3)
NotAProc:   move.l d3,a7                     |Set new stack pointer
            moveq.l #-1,d0
PatchExit:  movem.l (a7)+,d1-a6
            rts


|********************************************************************************************

_Run68KCode:
            movem.l d0-a6,-(a7)              |a0 = PPStruct  a6 = SysBase
            lea TempSysB(pc),a2
            move.l a6,(a2)

            btst #AFB_FPU40,AttnFlags+1(a6)
            beq.s NoFPU1

            fmove.d fp0,-(a7)
            fmove.d fp1,-(a7)
            fmove.d fp2,-(a7)
            fmove.d fp3,-(a7)
            fmove.d fp4,-(a7)
            fmove.d fp5,-(a7)
            fmove.d fp6,-(a7)
            fmove.d fp7,-(a7)

            lea PP_FREGS(a0),a2

            fmove.d (a2)+,fp0
            fmove.d (a2)+,fp1
            fmove.d (a2)+,fp2
            fmove.d (a2)+,fp3
            fmove.d (a2)+,fp4
            fmove.d (a2)+,fp5
            fmove.d (a2)+,fp6
            fmove.d (a2)+,fp7

NoFPU1:     link a1,#-16
            lea -16(a1),a1
            move.l a0,-(a7)
            move.l a0,a5
            tst.l PP_STACKPTR(a0)
            beq NoStckPtr

            move.l PP_STACKSIZE(a0),d0
            beq NoStckPtr

            move.l a1,a2
            move.l a1,a3
            move.l #0x2e7a0008,(a2)+
            move.w #0x4ef9,(a2)+
            move.l #xBack,(a2)+
            move.l a7,(a2)+

            move.l PP_STACKPTR(a0),a0
            lea 24(a0),a0                    |Offset needs to be 24 according to Run68K docs
            addq.l #3,d0
            and.l #0xfffffffc,d0             |Make it 4 aligned
            move.l a7,a1
            sub.l d0,a1
            move.l a1,a7
            jsr _LVOCopyMem(a6)
            jsr _LVOCacheClearU(a6)

            move.l a3,-(a7)                  |Return function
            bra StckPtr

NoStckPtr:  pea xBack(pc)
StckPtr:    move.l PP_CODE(a5),a0
            add.l PP_OFFSET(a5),a0
            move.l a0,-(a7)
            lea PP_REGS(a5),a6
            movem.l (a6)+,d0-a5
            move.l (a6),a6
            rts

xBack:      move.l a6,-(a7)
            move.l 4(a7),a6
            lea PP_REGS+56(a6),a6
            movem.l d0-a5,-(a6)
            move.l a6,a0
            move.l (a7)+,a6
            move.l a6,56(a0)                 |a6 was decremented to the start of the block, and a0 is that: the a6 slot is 56 from it
|(PP_REGS+56 counted PP_REGS twice and wrote PP_FRegs[2]; REVIEW-LIB.md M5, 17.13b
|powerpc.s:4032-4051, WarpOS powerpc.s:4242-4249)

            move.l TempSysB(pc),a6
            move.l (a7)+,a3
            btst #AFB_FPU40,AttnFlags+1(a6)
            beq.s NoFPU2

            lea PP_FREGS(a3),a3
            fmove.d fp0,(a3)+
            fmove.d fp1,(a3)+
            fmove.d fp2,(a3)+
            fmove.d fp3,(a3)+
            fmove.d fp4,(a3)+
            fmove.d fp5,(a3)+
            fmove.d fp6,(a3)+
            fmove.d fp7,(a3)+

NoFPU2:     move.l a7,a1
            lea 16(a1),a1
            unlk a1
            move.l TempSysB(pc),a6
            btst #AFB_FPU40,AttnFlags+1(a6)
            beq.s NoFPU3

            fmove.d (a7)+,fp7
            fmove.d (a7)+,fp6
            fmove.d (a7)+,fp5
            fmove.d (a7)+,fp4
            fmove.d (a7)+,fp3
            fmove.d (a7)+,fp2
            fmove.d (a7)+,fp1
            fmove.d (a7)+,fp0

NoFPU3:     movem.l (a7)+,d0-a6
            rts

|********************************************************************************************

TempSysB:   .long 0
