/*
 * a1200tx.c -- a 68k program: an A1200 with a Mediator TX, for whoever has one.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/dostags.h>
#include <dos/filehandler.h>
#include <devices/timer.h>
#include <libraries/configvars.h>
#include <libraries/openpci.h>
#include <libraries/prometheus.h>
#include <powerpc/powerpc.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/expansion.h>
#include <proto/timer.h>
#include <proto/openpci.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#ifndef MEMF_PPC
#define MEMF_PPC        0x2000UL        /* lib/constants.h; the public headers stop short of it */
#endif
#define TF_WARN_FLAG    0x02            /* tc_Flags: lib/constants.h, TF_WARN and TF_PPC */
#define TF_PPC_FLAG     0x04
#define BOTH_FLAGS      (TF_WARN_FLAG | TF_PPC_FLAG)

#define OPENPCI_BOARD   1729            /* openpci.library's own ConfigDev of an A1200 board, product 0 */
#define TX_SERIAL       ((2206UL << 16) | 60UL)
#define TX_PRIORITY     -5
#define LVO_READ        -42             /* dos.library: d1 file, d2 buffer, d3 length */
#define LVO_WRITE       -48             /* the same */

#define FILE_BYTES      10000
#define BUFFER_BYTES    12288
#define FILL            0xA5
#define LEAK_READS      100
#define LEAK_LIMIT      65536
#define PAIR_READS      50
#define CHILD_STACK     16384
#define CHILD_TICKS     1500            /* Delay(1) is 20 ms: 30 s */

struct PPCBase*       PowerPCBase   = NULL;
struct Library*       OpenPciBase   = NULL;
struct ExpansionBase* ExpansionBase = NULL;
struct Device*        TimerBase     = NULL;

static struct timerequest timer;
static FILE*              logFile;

#define WINDOWS_LOG     "SYS:a1200tx-windows.log"
#define KEPT_BYTES      16384
#define LINE_BYTES      400

static char* kept;                      /* `a1200tx windows`: its text, in Amiga memory */
static LONG  keptLength, keptOnDisk;

static int fails;
static int tx;                          /* an A1200 with a Mediator TX */

/* "addi r3,r3,1", "blr" */
static const ULONG addCode[2] = { 0x38630001UL, 0x4E800020UL };

/*
 * r3 = PowerPCBase, r4 = a struct PPCArgs in PPC memory, on a 32-byte boundary
 * (AllocVec32): Run68K, then r3 = its d0 and r4 = its d2.
 */
static const ULONG readCode[] =
{
    0x7C0802A6UL,       /* mflr  r0                                        */
    0x90010008UL,       /* stw   r0,8(r1)                                  */
    0x9421FFC0UL,       /* stwu  r1,-64(r1)                                */
    0x90810038UL,       /* stw   r4,56(r1)                                 */
    0x38000005UL,       /* li    r0,5            144 bytes: 5 cache lines  */
    0x7C0903A6UL,       /* mtctr r0                                        */
    0x7C852378UL,       /* mr    r5,r4                                     */
    0x7C0028ACUL,       /* dcbf  0,r5                                      */
    0x38A50020UL,       /* addi  r5,r5,32                                  */
    0x4200FFF8UL,       /* bdnz  the dcbf                                  */
    0x7C0004ACUL,       /* sync                                            */
    0x8003FED6UL,       /* lwz   r0,-298(r3)     Run68K                    */
    0x7C0803A6UL,       /* mtlr  r0                                        */
    0x4E800021UL,       /* blrl                                            */
    0x80A10038UL,       /* lwz   r5,56(r1)                                 */
    0x80650014UL,       /* lwz   r3,20(r5)       PP_Regs[0], d0            */
    0x8085001CUL,       /* lwz   r4,28(r5)       PP_Regs[2], d2            */
    0x38000005UL,       /* li    r0,5                                      */
    0x7C0903A6UL,       /* mtctr r0                                        */
    0x7C0028ACUL,       /* dcbf  0,r5                                      */
    0x38A50020UL,       /* addi  r5,r5,32                                  */
    0x4200FFF8UL,       /* bdnz  the dcbf                                  */
    0x7C0004ACUL,       /* sync                                            */
    0x38210040UL,       /* addi  r1,r1,64                                  */
    0x80010008UL,       /* lwz   r0,8(r1)                                  */
    0x7C0803A6UL,       /* mtlr  r0                                        */
    0x4E800020UL        /* blr                                             */
};

static ULONG* addFn;
static ULONG* readFn;

/* to the shell and to the log */
static void say(const char* format, ...)
{
    va_list values;

    va_start(values, format);
    vprintf(format, values);
    va_end(values);
    if (logFile)
    {
        va_start(values, format);
        vfprintf(logFile, format, values);
        va_end(values);
    }
    if (kept && (keptLength < KEPT_BYTES - LINE_BYTES))
    {
        char line[LINE_BYTES];          /* no line is that long */
        int  i;

        va_start(values, format);
        vsprintf(line, format, values);
        va_end(values);
        for (i = 0; line[i]; i++)
        {
            kept[keptLength++] = line[i];
        }
    }
}

/* What is new in the text goes to the disk, all the way: the machine may stop after this. */
static void keepText(void)
{
    struct MsgPort* handler = NULL;
    BPTR            file, lock;
    LONG            mode = keptOnDisk ? MODE_OLDFILE : MODE_NEWFILE;

    if ((file = Open(WINDOWS_LOG, mode)))
    {
        if (keptOnDisk)
        {
            Seek(file, 0, OFFSET_END);
        }
        if (Write(file, kept + keptOnDisk, keptLength - keptOnDisk) == keptLength - keptOnDisk)
        {
            keptOnDisk = keptLength;
        }
        Close(file);
    }
    if ((lock = Lock("SYS:", ACCESS_READ)))
    {
        handler = ((struct FileLock*)BADDR(lock))->fl_Task;
        UnLock(lock);
    }
    if (handler)
    {
        DoPkt(handler, ACTION_FLUSH, 0, 0, 0, 0, 0);
    }
    Delay(50);
}

static void flush(void)
{
    fflush(stdout);
    if (kept && (keptLength > keptOnDisk))
    {
        keepText();
    }
    if (logFile)
    {
        fflush(logFile);
    }
}

static void check(const char* what, ULONG got, ULONG want)
{
    const char* verdict = "ok";

    if (got != want)
    {
        verdict = "FAIL";
        fails++;
    }
    say("  %-58s got 0x%08lx want 0x%08lx  %s\n", what, got, want, verdict);
}

/* a check for the A1200 TX; elsewhere only the value */
static void checkTX(const char* what, ULONG got, ULONG want)
{
    if (tx)
    {
        check(what, got, want);
    }
    else
    {
        say("  %-58s got 0x%08lx (not checked here)\n", what, got);
    }
}

static ULONG inPPC(APTR address)
{
    return (TypeOfMem(address) & MEMF_PPC) ? 1 : 0;
}

/* where AllocMem(MEMF_PUBLIC) puts something for the process that calls this: 1 PPC memory, 0 Amiga memory, 2 none */
static ULONG whereAlloc(void)
{
    APTR  block = AllocMem(256, MEMF_PUBLIC);
    ULONG where = 2;

    if (block)
    {
        where = inPPC(block);
        FreeMem(block, 256);
    }
    return where;
}

static UBYTE myFlags(void)
{
    return (UBYTE)(FindTask(NULL)->tc_Flags & BOTH_FLAGS);
}

/* ---- what the machine is ---- */

static struct Library* findLibrary(const char* name)
{
    struct Library* lib;

    Forbid();
    lib = (struct Library*)FindName(&SysBase->LibList, (STRPTR)name);
    Permit();

    return lib;
}

static void showLibrary(const char* name)
{
    struct Library* lib = findLibrary(name);
    const char*     id;

    if (!lib)
    {
        say("  %-20s not in memory\n", name);
        return;
    }
    id = lib->lib_IdString ? (const char*)lib->lib_IdString : "\n";
    say("  %-20s %d.%d  %s", name, (int)lib->lib_Version, (int)lib->lib_Revision, id);
    if ((!id[0]) || (id[strlen(id) - 1] != '\n'))
    {
        say("\n");
    }
}

static void showMemory(void)
{
    static struct { ULONG low, high, free, attributes; LONG priority; char name[32]; } seen[16];
    struct MemHeader* mh;
    int n = 0, i;

    Forbid();
    for (mh = (struct MemHeader*)SysBase->MemList.lh_Head; mh->mh_Node.ln_Succ && (n < 16);
         mh = (struct MemHeader*)mh->mh_Node.ln_Succ)
    {
        const char* name = mh->mh_Node.ln_Name ? (const char*)mh->mh_Node.ln_Name : "";

        seen[n].low        = (ULONG)mh->mh_Lower;
        seen[n].high       = (ULONG)mh->mh_Upper;
        seen[n].free       = mh->mh_Free;
        seen[n].attributes = mh->mh_Attributes;
        seen[n].priority   = mh->mh_Node.ln_Pri;
        for (i = 0; (i < 31) && name[i]; i++)
        {
            seen[n].name[i] = name[i];
        }
        seen[n].name[i] = 0;
        n++;
    }
    Permit();

    say("Memory, in the order exec tries it:\n");
    for (i = 0; i < n; i++)
    {
        say("  %08lx-%08lx  attributes %04lx  priority %4ld  free %9lu  %s\n", seen[i].low, seen[i].high,
               seen[i].attributes, seen[i].priority, seen[i].free, seen[i].name);
    }
}

