# decstarve.s -- the SMALLCONTEXT handler of decstarve.c. It is entered with the registers of the interrupted code and changes only r3.

.section ".text","ax"

.global countHandler

countHandler:
        stwu    r1,-16(r1)
        stw     r11,8(r1)
        lwz     r11,0(r2)
        addi    r11,r11,1
        stw     r11,0(r2)
        lwz     r11,8(r1)
        addi    r1,r1,16
        li      r3,0                                 # EXCRETURN_NORMAL
        blr
