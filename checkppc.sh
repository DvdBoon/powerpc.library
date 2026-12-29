#!/bin/sh
# checkppc.sh READELF OBJECT...
#
# The three PPC hunks of the library are copied to other addresses and nothing
# relocates them (libinit.c). This stops the build when an object has
#   - code or data outside the sections setupppc, kernel and functions
#   - a relocation other than a relative branch
#   - a branch from one of the three sections to another, or to a symbol that
#     no object defines
# The 68k side reaches a PPC function by its address, which the linker fills in.

readelf=$1
shift
bad=0

for o in "$@"; do
    $readelf -SW "$o" | sed 's/^ *\[ *\([0-9]*\)\]/\1/' | awk -v o="$o" '
        $1 ~ /^[0-9]+$/ && $7 ~ /A/ || $8 ~ /A/ {
            size = $6
            if (size ~ /^0+$/) next
            if ($2 != "setupppc" && $2 != "kernel" && $2 != "functions") {
                print o ": section " $2 " has " size " bytes (hex)"; bad = 1
            }
        }
        END { exit bad }' || bad=1
done

for o in "$@"; do
    echo "OBJECT $o"
    $readelf -SW "$o" | sed 's/^ *\[ *\([0-9]*\)\]/SECT \1/' | grep '^SECT'
    $readelf -sW "$o" | sed 's/^/SYM /'
    $readelf -rW "$o" | sed 's/^/REL /'
done | awk '
    $1 == "OBJECT" { obj = $2; next }
    $1 == "SECT"   { sect[obj, $2] = $3; next }
    $1 == "SYM" && $8 ~ /^[0-9]+$/ {
        name = $9
        if ($5 == "SECTION") name = sect[obj, $8]
        if ($5 == "SECTION" || $6 == "LOCAL") where[obj, name] = sect[obj, $8]
        else where["", name] = sect[obj, $8]
        next
    }
    $1 == "REL" && $2 == "Relocation" { from = $4; gsub(/[^A-Za-z0-9_.]/, "", from); sub(/^\.rela/, "", from); next }
    $1 == "REL" && $4 ~ /^R_PPC/ { n++; robj[n] = obj; rsect[n] = from; rtype[n] = $4; rname[n] = $6; roff[n] = $2 }
    END {
        for (i = 1; i <= n; i++) {
            if (rsect[i] ~ /^\.(debug|gnu|comment)/) continue
            to = ((robj[i], rname[i]) in where) ? where[robj[i], rname[i]] : where["", rname[i]]
            if (rtype[i] !~ /^R_PPC_(REL24|PLTREL24|LOCAL24PC|REL14)/)
                { print robj[i] ": " rsect[i] "+" roff[i] ": " rtype[i] " to " rname[i]; bad = 1 }
            else if (to != rsect[i])
                { print robj[i] ": " rsect[i] "+" roff[i] ": a branch to " rname[i] " in " (to == "" ? "no object" : to); bad = 1 }
        }
        printf "checkppc: %d relative branches between functions\n", n
        exit bad
    }' || bad=1

exit $bad