static LONG ppcMemoryPriority(void)
{
    struct MemHeader* mh;
    LONG              priority = 999;

    Forbid();
    for (mh = (struct MemHeader*)SysBase->MemList.lh_Head; mh->mh_Node.ln_Succ; mh = (struct MemHeader*)mh->mh_Node.ln_Succ)
    {
        if (mh->mh_Attributes & MEMF_PPC)
        {
            priority = mh->mh_Node.ln_Pri;
            break;
        }
    }
    Permit();

    return priority;
}

static ULONG attribute(struct pci_dev* dev, ULONG tag)
{
    struct TagItem tags[2];
    ULONG          value = 0;

    tags[0].ti_Tag  = tag;
    tags[0].ti_Data = (ULONG)&value;
    tags[1].ti_Tag  = TAG_DONE;
    tags[1].ti_Data = 0;
    GetBoardAttrsA(dev, tags);

    return value;
}

/* lib/constants.h: MPC107, Harrier, MPC8343E (K1, PCI M1), MPC8314E (PCIe M1) */
static const ULONG cards[4][2] = { { 0x1057, 0x0004 }, { 0x1057, 0x480B }, { 0x1957, 0x0086 }, { 0x1957, 0x00B6 } };

static void showCard(struct pci_dev* dev, int which)
{
    ULONG bar, address, size;

    address = attribute(dev, PRM_PCIMemWindowHigh);
    size    = attribute(dev, PRM_PCIToHostOffset);
    say("  PPC card %04lx:%04lx: PCI memory up to %08lx, offset to the 68k %08lx\n", cards[which][0], cards[which][1],
           address, size);

    for (bar = 0; bar < 6; bar++)
    {
        address = attribute(dev, PRM_MemoryAddr0 + bar);
        size    = attribute(dev, PRM_MemorySize0 + bar);
        if (size)
        {
            say("    BAR%lu at %08lx, size %08lx\n", bar, address, size);
        }
    }
}

static void showMachine(void)
{
    struct ConfigDev* board = NULL;
    struct pci_dev*   dev;
    ULONG             busses, serial = 0;
    const char*       word = "NOT ";
    int               i;

    say("The machine:\n");
    say("  exec %d.%d, AttnFlags %04lx\n", (int)SysBase->LibNode.lib_Version, (int)SysBase->LibNode.lib_Revision,
           (ULONG)SysBase->AttnFlags);
    showLibrary("powerpc.library");
    showLibrary("openpci.library");
    showLibrary("mmu.library");
    showLibrary("pci.library");
    showLibrary("prometheus.library");

    if (!findLibrary("openpci.library") || !(OpenPciBase = OpenLibrary("openpci.library", 0)))
    {
        say("  openpci.library is not in use\n");
    }
    else
    {
        busses = pci_bus();
        say("  PCI boards (pci_bus): %08lx\n", busses);

        if ((ExpansionBase = (struct ExpansionBase*)OpenLibrary("expansion.library", 0)))
        {
            if ((board = FindConfigDev(NULL, OPENPCI_BOARD, 0)))
            {
                serial = board->cd_Rom.er_SerialNumber;
                say("  A1200 board: manufacturer %lu, product %lu\n", serial >> 16, serial & 0xFFFF);
            }
            tx = ((busses & MediatorA1200Bus) && (serial == TX_SERIAL)) ? 1 : 0;
            CloseLibrary((struct Library*)ExpansionBase);
        }

        for (i = 0; i < 4; i++)
        {
            dev = NULL;
            while ((dev = pci_find_device(cards[i][0], cards[i][1], dev)))
            {
                showCard(dev, i);
            }
        }
        CloseLibrary(OpenPciBase);
        OpenPciBase = NULL;
    }

    if (tx)
    {
        word = "";
    }
    showMemory();
    say("This is %san A1200 with a Mediator TX.\n", word);
}

/* ---- processes ---- */

static volatile struct
{
    ULONG stack, task, flags, alloc, done;
} child;

static void record(void)
{
    struct Task* me = FindTask(NULL);
    ULONG        flags = me->tc_Flags & BOTH_FLAGS;     /* first: a request for memory can set TF_PPC */
    ULONG        here;

    child.flags = flags;
    child.stack = inPPC((APTR)&here);
    child.task  = inPPC((APTR)me);
    child.alloc = whereAlloc();
}

/* Forbid until the process is gone, so this program's code is not freed under it */
static void childProc(void)
{
    record();
    Forbid();
    child.done = 1;
}

static LONG command(void)
{
    record();
    child.done = 1;
    return 7;
}

/* A seglist of one hunk that jumps to a function here: size, next, "jmp function". */
static BPTR fakeSeglist(ULONG* block, APTR function)
{
    UWORD* code = (UWORD*)&block[2];

    block[0] = 16;
    block[1] = 0;
    code[0]  = 0x4EF9;
    code[1]  = (UWORD)((ULONG)function >> 16);
    code[2]  = (UWORD)((ULONG)function & 0xFFFF);
    code[3]  = 0x4E71;
    CacheClearU();

    return MKBADDR(&block[1]);
}

/* This program's code is in use until `done` is set: it waits as long as it takes. */
static void waitFor(volatile ULONG* done, const char* what)
{
    int ticks;

    for (ticks = 0; (ticks < CHILD_TICKS) && (!*done); ticks += 5)
    {
        Delay(5);
    }
    if (!*done)
    {
        fails++;
        say("  %s DID NOT FINISH in 30 s   FAIL\n", what);
        say("  waiting for it; this program cannot stop before it does\n");
        flush();
        while (!*done)
        {
            Delay(50);
        }
    }
}

static void clearChild(void)
{
    child.stack = 9;
    child.task  = 9;
    child.flags = 9;
    child.alloc = 9;
    child.done  = 0;
}

static void showChild(int tag, const char* call, UBYTE before)
{
    char  what[80];
    ULONG flags = myFlags();

    sprintf(what, "%c1 a process made with %s runs", tag, call);
    check(what, child.done, 1);
    sprintf(what, "%c2 TX its stack is in PPC memory", tag);
    checkTX(what, child.stack, 0);
    sprintf(what, "%c3 TX its task structure is in PPC memory", tag);
    checkTX(what, child.task, 0);
    sprintf(what, "%c4 TX tc_Flags at its first instruction", tag);
    checkTX(what, child.flags, TF_PPC_FLAG);
    sprintf(what, "%c5 what it allocates is in PPC memory", tag);
    check(what, child.alloc, 1);
    sprintf(what, "%c6 this program's tc_Flags afterwards", tag);
    check(what, flags, before);
}

static void processes(void)
{
    static ULONG spare[8];              /* a longword boundary for the seglist's BPTR */
    ULONG*       block = (ULONG*)(((ULONG)spare + 3) & ~3UL);
    struct Task* me = FindTask(NULL);
    UBYTE        before = myFlags();
    ULONG        flags;
    LONG         result;

    say("\nProcesses that a PPC program starts:\n");

    clearChild();
    if (CreateNewProcTags(NP_Entry, (ULONG)childProc, NP_Name, (ULONG)"a1200tx child", NP_StackSize, CHILD_STACK, TAG_DONE))
    {
        waitFor(&child.done, "the process");
    }
    showChild('P', "CreateNewProc", before);

    clearChild();
    if (CreateProc("a1200tx child", 0, fakeSeglist(block, (APTR)childProc), CHILD_STACK))
    {
        waitFor(&child.done, "the process");
    }
    showChild('Q', "CreateProc", before);

    clearChild();
    me->tc_Flags &= ~TF_PPC_FLAG;
    if (CreateNewProcTags(NP_Entry, (ULONG)childProc, NP_Name, (ULONG)"a1200tx plain", NP_StackSize, CHILD_STACK, TAG_DONE))
    {
        waitFor(&child.done, "the process");
    }
    me->tc_Flags |= (before & TF_PPC_FLAG);
    checkTX("N1 TX tc_Flags of a process of a program without TF_PPC", child.flags, 0);

    clearChild();
    result = RunCommand(fakeSeglist(block, (APTR)command), CHILD_STACK, "\n", 1);
    flags  = myFlags();
    check("R1 RunCommand returns the command's 7", (ULONG)result, 7);
    checkTX("R2 TX the command's stack is in PPC memory", child.stack, 0);
    check("R3 this program's tc_Flags afterwards", flags, before);
    check("R4 what it allocates then is in PPC memory", whereAlloc(), 1);

    result = SystemTagList("Echo >NIL: a1200tx", NULL);
    flags  = myFlags();
    check("S1 SystemTagList(\"Echo ...\") returns 0", (ULONG)result, 0);
    check("S2 this program's tc_Flags afterwards", flags, before);
}

/* ---- Read() from the PPC ---- */

static UBYTE pattern(ULONG seed, ULONG at)
{
    return (UBYTE)((at * 7 + (at >> 8) * 13 + seed * 31) & 0x7F);       /* never FILL */
}

