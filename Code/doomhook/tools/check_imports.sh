#!/bin/sh
# check_imports.sh OBJ LIBGCC ALLOWED SYMS
#
# Safety check of the payload link. OBJ is the payload linked as one
# relocatable object; its undefined symbols are what it takes from outside.
# Those provided by LIBGCC (compiler helpers) are fine; every other one
# comes from the game through SYMS (build/mugen_syms.ld) and must be in the
# reviewed list ALLOWED (payload/game_imports.txt). The check fails when a
# symbol is missing from the game, or comes from the game without having
# been reviewed: that would mean the payload silently binds to some game
# function or variable that merely shares a name with what it expects.
#
# Leaves the list of imports in the directory of OBJ (imports.txt).
#
# Part of mugendoom. Copyright (C) 2026 the mugendoom authors.
# License: GNU GPL version 2 or (at your option) any later version; see COPYING.
set -eu
OBJ=$1 LIBGCC=$2 ALLOWED=$3 SYMS=$4
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

# __payload_end comes from the linker script
nm -u "$OBJ" | awk '$2 != "__payload_end" {print $2}' | sort -u > "$T/undef"
nm -g --defined-only "$LIBGCC" 2>/dev/null | awk 'NF==3 {print $3}' | sort -u > "$T/libgcc"
comm -23 "$T/undef" "$T/libgcc" > "$T/imports"
sed -n 's/^PROVIDE(\([A-Za-z0-9_]*\) = .*/\1/p; s/^\([A-Za-z0-9_]*\) = .*/\1/p' "$SYMS" | sort -u > "$T/game"
grep -v '^#' "$ALLOWED" | awk 'NF {print $1}' | sort -u > "$T/allowed"

rc=0
for s in $(comm -23 "$T/imports" "$T/game"); do
    echo "check_imports: $s is used by the payload but not in the game" >&2
    rc=1
done
for s in $(comm -12 "$T/imports" "$T/game" | comm -23 - "$T/allowed"); do
    echo "check_imports: $s comes from the game but is not in game_imports.txt" >&2
    rc=1
done
cp "$T/imports" "$(dirname "$OBJ")/imports.txt"
[ $rc = 0 ] && echo "check_imports: $(wc -l < "$T/imports") game symbols used, all reviewed"
exit $rc
