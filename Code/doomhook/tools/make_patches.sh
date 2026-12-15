#!/bin/sh
# make_patches.sh SF2 OUT
#
# Builds OUT, a General MIDI patch set ("patches.dat") for the DIGMID music
# driver inside MUGEN, from the SoundFont 2 file SF2. mugendoom ships a
# ready-made patches.dat (from third_party/TimGM6mb/TimGM6mb.sf2); this
# script is only needed to rebuild it or to use another SoundFont.
#
# The conversion is done by pat2dat, the tool that comes with Allegro
# 3.9.37 itself, so the datafile matches the Allegro version inside MUGEN.
# The script compiles pat2dat as a 32-bit program, which needs:
#
#   ALSRC  the Allegro 3.9.37 source tree (allegro-3.9.37.tar.gz, unpacked)
#   ALLIB  a directory with include/ and lib/liballeg.a of Allegro 3.9.37
#          built for 32-bit x86 (building that 2002 library with a current
#          compiler takes some fixes; that is outside the scope of this
#          script)
#   gcc -m32 and the 32-bit X11, Xext and Xxf86vm development libraries
#          (liballeg.a refers to them, although pat2dat opens no window)
#
# Example:
#   ALSRC=~/src/allegro-3.9.37 ALLIB=~/src/allegro32 \
#       tools/make_patches.sh third_party/TimGM6mb/TimGM6mb.sf2 patches.dat
#
# Part of mugendoom. Copyright (C) 2026 the mugendoom authors.
# License: GNU GPL version 2 or (at your option) any later version; see COPYING.
set -eu
[ $# -eq 2 ] || { echo "usage: ALSRC=... ALLIB=... $0 SF2 OUT" >&2; exit 2; }
: "${ALSRC:?set ALSRC to the Allegro 3.9.37 source tree}"
: "${ALLIB:?set ALLIB to a 32-bit Allegro 3.9.37 build (include/ and lib/liballeg.a)}"
SF2=$(realpath "$1")
OUT=$(realpath -m "$2")
[ -f "$ALSRC/tools/pat2dat.c" ] || { echo "$ALSRC is not the Allegro 3.9.37 source" >&2; exit 1; }
[ -f "$ALLIB/lib/liballeg.a" ] || { echo "$ALLIB/lib/liballeg.a not found" >&2; exit 1; }

W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
# pat2dat needs the datafile editing code (datedit.c) and its plugins; the
# plugin list header is generated the way Allegro's makefile does it.
cp "$ALSRC/tools/pat2dat.c" "$ALSRC/tools/datedit.c" "$ALSRC/tools/datedit.h" "$W/"
cp -r "$ALSRC/tools/plugins" "$W/plugins"
mkdir -p "$W/obj/unix"
cat "$ALSRC"/tools/plugins/*.inc > "$W/obj/unix/plugins.h"
cp "$SF2" "$W/bank.sf2"
# -std=gnu99 -fgnu89-inline: Allegro 3.9.37's headers predate C99 inline
# semantics and clash with C23 math declarations otherwise.
( cd "$W" &&
  gcc -m32 -std=gnu99 -O1 -w -fgnu89-inline -fcommon -I"$ALLIB/include" -I. -o pat2dat \
      pat2dat.c datedit.c plugins/*.c "$ALLIB/lib/liballeg.a" \
      -lm -lpthread -lXxf86vm -lXext -lX11 -ldl &&
  ./pat2dat -o -c patches.dat bank.sf2 >/dev/null )
mkdir -p "$(dirname "$OUT")"
cp "$W/patches.dat" "$OUT"
chmod 644 "$OUT"
echo "make_patches: $OUT ($(stat -c %s "$OUT") bytes) from $(basename "$SF2")"
