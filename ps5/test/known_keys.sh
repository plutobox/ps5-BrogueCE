#!/bin/sh
# Print every key Brogue acts on in the dungeon: the case labels of the
# switch in executeKeystroke() (src/brogue/IO.c), one C constant per line
# with a trailing comma, for pad_keys_test.c to put in an array.
#
#   known_keys.sh <src/brogue/IO.c> [preprocessor flags...]
#
# IO.c goes through the C preprocessor with the title's own defines
# (Makefile.native's BROGUEDEFS), so the labels arrive as the numbers and
# characters the title compiles ('k', 63232, ...), and a key behind #ifdef is
# listed only when the title has it.  Only the labels of the switch's own
# level count: the nested switch on the graphics mode is not a key.
# Character and string literals are blanked before braces are counted.
# CPP overrides the preprocessor (default: cc -E).
set -eu

io_c=${1:?usage: known_keys.sh <src/brogue/IO.c> [preprocessor flags...]}
shift

preprocessed=$(mktemp)
trap 'rm -f "$preprocessed"' EXIT
${CPP:-cc -E} -P "$@" "$io_c" > "$preprocessed"

awk -v source="$io_c" '
    function braces(line,    bare, opens, closes) {
        bare = line
        gsub(/\047(\\.|[^\047\\])\047/, "", bare)    # character literals
        gsub(/"(\\.|[^"\\])*"/, "", bare)            # string literals
        opens = gsub(/\{/, "", bare)
        closes = gsub(/\}/, "", bare)
        return opens - closes
    }
    /^void executeKeystroke\(/ { inside = 1; found = 1 }
    !inside { next }
    {
        # depth before this line: 1 in the function, 2 in the switch
        if (switch_depth && depth == switch_depth &&
            match($0, /^[ \t]*case [^:]+:/)) {
            label = substr($0, RSTART, RLENGTH)
            sub(/^[ \t]*case /, "", label)
            sub(/:$/, "", label)
            print label ","
            cases++
        }
        if (!switch_depth && $0 ~ /switch \(keystroke\)/)
            switch_depth = depth + 1
        depth += braces($0)
        if (depth == 0 && seen_open) exit
        if (depth > 0) seen_open = 1
    }
    END {
        if (!found || !cases) {
            print "known_keys.sh: no executeKeystroke switch in " source \
                > "/dev/stderr"
            exit 1
        }
    }
' "$preprocessed"
