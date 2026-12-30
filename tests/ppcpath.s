# ppcpath.s -- the PPC code of ppcpath.c.

.section ".text","ax"

.global ppReadDep
.global ppReadPair
.global ppWriteRead
.global ppWriteSame
.global ppCopy
.global ppCopyF
.global ppSum
.global ppFill
.global ppIntChain
.global ppFpChain

#*******************************************************************************
# ULONG ppReadDep(ULONG addr, ULONG n)             r3 = a register's address, r4 = n (n > 0)
# n loads of the word at addr. Each load's address is addr plus the word the load before returned
# ANDed with 0, so a load cannot start before the one before has its data: the latency of a read.
#*******************************************************************************

ppReadDep:
        li      r7,0
        mtctr   r4
        sync
        mftb    r0
.RdDepLoop:
        lwz     r5,0(r3)
        and     r6,r5,r7
        add     r3,r3,r6
        bdnz    .RdDepLoop
        sync
        mftb    r3
        subf    r3,r0,r3
        blr

#*******************************************************************************
# ULONG ppReadPair(ULONG addr, ULONG n)            r3 = a register's address, r4 = n (n > 0)
# n times two loads of the word at addr with nothing between them, as the driver's poll
# (r200_cp_avail reads CP_CSQ_STAT twice); the core may overlap them where it can.
#*******************************************************************************

ppReadPair:
        mtctr   r4
        sync
        mftb    r0
.RdPairLoop:
        lwz     r5,0(r3)
        lwz     r6,0(r3)
        bdnz    .RdPairLoop
        sync
        mftb    r3
        subf    r3,r0,r3
        blr

#*******************************************************************************
# ULONG ppWriteRead(ULONG regs, ULONG n8, ULONG* vals)
#                         r3 = the first of eight registers, r4 = n8, r5 = the eight words
# n8 times eight stores, one into each of the eight registers regs+0 .. regs+28 in turn, each the word
# vals[] holds for it; then one load of regs+0. The load's answer comes back only after the stores
# ahead of it on the way to the Radeon have arrived (PCI ordering: a read does not pass posted
# writes). n8 = 0 times the load alone. Stores and load are caching-inhibited and guarded, so they
# leave the core in program order with nothing between them, as the driver's stwbrx stream does.
#*******************************************************************************

ppWriteRead:
        lwz     r6,4(r5)
        lwz     r7,8(r5)
        lwz     r8,12(r5)
        lwz     r9,16(r5)
        lwz     r10,20(r5)
        lwz     r11,24(r5)
        lwz     r12,28(r5)
        lwz     r5,0(r5)
        sync
        mftb    r0
        cmpwi   r4,0
        beq     .WrDrain
        mtctr   r4
.WrLoop:
        stw     r5,0(r3)
        stw     r6,4(r3)
        stw     r7,8(r3)
        stw     r8,12(r3)
        stw     r9,16(r3)
        stw     r10,20(r3)
        stw     r11,24(r3)
        stw     r12,28(r3)
        bdnz    .WrLoop
.WrDrain:
        lwz     r4,0(r3)
        sync
        mftb    r3
        subf    r3,r0,r3
        blr

#*******************************************************************************
# ULONG ppWriteSame(ULONG reg, ULONG n8, ULONG val)    r3 = a register, r4 = n8 (n8 > 0), r5 = the word
# n8 times eight stores of val into the one register, then one load of it, as above.
#*******************************************************************************

ppWriteSame:
        mtctr   r4
        sync
        mftb    r0
.WsLoop:
        stw     r5,0(r3)
        stw     r5,0(r3)
        stw     r5,0(r3)
        stw     r5,0(r3)
        stw     r5,0(r3)
        stw     r5,0(r3)
        stw     r5,0(r3)
        stw     r5,0(r3)
        bdnz    .WsLoop
        lwz     r4,0(r3)
        sync
        mftb    r3
        subf    r3,r0,r3
        blr

#*******************************************************************************
# ULONG ppCopy(ULONG dst, ULONG src, ULONG lines, ULONG drain)
#                        r3 = dst, r4 = src, r5 = lines (lines > 0), r6 = a register's address or 0
# lines times 32 bytes from src to dst with lwz and stw (four loads then four stores, twice a line).
# When drain is not 0: a sync (the stores have left the core) and one load of the register at drain,
# whose answer comes back only after the stores ahead of it have reached the Radeon.
#*******************************************************************************

ppCopy:
        mtctr   r5
        sync
        mftb    r0
