/*
 * inline/powerpc.h for the 68k tests with GCC: the calls into powerpc.library.
 *
 * With the macros of inline/macros.h, which write the offset into the jsr. A call
 * through a cast of (base - 30) to a function pointer does not work: GCC 6.5 for
 * the 68k makes jsr (30,a6) of it, without the minus. The makefile looks for that.
 */
#ifndef _INLINE_POWERPC_H
#define _INLINE_POWERPC_H

#ifndef __INLINE_MACROS_H
#include <inline/macros.h>
#endif

#ifndef POWERPC_BASE_NAME
#define POWERPC_BASE_NAME PowerPCBase
#endif

#define RunPPC(PPStruct) \
	LP1(30, ULONG, RunPPC, struct PPCArgs *, PPStruct, a0, , POWERPC_BASE_NAME)

#define WaitForPPC(PPStruct) \
	LP1(36, ULONG, WaitForPPC, struct PPCArgs *, PPStruct, a0, , POWERPC_BASE_NAME)

#define GetCPU() \
	LP0(42, ULONG, GetCPU, , POWERPC_BASE_NAME)

#define PowerDebugMode(debuglevel) \
	LP1NR(48, PowerDebugMode, ULONG, debuglevel, d0, , POWERPC_BASE_NAME)

#define AllocVec32(memsize, attributes) \
	LP2(54, APTR, AllocVec32, ULONG, memsize, d0, ULONG, attributes, d1, , POWERPC_BASE_NAME)

#define FreeVec32(memblock) \
	LP1NR(60, FreeVec32, APTR, memblock, a1, , POWERPC_BASE_NAME)

#define SPrintF68K(Formatstring, values) \
	LP2NR(66, SPrintF68K, STRPTR, Formatstring, a0, APTR, values, a1, , POWERPC_BASE_NAME)

#define AllocXMsg(bodysize, replyport) \
	LP2(72, struct Message *, AllocXMsg, ULONG, bodysize, d0, struct MsgPort *, replyport, a0, , POWERPC_BASE_NAME)

#define FreeXMsg(message) \
	LP1NR(78, FreeXMsg, struct Message *, message, a0, , POWERPC_BASE_NAME)

#define PutXMsg(port, message) \
	LP2NR(84, PutXMsg, struct MsgPortPPC *, port, a0, struct Message *, message, a1, , POWERPC_BASE_NAME)

#define GetPPCState() \
	LP0(90, ULONG, GetPPCState, , POWERPC_BASE_NAME)

#define SetCache68K(flags, addr, length) \
	LP3NR(96, SetCache68K, ULONG, flags, d0, APTR, addr, a0, ULONG, length, d1, , POWERPC_BASE_NAME)

#define CreatePPCTask(taglist) \
	LP1(102, struct TaskPPC *, CreatePPCTask, struct TagItem *, taglist, a0, , POWERPC_BASE_NAME)

#define CausePPCInterrupt() \
	LP0NR(108, CausePPCInterrupt, , POWERPC_BASE_NAME)

#endif /*  _INLINE_POWERPC_H  */
