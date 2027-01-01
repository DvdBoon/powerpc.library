# Test programs for powerpc.library

One `.c` file is one program. A `.s` file of the same name is its assembler half. The first lines of each source say what the
program tests. 20 of the 94 programs run on the 68k (`TESTS68K` in the makefile), all others are WarpOS programs.

## Building

    make -j8                    every program, to bin/gcc
    make bin/gcc/timedexc       one program

This takes the same compilers as the library: m68k-amigaos-gcc, and GCC 16.2 for WarpOS. The makefile's first lines hold the paths:
`M68K_PREFIX`, `PPC_PREFIX`, `WARPOS_INC` (the WarpOS headers the library is built with) and `PCI_INC` (see below).

## Headers that are not here

Eight programs use a PCI library, and its headers are not part of this repository:

| Headers | Programs | Where they come from |
|---|---|---|
| `libraries/prometheus.h`, `proto/prometheus.h` | a1200tx, bridgebase, harrierwin, k1probe, ppcpath, radeonmem, radeonregs, zenwatch | the SDK of prometheus.library; m68k-amigaos-gcc has them in `ndk-include` |
| `libraries/openpci.h`, `proto/openpci.h` | a1200tx, harrierwin, k1probe | the developer files in [openpci68k](https://aminet.net/package/driver/other/openpci68k) on Aminet; the archive has no inline header for gcc, that one has to be made from its `.fd` file |
| `libraries/mediatorpci.h`, `proto/mediatorpci.h` | bridgebase, radeonregs | the MediatorSDK of Elbox |

`PCI_INC` is the directory with the openpci and Mediator headers. The other 86 programs build without them.

## Running

Start a program from a Shell. The exit code is 0 for PASS, 5 when this card or this setup cannot give an answer, and 20 for FAIL. Some
programs only measure. A test that fails can stop the PPC or the whole Amiga: save your work first.