static int makeFile(const char* name, ULONG seed)
{
    static UBYTE data[FILE_BYTES];
    BPTR         file;
    LONG         i, written = 0;

    for (i = 0; i < FILE_BYTES; i++)
    {
        data[i] = pattern(seed, i);
    }
    if ((file = Open((STRPTR)name, MODE_NEWFILE)))
    {
        written = Write(file, data, FILE_BYTES);
        Close(file);
    }
    return written == FILE_BYTES;
}

struct Reader
{
    struct PPCArgs* args;               /* PPC memory: what the PPC gives Run68K */
    UBYTE*          buffer;             /* PPC memory */
    ULONG           d0, d2;
    LONG            error;
};

static int makeReader(struct Reader* reader)
{
    reader->args   = (struct PPCArgs*)AllocVec32(sizeof(struct PPCArgs), MEMF_PUBLIC | MEMF_CLEAR);
    reader->buffer = (UBYTE*)AllocVec32(BUFFER_BYTES, MEMF_PUBLIC | MEMF_CLEAR);

    return (reader->args) && (reader->buffer);
}

static void freeReader(struct Reader* reader)
{
    if (reader->args)
    {
        FreeVec32(reader->args);
    }
    if (reader->buffer)
    {
        FreeVec32(reader->buffer);
    }
}

/*
 * The PPC calls dos.library's Read(file, to, length). RunPPC gives the routine
 * PP_Regs[0] in r3 and [1] in r4 (lib/supportppc.s); for Run68K PP_Regs[1] is
 * d1, [2] d2, [3] d3 and [14] a6 (lib/functions68k.s).
 */
static void callFromPPC(struct Reader* reader, LONG offset, BPTR file, UBYTE* to, LONG length)
{
    struct PPCArgs run, call;                   /* on the stack first: DOSBase can be in PPC memory too */

    memset(&call, 0, sizeof(call));
    call.PP_Code     = (APTR)DOSBase;
    call.PP_Offset   = offset;                  /* LVO_READ or LVO_WRITE */
    call.PP_Regs[1]  = (ULONG)file;
    call.PP_Regs[2]  = (ULONG)to;
    call.PP_Regs[3]  = (ULONG)length;
    call.PP_Regs[14] = (ULONG)DOSBase;
    CopyMem(&call, reader->args, sizeof(call));

    memset(&run, 0, sizeof(run));
    run.PP_Code    = (APTR)readFn;
    run.PP_Regs[0] = (ULONG)PowerPCBase;
    run.PP_Regs[1] = (ULONG)reader->args;

    reader->error = RunPPC(&run);
    reader->d0    = run.PP_Regs[0];
    reader->d2    = run.PP_Regs[1];
}

static void readFromPPC(struct Reader* reader, BPTR file, UBYTE* to, LONG length)
{
    callFromPPC(reader, LVO_READ, file, to, length);
}

/* bytes from..to of the buffer that are not the file's from its place `at` on */
static ULONG wrongData(const UBYTE* buffer, LONG from, LONG to, ULONG seed, ULONG at)
{
    ULONG bad = 0;

    for (; from < to; from++, at++)
    {
        if (buffer[from] != pattern(seed, at))
        {
            bad++;
        }
    }
    return bad;
}

/* bytes from..to of the buffer that are no longer FILL */
static ULONG changed(const UBYTE* buffer, LONG from, LONG to)
{
    ULONG bad = 0;

    for (; from < to; from++)
    {
        if (buffer[from] != FILL)
        {
            bad++;
        }
    }
    return bad;
}

static struct
{
    volatile ULONG done, bad, reads;
    const char*    name;
    ULONG          seed;
} pairs[2];

static void readAgain(int which)
{
    struct Reader reader;
    BPTR          file = Open((STRPTR)pairs[which].name, MODE_OLDFILE);
    int           i;

    if ((makeReader(&reader)) && (file))
    {
        for (i = 0; i < PAIR_READS; i++)
        {
            memset(reader.buffer, FILL, BUFFER_BYTES);
            Seek(file, 0, OFFSET_BEGINNING);
            readFromPPC(&reader, file, reader.buffer, FILE_BYTES);
            if ((reader.error != PPERR_SUCCESS) || (reader.d0 != FILE_BYTES))
            {
                pairs[which].bad += FILE_BYTES;
            }
            else
            {
                pairs[which].bad += wrongData(reader.buffer, 0, FILE_BYTES, pairs[which].seed, 0);
            }
            pairs[which].reads++;
        }
    }
    if (file)
    {
        Close(file);
    }
    freeReader(&reader);
    Forbid();
    pairs[which].done = 1;
}

/* entered through NP_Entry, so not static */
void readFirst(void)  { readAgain(0); }
void readSecond(void) { readAgain(1); }

static void readPair(void)
{
    static const char* const name[2] = { "T:a1200tx.1", "T:a1200tx.2" };
    ULONG entry[2], bad = 0, count = 0;
    int   i, started[2];

    entry[0] = (ULONG)readFirst;
    entry[1] = (ULONG)readSecond;

    for (i = 0; i < 2; i++)
    {
        pairs[i].done  = 0;
        pairs[i].bad   = 0;
        pairs[i].reads = 0;
        pairs[i].name  = name[i];
        pairs[i].seed  = i + 2;
        started[i]     = makeFile(name[i], pairs[i].seed);
    }
    for (i = 0; i < 2; i++)
    {
        if (started[i])
        {
            started[i] = CreateNewProcTags(NP_Entry, entry[i], NP_Name, (ULONG)"a1200tx reader",
                                           NP_StackSize, CHILD_STACK, TAG_DONE) ? 1 : 0;
        }
    }
    for (i = 0; i < 2; i++)
    {
        if (started[i])
        {
            waitFor(&pairs[i].done, "a reader");
        }
        bad   += pairs[i].bad;
        count += pairs[i].reads;
    }
    check("D14 two processes read at the same time: reads", count, 2 * PAIR_READS);
    check("D14 ... wrong bytes", bad, 0);

    DeleteFile((STRPTR)name[0]);
    DeleteFile((STRPTR)name[1]);
}

static void reads(void)
{
    static const char name[] = "T:a1200tx.0";
    struct Reader     reader;
    UBYTE*            buffer;
    BPTR              file;
    ULONG             before, after, bad, lost;
    int               i;

    say("\nRead() called by the PPC, into PPC memory:\n");

    if (!makeFile(name, 1) || !(file = Open((STRPTR)name, MODE_OLDFILE)))
    {
        fails++;
        say("  no file in T:   FAIL\n");
        return;
    }
    if (!makeReader(&reader))
    {
        fails++;
        say("  AllocVec32 failed   FAIL\n");
    }
    else
    {
        buffer = reader.buffer;

        memset(buffer, FILL, BUFFER_BYTES);
        readFromPPC(&reader, file, buffer + 256, 4096);
        check("D1 RunPPC returns PPERR_SUCCESS", (ULONG)reader.error, PPERR_SUCCESS);
        check("D2 4096 bytes: d0", reader.d0, 4096);
        check("D3 ... wrong bytes", wrongData(buffer, 256, 256 + 4096, 1, 0), 0);
        bad = changed(buffer, 0, 256) + changed(buffer, 256 + 4096, BUFFER_BYTES);
        check("D4 ... bytes changed around them", bad, 0);
        check("D5 ... d2, the buffer's address", reader.d2, (ULONG)(buffer + 256));

        memset(buffer, FILL, BUFFER_BYTES);
        readFromPPC(&reader, file, buffer, 8192);
        check("D6 8192 bytes with 5904 left: d0", reader.d0, FILE_BYTES - 4096);
        check("D7 ... wrong bytes", wrongData(buffer, 0, FILE_BYTES - 4096, 1, 4096), 0);
        check("D8 ... bytes changed behind them", changed(buffer, FILE_BYTES - 4096, BUFFER_BYTES), 0);

        memset(buffer, FILL, BUFFER_BYTES);
        readFromPPC(&reader, file, buffer, 4096);
        check("D9 at the end of the file: d0", reader.d0, 0);
        check("D10 ... bytes changed", changed(buffer, 0, BUFFER_BYTES), 0);

        memset(buffer, FILL, BUFFER_BYTES);
        Seek(file, 0, OFFSET_BEGINNING);
        readFromPPC(&reader, file, buffer + 3, 1001);
        check("D11 1001 bytes to an odd address: d0", reader.d0, 1001);
        bad = wrongData(buffer, 3, 1004, 1, 0) + changed(buffer, 0, 3) + changed(buffer, 1004, BUFFER_BYTES);
        check("D12 ... wrong or changed bytes", bad, 0);

        bad    = 0;
        before = AvailMem(MEMF_ANY);
        for (i = 0; i < LEAK_READS; i++)
        {
            Seek(file, 0, OFFSET_BEGINNING);
            readFromPPC(&reader, file, buffer, 8192);
            if (reader.d0 != 8192)
            {
                bad++;
            }
        }
        after = AvailMem(MEMF_ANY);
        lost  = (before > after) ? before - after : 0;
        say("  %d reads of 8192 bytes: %lu bytes of memory less than before\n", LEAK_READS, lost);
        check("D13 reads that failed", bad, 0);
        check("D13 64 KB or more of memory lost", (lost >= LEAK_LIMIT), 0);
    }
    freeReader(&reader);
    Close(file);
    DeleteFile((STRPTR)name);

    readPair();
}

