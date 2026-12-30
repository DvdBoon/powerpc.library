/*
 * proto/powerpc.h for the tests with GCC: the calls into powerpc.library.
 * The PPC side has them as macros in powerpc/powerpc_protos.h, the 68k side in
 * inline/powerpc.h. Every program declares PowerPCBase itself on the 68k.
 *
 * The other powerpc/ headers must be those of WarpUP-WarpOS/include, which the
 * library is built with. In the ones of ppc-warpos-gcc TASKATTR_NICE,
 * TASKATTR_INHERITR2 and TASKATTR_ATOMIC have other numbers, and struct TaskPPC
 * is 8 bytes shorter.
 */
#ifndef PROTO_POWERPC_H
#define PROTO_POWERPC_H

#include <exec/types.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>

#ifdef __PPC__

#include <powerpc/powerpc_protos.h>

#ifndef ChangeStack
#define ChangeStack(v1)     PPCLP2(PowerPCBase,-558,LONG,struct Library *,3,PowerPCBase,ULONG,4,v1)
#endif

/* powerpc_protos.h there has it without the list */
#undef InsertPPC
#define InsertPPC(v1,v2,v3) PPCLP4NR(PowerPCBase,-402,struct Library *,3,PowerPCBase,struct List *,4,v1,struct Node *,5,v2,struct Node *,6,v3)

/* and this one with a function pointer that the macro cannot take */
#undef RawDoFmtPPC
#define RawDoFmtPPC(v1,v2,v3,v4) PPCLP5(PowerPCBase,-840,APTR,struct Library *,3,PowerPCBase,STRPTR,4,v1,APTR,5,v2,APTR,6,v3,APTR,7,v4)

/* the headers of ppc-warpos-gcc do not have this one */
#ifndef TASKATTR_NOTIFYMSG
#error powerpc/tasksPPC.h is not the one of WarpUP-WarpOS/include
#endif

#else

#include <clib/powerpc_protos.h>
#include <inline/powerpc.h>

#endif

#endif
