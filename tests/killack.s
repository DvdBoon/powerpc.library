# killack.s -- the SMALLCONTEXT handler of killack.c. It puts back every register it uses.

.section ".text","ax"

.global ackHandler
.global ackHandlerPex

ackHandler:
        stwu    r1,-32(r1)
        stw     r9,8(r1)
        stw     r10,12(r1)
        stw     r11,16(r1)
        stw     r12,20(r1)

        lis     r11,0xE000                           # IMMR_ADDR_DEFAULT
        ori     r11,r11,0x8080                       # + IMMR_IMISR
        lwbrx   r12,0,r11                            # IMISR

        lwz     r10,0(r2)
        addi    r10,r10,1
        stw     r10,0(r2)                            # calls

        rlwinm  r10,r12,0,31,31                      # IM0I: 1 or 0
        lwz     r9,4(r2)
        add     r9,r9,r10
        stw     r9,4(r2)                             # set

        lwz     r9,8(r2)
        or      r9,r9,r12
        stw     r9,8(r2)                             # seen

        lwz     r12,20(r1)
        lwz     r11,16(r1)
        lwz     r10,12(r1)
        lwz     r9,8(r1)
        addi    r1,r1,32
        li      r3,0                                 # EXCRETURN_NORMAL
        blr

ackHandlerPex:
        stwu    r1,-32(r1)
        stw     r9,8(r1)
        stw     r10,12(r1)
        stw     r11,16(r1)
        stw     r12,20(r1)

        lis     r11,0xE000                           # IMMR_ADDR_DEFAULT
        ori     r11,r11,0x9BFC                       # + IMMR_PEX_CSMISR
        lwbrx   r12,0,r11                            # PEX_CSMISR, read as the little-endian register 14.5 describes

        lwz     r10,0(r2)
        addi    r10,r10,1
        stw     r10,0(r2)                            # calls

        lwz     r10,0(r11)                           # the same word, read as a big-endian one
        or      r10,r10,r12                          # IMB is bit 0 of one reading and a reserved bit of the other
        rlwinm  r10,r10,0,31,31                      # IMB: 1 or 0
        lwz     r9,4(r2)
        add     r9,r9,r10
        stw     r9,4(r2)                             # set

        lwz     r9,8(r2)
        or      r9,r9,r12
        stw     r9,8(r2)                             # seen (the little-endian reading)

        lwz     r12,20(r1)
        lwz     r11,16(r1)
        lwz     r10,12(r1)
        lwz     r9,8(r1)
        addi    r1,r1,32
        li      r3,0                                 # EXCRETURN_NORMAL
        blr