/* ---- the boards, the disk ---- */

static void showBoards(void)
{
    struct ConfigDev* board = NULL;
    int               n = 0;

    if (!(ExpansionBase = (struct ExpansionBase*)OpenLibrary("expansion.library", 0)))
    {
        return;
    }
    say("The boards that announced themselves:\n");
    while ((n < 32) && (board = FindConfigDev(board, -1, -1)))
    {
        say("  manufacturer %5lu, product %3lu, at %08lx, size %08lx\n", (ULONG)board->cd_Rom.er_Manufacturer,
            (ULONG)board->cd_Rom.er_Product, (ULONG)board->cd_BoardAddr, (ULONG)board->cd_BoardSize);
        n++;
    }
    CloseLibrary((struct Library*)ExpansionBase);
}

/* The device driver behind SYS: and the Mask its mountlist gives it. */
static void showDisk(void)
{
    struct DosList* entry;
    struct MsgPort* handler = NULL;
    ULONG           startup = 0;
    BPTR            lock;

    if ((lock = Lock("SYS:", ACCESS_READ)))
    {
        handler = ((struct FileLock*)BADDR(lock))->fl_Task;
        UnLock(lock);
    }
    if (handler)
    {
        entry = LockDosList(LDF_DEVICES | LDF_READ);
        while ((entry = NextDosEntry(entry, LDF_DEVICES)))
        {
            if (entry->dol_Task == handler)
            {
                startup = entry->dol_misc.dol_handler.dol_Startup;
                break;
            }
        }
        UnLockDosList(LDF_DEVICES | LDF_READ);
    }

    if ((startup > 64) && (startup < 0x40000000UL) && (TypeOfMem((APTR)(startup << 2))))
    {
        struct FileSysStartupMsg* message = (struct FileSysStartupMsg*)(startup << 2);
        UBYTE* from = (UBYTE*)BADDR(message->fssm_Device);
        ULONG* environ = (ULONG*)BADDR(message->fssm_Environ);
        char   name[32];
        int    i;

        for (i = 0; (i < 31) && (i < from[0]); i++)
        {
            name[i] = (char)from[i + 1];
        }
        name[i] = 0;
        say("SYS: is on %s unit %lu", name, message->fssm_Unit);
        if (environ && (environ[0] >= DE_DOSTYPE))
        {
            say(", dostype %08lx, Mask %08lx, MaxTransfer %08lx, BufMemType %lu", environ[DE_DOSTYPE], environ[DE_MASK],
                environ[DE_MAXTRANSFER], environ[DE_BUFMEMTYPE]);
        }
        say("\n");
    }
    else
    {
        say("SYS: is on a driver this program cannot find\n");
    }
}

/* ---- the 68k's windows on the PCI memory ---- */

#define MB              0x100000UL
#define STRIDES         4               /* 1, 2, 4 and 8 MB */
#define PLACES          4

static int   windowCount = -1;          /* measured: 0 all in reach, 1 or more moving windows, -1 not known */
static ULONG windowSize;                /* bytes, with 1 or more */

/*
 * Nanoseconds a read of a longword takes, for reads of these places in turn.
 * Only the stack is used in the loop: this program's own data can lie in PPC
 * memory, behind the windows it measures.
 */
static ULONG readTime(volatile ULONG** place, int places, ULONG rounds)
{
    struct EClockVal before, after;
    volatile ULONG   sink;
    ULONG            best = 0xFFFFFFFFUL, ticks, rate = 1, reads = rounds * places, left;
    int              attempt, i;

    for (attempt = 0; attempt < 3; attempt++)
    {
        Forbid();
        rate = ReadEClock(&before);
        for (left = rounds; left; left--)
        {
            for (i = 0; i < places; i++)
            {
                sink = *place[i];
            }
        }
        ReadEClock(&after);
        Permit();

        ticks = after.ev_lo - before.ev_lo;
        if (ticks < best)
        {
            best = ticks;
        }
    }
    if (best > 3000000UL)
    {
        return best / reads * (1000000000UL / rate);
    }
    return best * (1000000000UL / rate) / reads;
}

static struct MemHeader* ppcMemory(void)
{
    struct MemHeader *mh, *found = NULL;

    Forbid();
    for (mh = (struct MemHeader*)SysBase->MemList.lh_Head; mh->mh_Node.ln_Succ; mh = (struct MemHeader*)mh->mh_Node.ln_Succ)
    {
        if ((mh->mh_Attributes & MEMF_PPC)
            && ((!found) || ((ULONG)mh->mh_Upper - (ULONG)mh->mh_Lower > (ULONG)found->mh_Upper - (ULONG)found->mh_Lower)))
        {
            found = mh;
        }
    }
    Permit();

    return found;
}

/*
 * How many windows, and how large? A read in a part of the PCI memory that no
 * window shows costs an MMU exception and a window move, many times the time of
 * the read itself. So: read 1, 2, 3 and 4 places in turn, 1, 2, 4 and 8 MB
 * apart. As many places as there are windows go quickly at any distance, one
 * more is slow at a distance of a window's size or more. The PPC memory is only
 * read.
 */
static void measureWindows(void)
{
    struct MemHeader*   mh = ppcMemory();
    volatile ULONG*     place[PLACES];
    volatile ULONG      onStack = 1;
    ULONG               time[STRIDES][PLACES + 1];
    ULONG               base, upper, single, own, limit, distance;
    int                 most[STRIDES], whole[STRIDES];      /* places that go quickly; is one more known to be slow? */
    int                 s, n, i, windows, size, last = 1;

    say("\nThe 68k's view of the PCI memory (measured, not judged):\n");
    if ((!mh) || (OpenDevice(TIMERNAME, UNIT_MICROHZ, (struct IORequest*)&timer, 0)))
    {
        say("  no PPC memory or no timer.device\n");
        return;
    }
    TimerBase = (APTR)timer.tr_node.io_Device;

    upper = (ULONG)mh->mh_Upper;
    base  = ((ULONG)mh->mh_Lower + 16 * MB - 1) & ~(16 * MB - 1);
    if ((base >= upper) || (upper - base < 4))
    {
        base = ((ULONG)mh->mh_Lower + 3) & ~3UL;
    }

    place[0] = &onStack;
    own      = readTime(place, 1, 16384);
    place[0] = (volatile ULONG*)base;
    single   = readTime(place, 1, 16384);
    say("  a read of one longword: %lu ns in PPC memory, %lu ns on this program's stack\n", single, own);
    if (inPPC((APTR)&onStack))
    {
        say("  (the stack is in PPC memory too, so this says nothing about the cache)\n");
    }
    else if (single >= own + 100)
    {
        say("  so the 68k does not cache the PPC memory\n");
    }
    else
    {
        say("  THE 68k SEEMS TO CACHE THE PPC MEMORY\n");
    }

    limit = 3 * single + 3000;
    say("  reads in turn, ns each:       2 places  3 places  4 places\n");
    for (s = 0; s < STRIDES; s++)
    {
        distance = MB << s;
        most[s]  = 1;
        whole[s] = 0;
        for (n = 2; n <= PLACES; n++)
        {
            time[s][n] = 0;
            if (base + (n - 1) * distance + 4 > upper)
            {
                break;
            }
            for (i = 0; i < n; i++)
            {
                place[i] = (volatile ULONG*)(base + i * distance);
            }
            time[s][n] = readTime(place, n, 256);
            if ((time[s][n] > limit) && (!whole[s]))
            {
                whole[s] = 1;
            }
            if (!whole[s])
            {
                most[s] = n;
            }
            last = n;               /* the most places tried at this distance */
        }
        for (; n <= PLACES; n++)
        {
            time[s][n] = 0;
        }
        say("    %lu MB apart                 %8lu  %8lu  %8lu\n", distance / MB, time[s][2], time[s][3], time[s][4]);
    }
    CloseDevice((struct IORequest*)&timer);

    if (whole[STRIDES - 1])
    {
        windows = most[STRIDES - 1];
        for (size = 0; most[size] != windows; size++)
        {
        }
        distance = 1UL << size;
        if ((windows == 2) && (size == STRIDES - 1))
        {
            say("  => 2 windows of 8 MB, or one of 16 MB, moved when needed\n");
        }
        else
        {
            say("  => %d x %lu MB: %d window(s) of that size, moved when needed\n", windows, distance, windows);
            windowCount = windows;
            windowSize  = distance * MB;
        }
    }
    else if (last == PLACES)
    {
        say("  => no moving windows seen: all of it is in reach at once\n");
        windowCount = 0;
    }
    else
    {
        say("  => not enough PPC memory to tell\n");
    }
}

/* ---- data across the windows ---- */

/* "dcbf 0,r3", "sync", "lwz r3,0(r3)", "blr"; "stw r4,0(r3)", "dcbf 0,r3", "sync", "blr" */
static const ULONG peekCode[4] = { 0x7C0018ACUL, 0x7C0004ACUL, 0x80630000UL, 0x4E800020UL };
static const ULONG pokeCode[4] = { 0x90830000UL, 0x7C0018ACUL, 0x7C0004ACUL, 0x4E800020UL };

