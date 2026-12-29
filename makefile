# GNU make, on a system with the two cross compilers and GNU binutils:
#
#   make                                            GCC 16.2 for the PPC code
#   make PPC_PREFIX=/path/to/bin/ppc-warpos-        another compiler for it
#   make DEFINES=-DDEBUG                            a variant, see constants.h
#
# paths are relative to the project directory (current directory during make)

M68K_PREFIX ?= $(HOME)/amiga-gcc-install/bin/m68k-amigaos-
PPC_PREFIX  ?= $(HOME)/ppc-warpos-gcc16/bin/ppc-warpos-

# the WarpOS headers (powerpc/, clib/), the PPC side's exec and dos headers, and
# gcc versions of the headers of pci.library (Mediator) and openpci.library
WARPOS_INC  ?= /mnt/d/powerpclib/WarpUP-WarpOS/include
PPCOS_INC   ?= $(HOME)/ppc-warpos-gcc16/ppc-warpos/os-includeppc
PCI_INC     ?= ../pci-sdk-gcc/include

DEFINES     ?=
ASDEFS      ?=

EXE    = bin/gcc/powerpc.library
OBJDIR = o/gcc/

CC68K = $(M68K_PREFIX)gcc
CCPPC = $(PPC_PREFIX)gcc
ASPPC = $(PPC_PREFIX)as
LD    = $(PPC_PREFIX)ld

# Both sides: the library is not a normal program. Address 0 holds data the PPC
# reads through a pointer, two processors write the same memory, and there is no
# C library: no loop may become a call to memcpy or memset.
CFLAGS = -O2 -std=gnu99 -fomit-frame-pointer -fno-builtin -fno-common -fno-strict-aliasing \
         -fno-delete-null-pointer-checks -fno-tree-loop-distribute-patterns \
         -fno-schedule-insns -fno-schedule-insns2 \
         -Wall -Wno-parentheses -Wno-pointer-sign -Wno-comment -Wno-missing-braces -Wno-unused-function

# 68060 code runs on a 68040 as well: it only leaves out what a 68060 traps on
# (the 64-bit multiply and divide). No FPU: a 68LC040 has none.
CFLAGS68K = $(CFLAGS) -m68060 -msoft-float -fno-toplevel-reorder $(DEFINES) -I. -I$(PCI_INC) -I$(WARPOS_INC)

# The PPC hunks are copied and nothing relocates them (checkppc.sh tests that),
# so no tables in .rodata and no small data. Kernel code may not touch the FPU
# or AltiVec, whose registers belong to the task: -ffixed-32 to -63 are f0-f31.
FIXEDFPR  = $(foreach n,32 33 34 35 36 37 38 39 40 41 42 43 44 45 46 47 48 49 50 51 52 53 54 55 56 57 58 59 60 61 62 63,-ffixed-$(n))
CFLAGSPPC = $(CFLAGS) -mcpu=603e -ffreestanding -fleading-underscore $(FIXEDFPR) -mno-altivec -mno-multiple \
            -msdata=none -G0 -fno-jump-tables -fno-tree-switch-conversion -fno-merge-constants \
            -fno-tree-vectorize -fno-store-merging -fno-reorder-functions -fno-reorder-blocks-and-partition \
            -fno-asynchronous-unwind-tables -fno-stack-protector -fno-ident -mno-gnu-attribute \
            $(DEFINES) -I. -I$(WARPOS_INC) -I$(PPCOS_INC)

# -W: without it the assembler warns at every X(r0), which is meant as address X
ASFLAGSPPC = -mregnames -many -mppc32 -maltivec -W $(ASDEFS)

OBJS68K = $(OBJDIR)libinit.o $(OBJDIR)functions68kasm.o $(OBJDIR)functions68k.o $(OBJDIR)support68k.o
# setupppcasm and kernelasm come first in their hunks
OBJSPPC = $(OBJDIR)setupppcasm.o $(OBJDIR)setupppc.o $(OBJDIR)kernelasm.o $(OBJDIR)kernel.o \
          $(OBJDIR)functionsppc.o $(OBJDIR)supportppcasm.o $(OBJDIR)supportppc.o

HEADERS = constants.h libstructs.h Internalsppc.h

.PHONY: all clean

all: $(EXE)

$(EXE): $(OBJS68K) $(OBJSPPC) powerpc.ld checkppc.sh checkstart.sh
	@mkdir -p $(dir $@)
	sh checkppc.sh $(PPC_PREFIX)readelf $(OBJSPPC)
	$(LD) -s -T powerpc.ld -o $@ $(OBJS68K) $(OBJSPPC)
	sh checkstart.sh $@ || { rm -f $@; exit 1; }

$(OBJDIR):
	mkdir -p $@

$(OBJDIR)setupppcasm.o: setupppc.s constantsppc.i | $(OBJDIR)
	$(ASPPC) $(ASFLAGSPPC) -o $@ setupppc.s

$(OBJDIR)kernelasm.o: kernel.s constantsppc.i | $(OBJDIR)
	$(ASPPC) $(ASFLAGSPPC) -o $@ kernel.s

$(OBJDIR)supportppcasm.o: supportppc.s constantsppc.i | $(OBJDIR)
	$(ASPPC) $(ASFLAGSPPC) -o $@ supportppc.s

$(OBJDIR)setupppc.o: setupppc.c $(HEADERS) | $(OBJDIR)
	$(CCPPC) $(CFLAGSPPC) -c -o $@ setupppc.c

$(OBJDIR)kernel.o: kernel.c $(HEADERS) prirule.h | $(OBJDIR)
	$(CCPPC) $(CFLAGSPPC) -c -o $@ kernel.c

$(OBJDIR)functionsppc.o: functionsppc.c $(HEADERS) | $(OBJDIR)
	$(CCPPC) $(CFLAGSPPC) -c -o $@ functionsppc.c

$(OBJDIR)supportppc.o: supportppc.c $(HEADERS) prirule.h | $(OBJDIR)
	$(CCPPC) $(CFLAGSPPC) -c -o $@ supportppc.c

$(OBJDIR)functions68kasm.o: functions68k.s | $(OBJDIR)
	$(CC68K) -m68040 -x assembler-with-cpp -c -o $@ functions68k.s

$(OBJDIR)support68k.o: support68k.c $(HEADERS) Internals68k.h | $(OBJDIR)
	$(CC68K) $(CFLAGS68K) -c -o $@ support68k.c

$(OBJDIR)functions68k.o: functions68k.c $(HEADERS) Internals68k.h | $(OBJDIR)
	$(CC68K) $(CFLAGS68K) -c -o $@ functions68k.c

$(OBJDIR)libinit.o: libinit.c librev.h $(HEADERS) Internals68k.h | $(OBJDIR)
	$(CC68K) $(CFLAGS68K) -c -o $@ libinit.c

clean:
	rm -f $(EXE) $(OBJS68K) $(OBJSPPC)
