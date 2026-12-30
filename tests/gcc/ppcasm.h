/*
 * ppcasm.h -- a C function whose body is a string of PPC instructions.
 *
 *   ASMFUNC1(ULONG, getSRIn, ULONG, "mfsrin r3,r3")
 *
 * defines "static ULONG getSRIn(ULONG)". The arguments are in r3, r4, ..., the
 * result is in r3, and the instructions may change every register that a
 * function may change: r0, r3 to r12, f0 to f13, CTR, LR, CR and XER. The
 * instructions are placed at the call itself; there is no bl.
 *
 * Instructions that call something need a frame of their own: the function
 * called stores LR at 8(r1).
 */
#ifndef TESTS_PPCASM_H
#define TESTS_PPCASM_H

#define ASMF_CHANGED \
    "r0", "r11", "r12", "ctr", "lr", "xer", "memory", \
    "cr0", "cr1", "cr5", "cr6", "cr7", \
    "fr0", "fr1", "fr2", "fr3", "fr4", "fr5", "fr6", "fr7", \
    "fr8", "fr9", "fr10", "fr11", "fr12", "fr13"

#define ASMF_REGS \
    register unsigned long r3 __asm("r3"); register unsigned long r4 __asm("r4"); \
    register unsigned long r5 __asm("r5"); register unsigned long r6 __asm("r6"); \
    register unsigned long r7 __asm("r7"); register unsigned long r8 __asm("r8"); \
    register unsigned long r9 __asm("r9"); register unsigned long r10 __asm("r10")

#define ASMF_BODY(code, c3, c4, c5, c6) \
    __asm volatile (code : c3 (r3), c4 (r4), c5 (r5), c6 (r6), \
                    "=r" (r7), "=r" (r8), "=r" (r9), "=r" (r10) : : ASMF_CHANGED)

#define ASMF_HEAD static inline __attribute__((always_inline, unused))

#define ASMFUNC0(type, name, code) \
    ASMF_HEAD type name(void) \
    { ASMF_REGS; ASMF_BODY(code, "=r", "=r", "=r", "=r"); return (type)r3; }
#define ASMFUNC1(type, name, t1, code) \
    ASMF_HEAD type name(t1 a1) \
    { ASMF_REGS; r3 = (unsigned long)a1; ASMF_BODY(code, "+r", "=r", "=r", "=r"); return (type)r3; }
#define ASMFUNC2(type, name, t1, t2, code) \
    ASMF_HEAD type name(t1 a1, t2 a2) \
    { ASMF_REGS; r3 = (unsigned long)a1; r4 = (unsigned long)a2; \
      ASMF_BODY(code, "+r", "+r", "=r", "=r"); return (type)r3; }
#define ASMFUNC3(type, name, t1, t2, t3, code) \
    ASMF_HEAD type name(t1 a1, t2 a2, t3 a3) \
    { ASMF_REGS; r3 = (unsigned long)a1; r4 = (unsigned long)a2; r5 = (unsigned long)a3; \
      ASMF_BODY(code, "+r", "+r", "+r", "=r"); return (type)r3; }
#define ASMFUNC4(type, name, t1, t2, t3, t4, code) \
    ASMF_HEAD type name(t1 a1, t2 a2, t3 a3, t4 a4) \
    { ASMF_REGS; r3 = (unsigned long)a1; r4 = (unsigned long)a2; r5 = (unsigned long)a3; \
      r6 = (unsigned long)a4; ASMF_BODY(code, "+r", "+r", "+r", "+r"); return (type)r3; }

/*
 * SMALLHANDLER(name) defines the function "name", an exception handler for
 * EXCF_SMALLCONTEXT, which calls the C function "name_c". Such a handler gets
 * the registers of the interrupted code, and the library stores them back as
 * the handler leaves them (kernel.s _SmallExcHandler), so it may change none but
 * r3. A C function changes r0 and r4 to r12, CTR and XER; they are kept here.
 * The library keeps LR and CR itself.
 */
#define SMALLHANDLER(name) \
    __asm(".section \".text\",\"ax\"\n\t.align\t2\n\t.globl\t" #name "\n" #name ":\n" \
          "\tstwu\tr1,-80(r1)\n" \
          "\tstw\tr0,16(r1)\n" \
          "\tstw\tr4,20(r1)\n" \
          "\tstw\tr5,24(r1)\n" \
          "\tstw\tr6,28(r1)\n" \
          "\tstw\tr7,32(r1)\n" \
          "\tstw\tr8,36(r1)\n" \
          "\tstw\tr9,40(r1)\n" \
          "\tstw\tr10,44(r1)\n" \
          "\tstw\tr11,48(r1)\n" \
          "\tstw\tr12,52(r1)\n" \
          "\tmflr\tr0\n\tstw\tr0,56(r1)\n" \
          "\tmfctr\tr0\n\tstw\tr0,60(r1)\n" \
          "\tmfxer\tr0\n\tstw\tr0,64(r1)\n" \
          "\tbl\t" #name "_c\n" \
          "\tlwz\tr0,56(r1)\n\tmtlr\tr0\n" \
          "\tlwz\tr0,60(r1)\n\tmtctr\tr0\n" \
          "\tlwz\tr0,64(r1)\n\tmtxer\tr0\n" \
          "\tlwz\tr0,16(r1)\n" \
          "\tlwz\tr4,20(r1)\n" \
          "\tlwz\tr5,24(r1)\n" \
          "\tlwz\tr6,28(r1)\n" \
          "\tlwz\tr7,32(r1)\n" \
          "\tlwz\tr8,36(r1)\n" \
          "\tlwz\tr9,40(r1)\n" \
          "\tlwz\tr10,44(r1)\n" \
          "\tlwz\tr11,48(r1)\n" \
          "\tlwz\tr12,52(r1)\n" \
          "\taddi\tr1,r1,80\n\tblr\n")

#endif