static ULONG* peekFn;
static ULONG* pokeFn;

#define PART            0x400000UL      /* one window of a TX, so three parts are never in reach at once */
#define PARTS           3
#define IN_TURN         2000
#define COPY_BYTES      65536UL

static ULONG peek(ULONG* address)
{
    struct PPCArgs run;

    memset(&run, 0, sizeof(run));
    run.PP_Code    = (APTR)peekFn;
    run.PP_Regs[0] = (ULONG)address;
    RunPPC(&run);

    return run.PP_Regs[0];
}

static void poke(ULONG* address, ULONG value)
{
    struct PPCArgs run;

    memset(&run, 0, sizeof(run));
    run.PP_Code    = (APTR)pokeFn;
    run.PP_Regs[0] = (ULONG)address;
    run.PP_Regs[1] = value;
    RunPPC(&run);
}

static ULONG mixed(ULONG seed, ULONG at)
{
    return (seed << 24) ^ (at * 0x01000193UL);
}

/* Writes places in every part in turn, then reads them in turn; `step` bytes between two places. */
static ULONG acrossParts(UBYTE* block, ULONG count, ULONG step, ULONG skew, ULONG seed)
{
    ULONG i, bad = 0;
    int   part;

    for (i = 0; i < count; i++)
    {
        for (part = 0; part < PARTS; part++)
        {
            *(volatile ULONG*)(block + part * PART + i * step + skew) = mixed(seed + part, i);
        }
    }
    for (i = 0; i < count; i++)
    {
        for (part = 0; part < PARTS; part++)
        {
            if (*(volatile ULONG*)(block + part * PART + i * step + skew) != mixed(seed + part, i))
            {
                bad++;
            }
        }
    }
    return bad;
}

static UBYTE* moveBlock;                /* PPC memory over three windows; the stress check uses it too */

static void across(void)
{
    ULONG  i, bad;
    int    part;

    say("\nPPC memory in three parts 4 MB apart, used in turn:\n");
    if (!(moveBlock = (UBYTE*)AllocVec32(PARTS * PART, MEMF_PUBLIC)))
    {
        say("  no %lu MB of PPC memory in one piece: not checked\n", PARTS * PART / MB);
        return;
    }
    say("  the block is at %08lx\n", (ULONG)moveBlock);

    check("V1 longwords, written and read by the 68k: wrong", acrossParts(moveBlock, IN_TURN, 4, 0, 1), 0);
    check("V2 the same at odd addresses: wrong", acrossParts(moveBlock, IN_TURN, 8, 1, 5), 0);

    for (i = 0, bad = 0; i < 8; i++)
    {
        for (part = 0; part < PARTS; part++)
        {
            peek((ULONG*)(moveBlock + part * PART + i * 0x10000));
        }
        for (part = 0; part < PARTS; part++)
        {
            *(volatile ULONG*)(moveBlock + part * PART + i * 0x10000) = mixed(13 + part, i);
        }
        for (part = 0; part < PARTS; part++)
        {
            if (peek((ULONG*)(moveBlock + part * PART + i * 0x10000)) != mixed(13 + part, i))
            {
                bad++;
            }
        }
    }
    check("V3 longwords the 68k wrote, read by the PPC: wrong", bad, 0);

    for (i = 0, bad = 0; i < 8; i++)
    {
        for (part = 0; part < PARTS; part++)
        {
            poke((ULONG*)(moveBlock + part * PART + i * 0x10000), mixed(17 + part, i));
        }
        for (part = 0; part < PARTS; part++)
        {
            if (*(volatile ULONG*)(moveBlock + part * PART + i * 0x10000) != mixed(17 + part, i))
            {
                bad++;
            }
        }
    }
    check("V4 longwords the PPC wrote, read by the 68k: wrong", bad, 0);
}

/* ---- the disk and PPC memory ---- */

#define DISK_BYTES      65536UL

/* Amiga memory for certain: this program's own data can be in PPC memory */
static UBYTE* amigaBlock(ULONG size)
{
    return (UBYTE*)AllocMem(size, MEMF_CHIP | MEMF_PUBLIC);
}

static ULONG wrongLongs(const ULONG* longs, ULONG count, ULONG seed)
{
    ULONG i, bad = 0;

    for (i = 0; i < count; i++)
    {
        if (longs[i] != mixed(seed, i))
        {
            bad++;
        }
    }
    return bad;
}

/* the whole file by way of `memory`; returns what Read() or Write() returned */
static LONG wholeFile(const char* name, int writing, UBYTE* memory)
{
    BPTR file;
    LONG mode = writing ? MODE_NEWFILE : MODE_OLDFILE;
    LONG done = -1;

    if ((file = Open((STRPTR)name, mode)))
    {
        if (writing)
        {
            done = Write(file, memory, DISK_BYTES);
        }
        else
        {
            done = Read(file, memory, DISK_BYTES);
        }
        Close(file);
    }
    return done;
}

static void diskAndMemory(const char* place)
{
    struct Reader reader;
    char          name[40], what[80];
    UBYTE*        amiga = amigaBlock(DISK_BYTES);
    ULONG*        ppc;
    ULONG         i;
    LONG          done;
    BPTR          file;

    sprintf(name, "%sa1200tx.dat", place);
    say("\n%s and PPC memory, 64 KB:\n", place);

    reader.args   = (struct PPCArgs*)AllocVec32(sizeof(struct PPCArgs), MEMF_PUBLIC | MEMF_CLEAR);
    reader.buffer = (UBYTE*)AllocVec32(DISK_BYTES, MEMF_PUBLIC | MEMF_CLEAR);
    ppc           = (ULONG*)reader.buffer;
    if ((!amiga) || (!reader.args) || (!ppc))
    {
        say("  not enough memory: not checked\n");
    }
    else
    {
        for (i = 0; i < DISK_BYTES / 4; i++)
        {
            ((ULONG*)amiga)[i] = mixed(21, i);
        }
        if (wholeFile(name, 1, amiga) != DISK_BYTES)
        {
            say("  %s could not be written: not checked\n", name);
        }
        else
        {
            /* the 68k's own calls straight to and from PPC memory: what the driver can do, no fault of the library */
            memset(ppc, FILL, DISK_BYTES);
            done = wholeFile(name, 0, (UBYTE*)ppc);
            say("  the 68k's Read() straight into PPC memory: %ld bytes, %lu of 16384 longwords wrong (not judged)\n", done,
                wrongLongs(ppc, DISK_BYTES / 4, 21));

            memset(ppc, FILL, DISK_BYTES);
            if ((file = Open((STRPTR)name, MODE_OLDFILE)))
            {
                readFromPPC(&reader, file, (UBYTE*)ppc, DISK_BYTES);
                Close(file);
            }
            sprintf(what, "K1 the PPC's Read() from %s: wrong longwords", place);
            check(what, wrongLongs(ppc, DISK_BYTES / 4, 21), 0);

            for (i = 0; i < DISK_BYTES / 4; i++)
            {
                ppc[i] = mixed(25, i);
            }
            done = wholeFile(name, 1, (UBYTE*)ppc);
            memset(amiga, 0, DISK_BYTES);
            wholeFile(name, 0, amiga);
            say("  the 68k's Write() straight from PPC memory: %ld bytes, %lu of 16384 longwords wrong (not judged)\n", done,
                wrongLongs((ULONG*)amiga, DISK_BYTES / 4, 25));

            for (i = 0; i < DISK_BYTES / 4; i++)
            {
                ppc[i] = mixed(29, i);
            }
            if ((file = Open((STRPTR)name, MODE_NEWFILE)))
            {
                callFromPPC(&reader, LVO_WRITE, file, (UBYTE*)ppc, DISK_BYTES);
                Close(file);
            }
            memset(amiga, 0, DISK_BYTES);
            wholeFile(name, 0, amiga);
            sprintf(what, "K2 the PPC's Write() to %s: wrong longwords", place);
            check(what, wrongLongs((ULONG*)amiga, DISK_BYTES / 4, 29), 0);
            check("K3 what that Write() returned", reader.d0, DISK_BYTES);
            check("K4 d2 after it, as it was: 1 for yes", reader.d2 == (ULONG)ppc, 1);
        }
        DeleteFile((STRPTR)name);
    }
    if (reader.args)
    {
        FreeVec32(reader.args);
    }
    if (reader.buffer)
    {
        FreeVec32(reader.buffer);
    }
    if (amiga)
    {
        FreeMem(amiga, DISK_BYTES);
    }
}

/* What a DMA driver is told about a buffer in PPC memory. */
static void showDMA(void)
{
    ULONG* block = (ULONG*)AllocVec32(DISK_BYTES, MEMF_PUBLIC | MEMF_CLEAR);
    ULONG  length = DISK_BYTES;
    APTR   physical;

    if (block)
    {
        physical = CachePreDMA(block, &length, 0);
        CachePostDMA(block, &length, 0);
        say("\nCachePreDMA of 64 KB at %08lx: %08lx, %lu bytes (not judged)\n", (ULONG)block, (ULONG)physical, length);
        FreeVec32(block);
    }
}

