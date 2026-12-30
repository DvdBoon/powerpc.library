# gortwatch.s -- the PPC code of gortwatch.c.

.section ".text","ax"

.global gwHandler

#*******************************************************************************
# ULONG gwHandler(struct XContext* xc)           r3 = the XContext, r2 = EXCATTR_DATA
#
# r2 points at two longwords:
#   +0  calls   one more for every call of this handler
#   +4  stamp   the low word of the time base at the last call
# Returns EXCRETURN_NORMAL so that the chain goes on.
#*******************************************************************************

gwHandler:
        stwu    r1,-32(r1)
        stw     r9,8(r1)
        stw     r10,12(r1)

        mftb    r10                                  # the time base, first
        lwz     r9,0(r2)
        addi    r9,r9,1
        stw     r9,0(r2)                             # calls
        stw     r10,4(r2)                            # stamp

        lwz     r10,12(r1)
        lwz     r9,8(r1)
        addi    r1,r1,32
        li      r3,0                                 # EXCRETURN_NORMAL
        blr
