#!/bin/sh
# checkstart.sh LIBRARY
#
# The first hunk has to start with moveq #-1,d0 / rts (main in libinit.c): that
# is what runs when someone starts the library as a program. This stops the
# build when something else comes first.
#
# A load file is 000003F3, 0, the number of hunks, the first and the last hunk,
# a size for each hunk, 000003E9, the size of the code, and then the code.

first=$(od -An -v -tx1 -N 256 "$1" | tr -d ' \n' | awk '
    function long(n) { return substr($0, n * 8 + 1, 8) }
    {
        if (long(0) != "000003f3" || long(1) != "00000000") { print "no load file"; exit }
        for (i = 5; i < 31 && long(i) != "000003e9"; i++) ;
        print long(i + 2)
    }')

if [ "$first" != "70ff4e75" ]; then
    echo "checkstart: $1 starts with $first, not with 70ff4e75 (moveq #-1,d0 / rts)"
    exit 1
fi
echo "checkstart: hunk 0 starts with moveq #-1,d0 / rts"