/* ---- programs from a disk ---- */

#define HUNK_LONGS      16384UL         /* 64 KB a hunk: large enough for a driver to put it straight in its place */
#define NAME_AT         8178UL          /* the name lies across byte 98304 of the file, a part's end in the library's search */
#define LOAD_TIMES      5
#define MARK_PPC        1               /* protection bits 16 and 17: the library's marks */
#define MARK_68K        2

/* each file made has its own number: what an earlier load left in memory is wrong for the next file */
static ULONG programNumber[2];

/* longword `at` of a hunk; its first byte is 0x10 to 0x2f, no letter, so none of the names is in there by accident */
static ULONG hunkLong(int hunk, ULONG at, int forPPC)
{
    static const char name[16] = "powerpc.library";

    if (hunk && forPPC)
    {
        if (at < 2)
        {
            return addCode[at];
        }
        if ((at >= NAME_AT) && (at < NAME_AT + 4))
        {
            at = (at - NAME_AT) * 4;
            return ((ULONG)(UBYTE)name[at] << 24) | ((ULONG)(UBYTE)name[at + 1] << 16) | ((ULONG)(UBYTE)name[at + 2] << 8)
                   | (ULONG)(UBYTE)name[at + 3];
        }
    }
    return ((ULONG)(hunk + 1) << 28) | (programNumber[forPPC] << 20) | (at * 37);
}

/* A program file of two hunks, code and data; it is only loaded, never run as a whole. */
static int makeProgram(const char* name, int forPPC)
{
    static const ULONG head[10] = { 1011, 0, 2, 0, 1, HUNK_LONGS, HUNK_LONGS, 1001, HUNK_LONGS, 0 };
    static ULONG made;
    ULONG* block = (ULONG*)amigaBlock(4096);
    ULONG  at, i;
    LONG   bad = 0;
    int    hunk;
    BPTR   file;

    if (!block)
    {
        return 0;
    }
    programNumber[forPPC] = ++made & 15;
    if ((file = Open((STRPTR)name, MODE_NEWFILE)))
    {
        for (i = 0; i < 9; i++)
        {
            block[i] = head[i];
        }
        bad += (Write(file, block, 36) != 36);
        for (hunk = 0; hunk < 2; hunk++)
        {
            for (at = 0; at < HUNK_LONGS; at += 1024)
            {
                for (i = 0; i < 1024; i++)
                {
                    block[i] = hunkLong(hunk, at + i, forPPC);
                }
                bad += (Write(file, block, 4096) != 4096);
            }
            block[0] = 1010;            /* HUNK_END, and for the first hunk the next one's HUNK_DATA */
            block[1] = 1002;
            block[2] = HUNK_LONGS;
            i = hunk ? 4 : 12;
            bad += (Write(file, block, i) != (LONG)i);
        }
        Close(file);
    }
    else
    {
        bad = 1;
    }
    FreeMem(block, 4096);

    return bad == 0;
}

static LONG markOf(const char* name)
{
    struct FileInfoBlock* fib = (struct FileInfoBlock*)AllocDosObject(DOS_FIB, NULL);
    BPTR lock;
    LONG mark = -1;

    if (fib)
    {
        if ((lock = Lock((STRPTR)name, ACCESS_READ)))
        {
            if (Examine(lock, fib))
            {
                mark = (fib->fib_Protection >> 16) & 3;
            }
            UnLock(lock);
        }
        FreeDosObject(DOS_FIB, fib);
    }
    return mark;
}

struct Loaded
{
    ULONG failed, wrong, first, second, result;
    LONG  error;
};

/* One LoadSeg() of a file of makeProgram's: what came out is added to `all`. */
static void loadOnce(const char* name, int forPPC, struct Loaded* all)
{
    struct Task*   me = FindTask(NULL);
    UBYTE          before = (UBYTE)(me->tc_Flags & TF_PPC_FLAG);
    struct PPCArgs run;
    BPTR           seg = LoadSeg((STRPTR)name), next;
    ULONG*         longs;
    ULONG          at;
    int            hunk;

    if (!seg)
    {
        all->error = IoErr();
        all->failed++;
    }
    me->tc_Flags = (UBYTE)((me->tc_Flags & ~TF_PPC_FLAG) | before);     /* the loader leaves the flag off or on */

    for (hunk = 0, next = seg; next; hunk++)
    {
        longs = (ULONG*)BADDR(next);
        next  = (BPTR)longs[0];
        longs++;
        if (hunk > 1)
        {
            all->wrong += HUNK_LONGS;
            break;
        }
        for (at = 0; at < HUNK_LONGS; at++)
        {
            if (longs[at] != hunkLong(hunk, at, forPPC))
            {
                all->wrong++;
            }
        }
        if (!hunk)
        {
            all->first += inPPC((APTR)longs);
        }
        else
        {
            all->second += inPPC((APTR)longs);
            if ((forPPC) && (inPPC((APTR)longs)) && (longs[0] == addCode[0]) && (longs[1] == addCode[1]))
            {
                memset(&run, 0, sizeof(run));
                run.PP_Code    = (APTR)longs;
                run.PP_Regs[0] = 41;
                RunPPC(&run);
                all->result += run.PP_Regs[0];
            }
        }
    }
    if (seg)
    {
        UnLoadSeg(seg);
    }
}

static void programs(const char* place, char letter)
{
    struct Loaded all;
    char          name[40], what[80];
    const char*   kind;
    int           forPPC, i, marks, n;

    say("\nPrograms loaded from %s, %d times each as a new file and %d times more:\n", place, LOAD_TIMES, LOAD_TIMES);
    for (forPPC = 0; forPPC < 2; forPPC++)
    {
        kind = forPPC ? "PPC" : "68k";
        n    = 6 * forPPC + 1;
        sprintf(name, "%sa1200tx.%s", place, kind);
        if (!makeProgram(name, forPPC))
        {
            say("  %s could not be written: not checked\n", name);
            DeleteFile((STRPTR)name);
            continue;
        }
        SetProtection((STRPTR)name, 3UL << 16);
        marks = (markOf(name) == 3);

        memset(&all, 0, sizeof(all));
        for (i = 0; i < 2 * LOAD_TIMES; i++)
        {
            if (i < LOAD_TIMES)
            {
                SetProtection((STRPTR)name, 0);
            }
            loadOnce(name, forPPC, &all);
        }

        sprintf(what, "%c%d a %s program: loads that failed", letter, n++, kind);
        check(what, all.failed, 0);
        if (all.failed)
        {
            say("     the last error: %ld\n", all.error);
        }
        sprintf(what, "%c%d ... wrong longwords", letter, n++);
        check(what, all.wrong, 0);
        if (all.failed == 2 * LOAD_TIMES)
        {
            n += 3;
        }
        else
        {
            sprintf(what, "%c%d TX ... its first hunk was in PPC memory", letter, n++);
            checkTX(what, all.first, 0);
            sprintf(what, "%c%d ... its second hunk was in PPC memory", letter, n++);
            if (forPPC)
            {
                check(what, all.second, 2 * LOAD_TIMES - all.failed);
                sprintf(what, "%c%d ... the PPC runs the code in it: the sum of r3", letter, n++);
                check(what, all.result, 42 * (2 * LOAD_TIMES - all.failed));
            }
            else
            {
                checkTX(what, all.second, 0);
                n++;
            }
        }
        if (marks)
        {
            sprintf(what, "%c%d ... the library's mark on the file", letter, n++);
            check(what, (ULONG)markOf(name), forPPC ? MARK_PPC : MARK_68K);
        }
        else
        {
            say("  %s keeps no marks: every load there is as of a new file\n", place);
            n++;
        }
        DeleteFile((STRPTR)name);
    }
}

/* A real command from the disk, without a mark: a copy of C:Version, in a new Shell. */
static void realCommand(void)
{
    static const char copy[] = "SYS:a1200tx.cmd";
    UBYTE* block = amigaBlock(4096);
    BPTR   from, to;
    LONG   got = -1, bad = 0, result = -1;
    int    i;

    say("\nA command from the disk (a copy of C:Version):\n");
    if (block && (from = Open("C:Version", MODE_OLDFILE)))
    {
        if ((to = Open((STRPTR)copy, MODE_NEWFILE)))
        {
            while ((got = Read(from, block, 4096)) > 0)
            {
                bad += (Write(to, block, got) != got);
            }
            Close(to);
        }
        Close(from);
    }
    if (block)
    {
        FreeMem(block, 4096);
    }
    if (got || bad)
    {
        say("  it could not be copied to SYS:: not checked\n");
    }
    else
    {
        SetProtection((STRPTR)copy, 0);
        for (i = 0; i < 3; i++)
        {
            result = SystemTagList("SYS:a1200tx.cmd >NIL: exec.library", NULL);
            if (result)
            {
                break;
            }
        }
        check("C1 it runs three times: the return code", (ULONG)result, 0);
    }
    DeleteFile((STRPTR)copy);
}

/*
 * Libraries from LIBS: that are not in memory yet. Another process loads them,
 * ramlib, on its own small stack and by the same patched LoadSeg.
 */