.CpLoop:
        lwz     r7,0(r4)
        lwz     r8,4(r4)
        lwz     r9,8(r4)
        lwz     r10,12(r4)
        stw     r7,0(r3)
        stw     r8,4(r3)
        stw     r9,8(r3)
        stw     r10,12(r3)
        lwz     r7,16(r4)
        lwz     r8,20(r4)
        lwz     r9,24(r4)
        lwz     r10,28(r4)
        stw     r7,16(r3)
        stw     r8,20(r3)
        stw     r9,24(r3)
        stw     r10,28(r3)
        addi    r4,r4,32
        addi    r3,r3,32
        bdnz    .CpLoop
        cmpwi   r6,0
        beq     .CpEnd
        sync
        lwz     r7,0(r6)
.CpEnd:
        sync
        mftb    r3
        subf    r3,r0,r3
        blr

#*******************************************************************************
# ULONG ppCopyF(ULONG dst, ULONG src, ULONG lines, ULONG drain)    as ppCopy, with lfd and stfd
# (four 8-byte loads, four 8-byte stores a line). lfd and stfd move the 64 bits unchanged.
#*******************************************************************************

ppCopyF:
        mtctr   r5
        sync
        mftb    r0
.CfLoop:
        lfd     f0,0(r4)
        lfd     f1,8(r4)
        lfd     f2,16(r4)
        lfd     f3,24(r4)
        stfd    f0,0(r3)
        stfd    f1,8(r3)
        stfd    f2,16(r3)
        stfd    f3,24(r3)
        addi    r4,r4,32
        addi    r3,r3,32
        bdnz    .CfLoop
        cmpwi   r6,0
        beq     .CfEnd
        sync
        lwz     r7,0(r6)
.CfEnd:
        sync
        mftb    r3
        subf    r3,r0,r3
        blr

#*******************************************************************************
# ULONG ppSum(ULONG src, ULONG lines)              r3 = src, r4 = lines (lines > 0)
# lines times eight loads of a 32-byte line, each word added into a sum (which is thrown away).
#*******************************************************************************

ppSum:
        li      r5,0
        mtctr   r4
        sync
        mftb    r0
.SmLoop:
        lwz     r6,0(r3)
        lwz     r7,4(r3)
        lwz     r8,8(r3)
        lwz     r9,12(r3)
        add     r5,r5,r6
        add     r5,r5,r7
        add     r5,r5,r8
        add     r5,r5,r9
        lwz     r6,16(r3)
        lwz     r7,20(r3)
        lwz     r8,24(r3)
        lwz     r9,28(r3)
        add     r5,r5,r6
        add     r5,r5,r7
        add     r5,r5,r8
        add     r5,r5,r9
        addi    r3,r3,32
        bdnz    .SmLoop
        sync
        mftb    r3
        subf    r3,r0,r3
        blr

#*******************************************************************************
# ULONG ppFill(ULONG dst, ULONG lines, ULONG val)  r3 = dst, r4 = lines (lines > 0), r5 = the word
# lines times eight stores of val into a 32-byte line.
#*******************************************************************************

ppFill:
        mtctr   r4
        sync
        mftb    r0
.FlLoop:
        stw     r5,0(r3)
        stw     r5,4(r3)
        stw     r5,8(r3)
        stw     r5,12(r3)
        stw     r5,16(r3)
        stw     r5,20(r3)
        stw     r5,24(r3)
        stw     r5,28(r3)
        addi    r3,r3,32
        bdnz    .FlLoop
        sync
        mftb    r3
        subf    r3,r0,r3
        blr

#*******************************************************************************
# ULONG ppIntChain(ULONG n)                        r3 = n (n > 0)
# n times four steps x = x * 0x41C64E6D + 1, each step waiting for the one before: the core alone.
#*******************************************************************************

ppIntChain:
        lis     r5,0x41C6
        ori     r5,r5,0x4E6D
        li      r4,1
        mtctr   r3
        sync
        mftb    r0
.IcLoop:
        mullw   r4,r4,r5
        addi    r4,r4,1
        mullw   r4,r4,r5
        addi    r4,r4,1
        mullw   r4,r4,r5
        addi    r4,r4,1
        mullw   r4,r4,r5
        addi    r4,r4,1
        bdnz    .IcLoop
        sync
        mftb    r3
        subf    r3,r0,r3
        blr

#*******************************************************************************
# ULONG ppFpChain(ULONG n, double* k)              r3 = n (n > 0), r4 = { 0.5, 1.0 }
# n times four steps x = x * 0.5 + 1.0 (fmadd), each waiting for the one before; x stays near 2.0.
#*******************************************************************************

ppFpChain:
        lfd     f1,0(r4)
        lfd     f2,8(r4)
        fmr     f0,f2
        mtctr   r3
        sync
        mftb    r0
.FcLoop:
        fmadd   f0,f0,f1,f2
        fmadd   f0,f0,f1,f2
        fmadd   f0,f0,f1,f2
        fmadd   f0,f0,f1,f2
        bdnz    .FcLoop
        sync
        mftb    r3
        subf    r3,r0,r3
        blr
