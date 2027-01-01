# GNU make, on a system with the two cross compilers:
#
#   make -j8                    every test program, to bin/gcc
#   make bin/gcc/timedexc       one
#   make PPC_PREFIX=/path/to/bin/ppc-warpos-        another compiler for the PPC
#
# One .c file is one program. A .s file of the same name is its assembler half.
# paths are relative to the project directory (current directory during make)

M68K_PREFIX ?= $(HOME)/amiga-gcc-install/bin/m68k-amigaos-
PPC_PREFIX  ?= $(HOME)/ppc-warpos-gcc16/bin/ppc-warpos-

# the WarpOS headers the library is built with, and for the 68k gcc versions of the
# headers of pci.library (Mediator) and openpci.library
WARPOS_INC  ?= /mnt/d/powerpclib/WarpUP-WarpOS/include
PCI_INC     ?= ../pci-sdk-gcc/include

OUT    = bin/gcc
OBJDIR = o/gcc

# the programs that run on the 68k; every other one is a WarpOS program
TESTS68K = sigdump bridgebase radeonmem a1200tx harrierwin radeonregs radeontime radeondata \
           netprobe runppcargs initfail stackalign runppcfail xmsgfree ppcalias patches68k \
           runppc68k mirrorrace mirrorend k1probe

TESTS    = $(sort $(basename $(wildcard *.c)))
TESTSPPC = $(filter-out $(TESTS68K),$(TESTS))
ASMHALF  = $(basename $(wildcard *.s))

CC68K = $(M68K_PREFIX)gcc
CCPPC = $(PPC_PREFIX)gcc

# ULONG is an unsigned int in the headers of both compilers, and the tests print it
# with %lx: 338 warnings about two types of the same size, so no format check
CFLAGS = -O2 -std=gnu99 -fno-strict-aliasing \
         -Wall -Wno-parentheses -Wno-pointer-sign -Wno-comment -Wno-format -Wno-unused-variable -Wno-unused-but-set-variable

# -noixemul: no ixemul.library, and a startup that hands over argv.
# amiga is a macro of this compiler, and a name in the tests.
CFLAGS68K = $(CFLAGS) -noixemul -m68030 -msoft-float -Uamiga -Igcc -I. -I$(PCI_INC) -I$(WARPOS_INC)
CFLAGSPPC = $(CFLAGS) -Igcc -I. -I$(WARPOS_INC) -Wa,-mregnames

.PHONY: all clean

all: $(addprefix $(OUT)/,$(TESTS))

$(OUT) $(OBJDIR):
	mkdir -p $@

$(OBJDIR)/sigdump.o: CFLAGS68K += -DSIGSTATE_68K

$(addprefix $(OBJDIR)/,$(addsuffix .o,$(TESTS68K))): $(OBJDIR)/%.o: %.c gcc/proto/powerpc.h gcc/inline/powerpc.h | $(OBJDIR)
	$(CC68K) $(CFLAGS68K) -c -o $@ $<
	@if $(M68K_PREFIX)objdump -d $@ | grep -E 'j(sr|mp) a6@\([0-9]'; then echo "$@: a library call without the minus"; rm -f $@; exit 1; fi

$(addprefix $(OBJDIR)/,$(addsuffix .o,$(TESTSPPC))): $(OBJDIR)/%.o: %.c gcc/proto/powerpc.h gcc/ppcasm.h | $(OBJDIR)
	$(CCPPC) $(CFLAGSPPC) -c -o $@ $<

$(addprefix $(OBJDIR)/,$(addsuffix _asm.o,$(ASMHALF))): $(OBJDIR)/%_asm.o: %.s | $(OBJDIR)
	$(CCPPC) -Wa,-mregnames,-many,-mppc32 -c -o $@ $<

# the assembler half of a program
$(foreach t,$(ASMHALF),$(eval $(OUT)/$(t): $(OBJDIR)/$(t)_asm.o))

$(addprefix $(OUT)/,$(TESTS68K)): $(OUT)/%: $(OBJDIR)/%.o | $(OUT)
	$(CC68K) -noixemul -m68030 -msoft-float -s -o $@ $^

$(addprefix $(OUT)/,$(TESTSPPC)): $(OUT)/%: $(OBJDIR)/%.o | $(OUT)
	$(CCPPC) -s -o $@ $^ -lm

clean:
	rm -f $(addprefix $(OUT)/,$(TESTS)) $(OBJDIR)/*.o