static void realLibraries(void)
{
    static const char* const names[] = { "asl.library", "diskfont.library", "commodities.library", "datatypes.library",
                                         "amigaguide.library", "rexxsyslib.library", "locale.library", "iffparse.library" };
    struct Library* opened;
    char            path[40];
    ULONG           tried = 0, bad = 0;
    BPTR            lock;
    int             i;

    say("\nLibraries from the disk:\n");
    for (i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++)
    {
        if (findLibrary(names[i]))
        {
            continue;
        }
        sprintf(path, "LIBS:%s", names[i]);
        if (!(lock = Lock(path, ACCESS_READ)))
        {
            continue;
        }
        UnLock(lock);

        tried++;
        if ((opened = OpenLibrary(names[i], 0)))
        {
            say("  %s opened\n", names[i]);
            CloseLibrary(opened);
        }
        else
        {
            say("  %s DID NOT OPEN\n", names[i]);
            bad++;
        }
    }
    if (tried)
    {
        check("C2 libraries that did not open", bad, 0);
    }
    else
    {
        say("  all of them are in memory already: not checked\n");
    }
}

/* ---- all of it at the same time ---- */

#define STRESS_LOADS    10

static struct
{
    volatile ULONG stop, moverDone, moverBad, moverRounds, readerDone, readerBad, readerRounds;
} stress;

/* entered through NP_Entry, so not static: moves the windows all the time */
void stressMover(void)
{
    while (!stress.stop)
    {
        stress.moverBad += acrossParts(moveBlock, 100, 4, 0, stress.moverRounds & 31);
        stress.moverRounds++;
        Delay(1);
    }
    Forbid();
    stress.moverDone = 1;
}

void stressReader(void)
{
    struct Reader reader;
    BPTR          file = Open("T:a1200tx.4", MODE_OLDFILE);

    if ((makeReader(&reader)) && (file))
    {
        while (!stress.stop)
        {
            memset(reader.buffer, FILL, BUFFER_BYTES);
            Seek(file, 0, OFFSET_BEGINNING);
            readFromPPC(&reader, file, reader.buffer, FILE_BYTES);
            stress.readerBad += wrongData(reader.buffer, 0, FILE_BYTES, 4, 0);
            stress.readerRounds++;
        }
    }
    if (file)
    {
        Close(file);
    }
    freeReader(&reader);
    Forbid();
    stress.readerDone = 1;
}

static void together(const char* place)
{
    static const char* const kinds[2] = { "68k", "PPC" };
    struct Loaded all;
    char          name[2][40];
    ULONG         entry[2], before, after, lost = 0;
    int           i, forPPC, made, started[2];

    say("\nLoads from %s while one process moves the windows and the PPC reads a file:\n", place);
    if (!moveBlock)
    {
        say("  not checked: no block of PPC memory\n");
        return;
    }
    for (forPPC = 0, made = 1; forPPC < 2; forPPC++)
    {
        sprintf(name[forPPC], "%sa1200tx.%s", place, kinds[forPPC]);
        made &= makeProgram(name[forPPC], forPPC);
    }
    if (made && makeFile("T:a1200tx.4", 4))
    {
        memset((APTR)&stress, 0, sizeof(stress));
        memset(&all, 0, sizeof(all));
        entry[0]   = (ULONG)stressMover;
        entry[1]   = (ULONG)stressReader;
        started[0] = CreateNewProcTags(NP_Entry, entry[0], NP_Name, (ULONG)"a1200tx mover", NP_StackSize, CHILD_STACK, TAG_DONE) ? 1 : 0;
        started[1] = CreateNewProcTags(NP_Entry, entry[1], NP_Name, (ULONG)"a1200tx reader", NP_StackSize, CHILD_STACK, TAG_DONE) ? 1 : 0;
        Delay(10);

        before = AvailMem(MEMF_ANY);
        for (i = 0; i < STRESS_LOADS; i++)
        {
            for (forPPC = 0; forPPC < 2; forPPC++)
            {
                SetProtection((STRPTR)name[forPPC], 0);
                loadOnce(name[forPPC], forPPC, &all);
            }
        }
        after = AvailMem(MEMF_ANY);
        if (before > after)
        {
            lost = before - after;
        }

        stress.stop = 1;
        if (started[0])
        {
            waitFor(&stress.moverDone, "the mover");
        }
        if (started[1])
        {
            waitFor(&stress.readerDone, "the reader");
        }
        say("  %d loads, %lu rounds of moving, %lu reads by the PPC, %lu bytes of memory less than before\n", 2 * STRESS_LOADS,
            stress.moverRounds, stress.readerRounds, lost);
        check("X1 loads that failed", all.failed, 0);
        if (all.failed)
        {
            say("     the last error: %ld\n", all.error);
        }
        check("X2 wrong longwords in the programs", all.wrong, 0);
        check("X3 wrong longwords of the mover", stress.moverBad, 0);
        check("X4 wrong bytes of the reader", stress.readerBad, 0);
        check("X5 256 KB or more of memory lost", (lost >= 0x40000UL), 0);
    }
    else
    {
        say("  the files could not be written: not checked\n");
    }
    DeleteFile("T:a1200tx.4");
    DeleteFile((STRPTR)name[0]);
    DeleteFile((STRPTR)name[1]);
}

/* ---- a1200tx windows: more than one place in PPC memory in one instruction ---- */

#define JOB_ROUNDS      50
#define JOB_TICKS       500             /* 10 s */
#define BY_RUNPPC       0
#define BY_MOVE         1
#define BY_COPYMEM      2
#define MOVE_L          0x2290          /* move.l (a0),(a1) */
#define RTS             0x4E75
#define NOP             0x4E71

typedef void (*Mover)(UBYTE* from __asm("a0"), UBYTE* to __asm("a1"));

static struct
{
    volatile ULONG  done, stop, rounds, wrong;
    ULONG           kind;
    UBYTE*          from;
    UBYTE*          to;
    volatile UWORD* code;               /* MOVE_L and RTS */
    UBYTE*          args[4];
} job;

/* a byte at a time, which is never across an edge */
static void putBytes(volatile UBYTE* to, ULONG value)
{
    to[0] = (UBYTE)(value >> 24);
    to[1] = (UBYTE)(value >> 16);
    to[2] = (UBYTE)(value >> 8);
    to[3] = (UBYTE)value;
}

static ULONG getBytes(const volatile UBYTE* from)
{
    ULONG value = from[0];

    value = (value << 8) | from[1];
    value = (value << 8) | from[2];

    return (value << 8) | from[3];
}

/* RunPPC with its PPCArgs at this place: 1 when "addi r3,r3,1" did not come back right */
static ULONG runThere(UBYTE* place, ULONG value)
{
    volatile ULONG* longs = (volatile ULONG*)place;
    struct PPCArgs* args  = (struct PPCArgs*)place;
    volatile ULONG  code  = (ULONG)addFn;       /* on the stack, as every value here */
    ULONG           i;

    for (i = 0; i < sizeof(struct PPCArgs) / 4; i++)
    {
        longs[i] = 0;
    }
    args->PP_Code    = (APTR)code;
    args->PP_Regs[0] = value;
    if (RunPPC(args) != PPERR_SUCCESS)
    {
        return 1;
    }
    return args->PP_Regs[0] != value + 1;
}

static ULONG copyThere(UBYTE* from, UBYTE* to, ULONG seed)
{
    volatile ULONG* longs = (volatile ULONG*)from;
    ULONG           i;

    for (i = 0; i < COPY_BYTES / 4; i++)
    {
        longs[i] = mixed(seed, i);
    }
    CopyMem(from, to, COPY_BYTES);

    return wrongLongs((ULONG*)to, COPY_BYTES / 4, seed) != 0;
}

/* entered through NP_Entry, so not static: one step, JOB_ROUNDS times */
void jobProcess(void)
{
    UBYTE* from = job.from;
    UBYTE* to   = job.to;
    ULONG  value, wrong;

    while ((job.rounds < JOB_ROUNDS) && (!job.stop))
    {
        value = mixed(33 + job.kind, job.rounds + 1);
        if (job.kind == BY_RUNPPC)
        {
            wrong = runThere(job.args[job.rounds & 3], value);
        }
        else if (job.kind == BY_COPYMEM)
        {
            wrong = copyThere(from, to, job.rounds + 1);
        }
        else
        {
            putBytes(from, value);
            putBytes(to, ~value);
            ((Mover)job.code)(from, to);
            wrong = (getBytes(to) != value);
        }
        job.wrong += wrong;
        job.rounds++;
    }
    Forbid();
    job.done = 1;
}

static int jobDone(void)
{
    int ticks;

    for (ticks = 0; (ticks < JOB_TICKS) && (!job.done); ticks += 5)
    {
        Delay(5);
    }
    return job.done != 0;
}

