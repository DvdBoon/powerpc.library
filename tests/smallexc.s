# smallexc.s -- the SMALLCONTEXT handlers of smallexc.c.

.section ".text","ax"

.global do_sc
.global do_sc_end

do_sc:
        sc
        blr                                  # SRR0 points here; +52 is below

        nop                                  # do_sc+8
        nop
        nop
        nop
        nop                                  # +24
        nop
        nop
        nop
        nop                                  # +40
        nop
        nop
        nop
        nop                                  # +56  <- the old store landed here
        nop
        nop
        nop
        nop                                  # +72
        nop
        nop
        nop
do_sc_end:
