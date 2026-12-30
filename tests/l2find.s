# l2find.s -- the supervisor code of l2find.c.

.section ".text","ax"

.global findL2

findL2:
        mfmsr   r0
        mtctr   r0                      # the MSR, kept in CTR
        rlwinm  r0,r0,0,17,15           # MSR[EE] cleared
        rlwinm  r0,r0,0,28,26           # MSR[DR] cleared: real addressing, scratch is physical
        sync
        mtmsr   r0
        isync

        mfl2cr  r5                      # the L2CR as found
        mr      r6,r4                   # allow2M
        li      r4,0                    # the mask

        lis     r8,0x21                 # the range: 0x210000 = 2 MB plus two L1 data caches
        li      r7,0
.FlushA:
        dcbf    r7,r3
        addi    r7,r7,32
        cmplw   r7,r8
        blt     .FlushA
        sync
        li      r7,0
.FlushB:
        lwzx    r0,r7,r3
        addi    r7,r7,32
        cmplw   r7,r8
        blt     .FlushB
        li      r7,0
.FlushC:
        dcbf    r7,r3
        addi    r7,r7,32
        cmplw   r7,r8
        blt     .FlushC
        sync

        rlwinm  r0,r5,0,1,31
        mtl2cr  r0
        sync
        isync

        li      r12,0                   # the candidate: 0 2 MB, 1 1 MB, 2 512 KB, 3 256 KB
        cmpwi   r6,0
        bne     .Cand
        li      r12,1

.Cand:
        cmpwi   r12,0
        bne     .Cand1
        li      r10,0                   # 2 MB: L2SIZ 0b00
        lis     r11,0x20
        b       .CandSet
.Cand1:
        cmpwi   r12,1
        bne     .Cand2
        lis     r10,0x3000              # 1 MB
        lis     r11,0x10
        b       .CandSet
.Cand2:
        cmpwi   r12,2
        bne     .Cand3
        lis     r10,0x2000              # 512 KB
        lis     r11,0x8
        b       .CandSet
.Cand3:
        lis     r10,0x1000              # 256 KB
        lis     r11,0x4

.CandSet:
        lis     r0,0x0F80
        and     r0,r5,r0                # the clock and RAM type bits as found
        or      r9,r0,r10
        oris    r9,r9,0x0040            # L2DO, data only (bit 9 of the 7400 and 7410)
        oris    r0,r9,0x0020            # L2I
        mtl2cr  r0
        sync
.WaitI:
        mfl2cr  r0
        andi.   r0,r0,1                 # L2IP
        bne     .WaitI
        oris    r0,r9,0x8000            # L2E
        mtl2cr  r0
        sync
        isync

        lis     r9,0x5A5A
        ori     r9,r9,0x5A5A
        xor     r9,r9,r11
        li      r7,0
.Wr:
        add     r8,r3,r7
        dcbz    0,r8
        xor     r0,r7,r9
        stw     r0,0(r8)
        addi    r7,r7,32
        cmplw   r7,r11
        blt     .Wr
        sync

        li      r7,0
.Rd:
        add     r8,r3,r7
        lwz     r6,0(r8)
        xor     r0,r7,r9
        cmplw   r6,r0
        bne     .Bad
        addi    r7,r7,32
        cmplw   r7,r11
        blt     .Rd
        li      r6,0                    # clean
        b       .Done
.Bad:
        li      r6,1

.Done:
        li      r7,0
.FlushD:
        add     r8,r3,r7
        dcbf    0,r8
        addi    r7,r7,32
        cmplw   r7,r11
        blt     .FlushD
        sync

        lis     r0,0x0F80
        and     r0,r5,r0
        or      r0,r0,r10
        oris    r0,r0,0x0040
        mtl2cr  r0                      # the L2 off again
        sync
        isync

        cmpwi   r6,0
        bne     .Next
        li      r0,8
        srw     r0,r0,r12               # 8, 4, 2, 1
        or      r4,r4,r0
.Next:
        addi    r12,r12,1
        cmpwi   r12,4
        blt     .Cand

        rlwinm  r9,r5,0,1,31            # the L2CR as found, E clear
        mtl2cr  r9
        sync
        oris    r0,r9,0x0020            # the global invalidate
        mtl2cr  r0
        sync
.WaitI2:
        mfl2cr  r0
        andi.   r0,r0,1
        bne     .WaitI2
        mtl2cr  r5                      # as found, with E
        sync
        isync

        mfctr   r0
        mtmsr   r0                      # the MSR as found
        isync
        mr      r3,r4
        blr