/* One step. Returns 1 when it came to its end by itself. `code` is where the instruction goes. */
static int step(const char* what, ULONG kind, UBYTE* from, UBYTE* to, volatile UWORD* code)
{
    ULONG entry = (ULONG)jobProcess;

    say("\n  %s\n", what);
    say("    from %08lx to %08lx, the instruction at %08lx: starting ...\n", (ULONG)from, (ULONG)to, (ULONG)code);
    flush();

    if (code)
    {
        code[0] = MOVE_L;
        code[1] = RTS;
        CacheClearU();
    }
    job.done   = 0;
    job.stop   = 0;
    job.rounds = 0;
    job.wrong  = 0;
    job.kind   = kind;
    job.from   = from;
    job.to     = to;
    job.code   = code;
    if (!CreateNewProcTags(NP_Entry, entry, NP_Name, (ULONG)"a1200tx step", NP_StackSize, CHILD_STACK, NP_Priority, -1, TAG_DONE))
    {
        say("    no process: not checked\n");
        return 0;
    }
    if (jobDone())
    {
        check("  it ended; rounds with wrong data", job.wrong, 0);
        flush();
        return 1;
    }

    say("    NOT ENDED after 10 s, in round %lu of %d\n", job.rounds + 1, JOB_ROUNDS);
    flush();
    job.stop = 1;
    if (code)
    {
        code[0] = NOP;
        CacheClearU();
    }
    if (jobDone())
    {
        say("    it ended without the instruction, so that was repeated all the time (not judged)\n");
        flush();
        return 0;
    }
    fails++;
    say("    IT CANNOT BE ENDED   FAIL\n");
    say("    Please reset the Amiga, and send %s\n", WINDOWS_LOG);
    flush();
    for (;;)
    {
        Delay(50);                      /* this program's code is in use */
    }
}

static void windowsRun(void)
{
    ULONG           size, edge;
    UBYTE           *block, *amiga;
    UBYTE*          place[3];
    volatile UWORD* amigaCode;
    volatile UWORD* ppcMemoryCode;
    int             bothSides;          /* are both sides of an edge in reach at once? */

    measureWindows();
    size      = (windowCount > 0) ? windowSize : PART;
    bothSides = (windowCount == 0) || (windowCount > 1) || (!tx);

    block = (UBYTE*)AllocVec32(3 * size, MEMF_PUBLIC);
    amiga = amigaBlock(64);
    say("\nMore than one place in PPC memory in one instruction, %d times each:\n", JOB_ROUNDS);
    if ((!block) || (!amiga))
    {
        say("  no %lu MB of PPC memory in one piece: not checked\n", 3 * size / MB);
    }
    else
    {
        /* the first edge of a window with 8 KB of the block before it; three windows' reach */
        edge          = ((ULONG)block + 8192 + size - 1) & ~(size - 1);
        place[0]      = (UBYTE*)(edge - 4096);
        place[1]      = (UBYTE*)(edge + 4096);
        place[2]      = (UBYTE*)(edge + size + 4096);
        amigaCode     = (volatile UWORD*)amiga;
        ppcMemoryCode = (volatile UWORD*)(place[2] + 1024);
        say("  the block is at %08lx, the edges at %08lx and %08lx\n", (ULONG)block, edge, edge + size);
        say("  Each step is in %s before it is done.\n", WINDOWS_LOG);
        say("  If the Amiga stops, reset it and send that file.\n");

        job.args[0] = place[0];
        job.args[1] = place[1];
        job.args[2] = (UBYTE*)(edge - 72);          /* half of it on either side */
        job.args[3] = place[2];
        step("W1 RunPPC, its PPCArgs in PPC memory: before, after and across an edge, and further on", BY_RUNPPC, NULL, NULL, NULL);
        if (step("W2 move.l (a0),(a1), two places", BY_MOVE, place[0], place[1], amigaCode))
        {
            step("W3 CopyMem of 64 KB, two places", BY_COPYMEM, place[1], place[2], NULL);
        }
        else
        {
            say("\n  W3 left out: CopyMem could not be ended\n");
        }
        if (bothSides)
        {
            step("W4 move.l (a0),(a1), the source across an edge", BY_MOVE, (UBYTE*)(edge - 2), amiga + 32, amigaCode);
            step("W5 move.l (a0),(a1), the destination across an edge", BY_MOVE, amiga + 32, (UBYTE*)(edge - 2), amigaCode);
        }
        else
        {
            say("\n  W4, W5 and W7 left out: across an edge they could stop the Amiga here\n");
        }
        step("W6 move.l (a0),(a1), two places, the instruction in a third", BY_MOVE, place[0], place[1], ppcMemoryCode);
        if (bothSides)
        {
            step("W7 move.l (a0),(a1), the source across an edge, the destination in a third place", BY_MOVE,
                 (UBYTE*)(edge - 2), place[2], amigaCode);
        }
        say("\n  All steps are done.\n");
    }
    if (block)
    {
        FreeVec32(block);
    }
    if (amiga)
    {
        FreeMem(amiga, 64);
    }
}

/* a routine for the PPC, in PPC memory */
static ULONG* ppcCode(const ULONG* code, ULONG bytes)
{
    ULONG* memory = (ULONG*)AllocVec32(bytes, MEMF_PUBLIC | MEMF_CLEAR);
    ULONG  words[64];                   /* on the stack: this program's data can be in PPC memory too */
    ULONG  i;

    for (i = 0; i < bytes / 4; i++)
    {
        words[i] = code[i];
    }
    for (i = 0; memory && (i < bytes / 4); i++)
    {
        memory[i] = words[i];
    }
    return memory;
}

static void plainRun(void)
{
    processes();
    flush();
    reads();
    flush();
    measureWindows();
    flush();
    across();
    flush();
    programs("T:", 'L');
    flush();
    programs("SYS:", 'G');
    flush();
    realCommand();
    flush();
    realLibraries();
    flush();
    showDMA();
    flush();
    diskAndMemory("T:");
    flush();
    diskAndMemory("SYS:");
    flush();
    together("SYS:");
    flush();
}

int main(int argc, char** argv)
{
    struct PPCArgs args;
    ULONG*         code[4];
    int            i, missing = 0, windowsOnly = 0;
    const char*    which = "";

    if (argc > 1)
    {
        windowsOnly = !strcmp(argv[1], "windows");
        if ((!windowsOnly) || (argc > 2))
        {
            printf("Usage: a1200tx, or a1200tx windows\n");
            return 5;
        }
    }
    if (windowsOnly)
    {
        which = " windows";
        if (!(kept = (char*)amigaBlock(KEPT_BYTES)))
        {
            printf("no memory for the log\n");
            return 20;
        }
    }
    else
    {
        logFile = fopen("RAM:a1200tx.log", "w");    /* stays NULL when the output is sent to that very file */
    }
    say("a1200tx 3%s -- powerpc.library on an A1200 with a Mediator TX. Please send this whole text.\n\n", which);

    PowerPCBase = (struct PPCBase*)OpenLibrary("powerpc.library", 15);
    showMachine();
    showBoards();
    showDisk();
    flush();

    if (!PowerPCBase)
    {
        say("\n  powerpc.library would not open; please write down the text of its requester too\n\nFAIL\n");
        return 20;
    }

    code[0] = addFn  = ppcCode(addCode, sizeof(addCode));
    code[1] = readFn = ppcCode(readCode, sizeof(readCode));
    code[2] = peekFn = ppcCode(peekCode, sizeof(peekCode));
    code[3] = pokeFn = ppcCode(pokeCode, sizeof(pokeCode));
    for (i = 0; i < 4; i++)
    {
        missing |= !code[i];
    }
    if (missing)
    {
        say("  AllocVec32 failed\n\nFAIL\n");
        CloseLibrary((struct Library*)PowerPCBase);
        return 20;
    }
    CacheClearU();

    say("\nThe library:\n");
    memset(&args, 0, sizeof(args));
    args.PP_Code    = (APTR)addFn;
    args.PP_Regs[0] = 41;
    RunPPC(&args);
    check("H1 RunPPC into a function of ours: r3", args.PP_Regs[0], 42);
    checkTX("M1 TX the PPC memory's priority", (ULONG)ppcMemoryPriority(), (ULONG)TX_PRIORITY);
    check("M2 what this program allocates is in PPC memory", whereAlloc(), 1);
    flush();
    if (!windowsOnly)
    {
        plainRun();
    }
    else if (keptOnDisk == keptLength)
    {
        windowsRun();
    }
    else
    {
        say("  %s cannot be written, so nothing is done\n", WINDOWS_LOG);
        fails++;
    }

    if (moveBlock)
    {
        FreeVec32(moveBlock);
    }
    for (i = 0; i < 4; i++)
    {
        FreeVec32(code[i]);
    }
    CloseLibrary((struct Library*)PowerPCBase);

    if (!tx)
    {
        say("\nNot an A1200 with a Mediator TX: what is marked TX was not checked.\n");
    }
    if (fails)
    {
        say("\n%d checks failed\nFAIL\n", fails);
    }
    else
    {
        say("\nPASS\n");
    }
    if (logFile)
    {
        fclose(logFile);
        logFile = NULL;
        printf("\nThis text is also in RAM:a1200tx.log. Please copy that file to a disk and send it.\n");
        if (tx)
        {
            printf("Then run: a1200tx windows\n");
        }
    }
    if (kept)
    {
        flush();
        FreeMem(kept, KEPT_BYTES);
        kept = NULL;
        printf("\nThis text is also in %s. Please send that file.\n", WINDOWS_LOG);
    }

    return fails ? 20 : 0;
}
