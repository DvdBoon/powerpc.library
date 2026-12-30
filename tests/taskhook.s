# taskhook.s -- the PPC code of taskhook.c.

.section ".text","ax"

.global switchHook
.global launchHook
.global hookData
.global readTBL

readTBL:
        mftbl   r3
        blr

#*******************************************************************************
# hookData, four longwords, read by the C side as hookData[0..3]:
#
#   0   tc_Switch call count
#   4   tc_Launch call count
#   8   the r2 tc_Switch was entered with
#  12   the r2 tc_Launch was entered with
#
# It lives in this section rather than in "data" so the displacement below is a
# link-time constant within one section and needs no relocation.
#*******************************************************************************

switchHook:
        mflr    r3                           #blrl left the return address here
        bl      .sw
.sw:    mflr    r4                           #r4 = .sw
        mtlr    r3                           #give the return address back
        addi    r4,r4,hookData-.sw
        lwz     r5,0(r4)     #r5, NOT r0: in "addi rD,rA,imm" an rA of r0 is
        addi    r5,r5,1      #the LITERAL ZERO, so "addi r0,r0,1" stores 1 every
        stw     r5,0(r4)     #time instead of incrementing. 70 calls read back as 1.
        stw     r2,8(r4)
        blr

launchHook:
        mflr    r3
        bl      .la
.la:    mflr    r4
        mtlr    r3
        addi    r4,r4,hookData-.la
        lwz     r5,4(r4)     #r5, NOT r0 -- see switchHook above
        addi    r5,r5,1
        stw     r5,4(r4)
        stw     r2,12(r4)
        blr

hookData:
        .long   0
        .long   0
        .long   0
        .long   0
