# dealign.s -- the misaligned floating-point accesses of dealign.c, one instruction each.

.section ".text","ax"

.global runCase

runCase:
        mflr    r0
        bl      _rc_here
_rc_here:
        mflr    r7
        mtlr    r0                          # the caller's LR back before the jump
        rlwinm  r3,r3,2,0,29                # n * 4: one "b" per case
        add     r7,r7,r3
        addi    r7,r7,_rc_table-_rc_here
        mtctr   r7
        bctr

_rc_table:
        b       _c00
        b       _c01
        b       _c02
        b       _c03
        b       _c04
        b       _c05
        b       _c06
        b       _c07
        b       _c08
        b       _c09
        b       _c10
        b       _c11
        b       _c12
        b       _c13
        b       _c14
        b       _c15
        b       _c16
        b       _c17
        b       _c18
        b       _c19
        b       _c20
        b       _c21
        b       _c22
        b       _c23
        b       _c24
        b       _c25

_c00:                                       # lfs f1,12(rA)
        lfs     f1,12(r4)
        stfd    f1,0(r5)
        mr      r3,r4
        blr

_c01:                                       # lfd f13,12(rA)
        lfd     f13,12(r4)
        stfd    f13,0(r5)
        mr      r3,r4
        blr

_c02:                                       # stfs f1,12(rA)
        lfd     f1,0(r5)
        stfs    f1,12(r4)
        mr      r3,r4
        blr

_c03:                                       # stfd f13,12(rA)
        lfd     f13,0(r5)
        stfd    f13,12(r4)
        mr      r3,r4
        blr

_c04:                                       # lfs f13,-8(rA)
        lfs     f13,-8(r4)
        stfd    f13,0(r5)
        mr      r3,r4
        blr

_c05:                                       # lfsu f13,-8(rA)
        lfsu    f13,-8(r4)
        stfd    f13,0(r5)
        mr      r3,r4
        blr

_c06:                                       # lfd f13,-8(rA)
        lfd     f13,-8(r4)
        stfd    f13,0(r5)
        mr      r3,r4
        blr

_c07:
        mr      r9,r4
        lfdu    f13,-8(r9)
        stfd    f13,0(r5)
        mr      r3,r9
        blr

_c08:                                       # stfs f13,-8(rA)
        lfd     f13,0(r5)
        stfs    f13,-8(r4)
        mr      r3,r4
        blr

_c09:                                       # stfsu f13,-8(rA)
        lfd     f13,0(r5)
        stfsu   f13,-8(r4)
        mr      r3,r4
        blr

_c10:                                       # stfd f13,-8(rA)
        lfd     f13,0(r5)
        stfd    f13,-8(r4)
        mr      r3,r4
        blr

_c11:
        mr      r9,r4
        lfd     f13,0(r5)
        stfdu   f13,-8(r9)
        mr      r3,r9
        blr

_c12:                                       # lfd f13,-32768(rA): the most negative displacement
        lfd     f13,-32768(r4)
        stfd    f13,0(r5)
        mr      r3,r4
        blr

_c13:                                       # stfd f13,32764(rA): the largest, a control
        lfd     f13,0(r5)
        stfd    f13,32764(r4)
        mr      r3,r4
        blr

_c14:                                       # lfsx f13,rA,rB
        lfsx    f13,r4,r6
        stfd    f13,0(r5)
        mr      r3,r4
        blr

_c15:                                       # stfsx f13,rA,rB
        lfd     f13,0(r5)
        stfsx   f13,r4,r6
        mr      r3,r4
        blr

_c16:                                       # lfsux f13,rA,rB
        lfsux   f13,r4,r6
        stfd    f13,0(r5)
        mr      r3,r4
        blr

_c17:                                       # lfdx f13,rA,rB
        lfdx    f13,r4,r6
        stfd    f13,0(r5)
        mr      r3,r4
        blr

_c18:                                       # lfdux f13,rA,rB
        lfdux   f13,r4,r6
        stfd    f13,0(r5)
        mr      r3,r4
        blr

_c19:                                       # stfsux f13,rA,rB
        lfd     f13,0(r5)
        stfsux  f13,r4,r6
        mr      r3,r4
        blr

_c20:                                       # stfdx f13,rA,rB
        lfd     f13,0(r5)
        stfdx   f13,r4,r6
        mr      r3,r4
        blr

_c21:                                       # stfdux f13,rA,rB
        lfd     f13,0(r5)
        stfdux  f13,r4,r6
        mr      r3,r4
        blr

_c22:                                       # stfiwx f13,rA,rB
        lfd     f13,0(r5)
        stfiwx  f13,r4,r6
        mr      r3,r4
        blr

_c23:                                       # lfdx f13,0,rB: the rA field 0 reads as the value 0, EA = rB
        lfdx    f13,0,r6
        stfd    f13,0(r5)
        mr      r3,r4
        blr

_c24:                                       # dcbz rA,rB: tests/dealign.c switches the data cache off around it
        dcbz    r4,r6
        mr      r3,r4
        blr

_c25:                                       # lwarx r7,0,rA: a misaligned one must NOT be emulated
        lwarx   r7,0,r4
        mr      r3,r7
        blr
