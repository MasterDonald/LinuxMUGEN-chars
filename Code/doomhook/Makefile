# Makefile for mugendoom: DOOM II inside M.U.G.E.N beta 2002.04.14 for Linux.
#
# Builds one program, ./mugendoom: an x86-64 launcher with the i386 payload
# (the DOOM engine plus glue code) embedded in it. See README.md.
#
#   make MUGEN=/path/to/mugen            build (needs your copy of the game)
#   make install GAMEDIR=/path/to/game   copy mugendoom and patches.dat there
#   make clean                           remove build/ and mugendoom
#
# Requirements: gcc able to build 32-bit code (-m32, "multilib"), GNU
# binutils (ld, nm, objcopy), xxd, upx (to unpack the game executable).
#
# The game executable is needed at build time because the payload is linked
# against the functions inside it: tools/gen_syms.sh copies it into build/,
# unpacks the copy, checks that it is exactly MUGEN 2002.04.14 and reads its
# symbol table. The original file is only read.
#
# Part of mugendoom. Copyright (C) 2026 the mugendoom authors.
# License: GNU GPL version 2 or (at your option) any later version; see COPYING.

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
MUGEN   ?= ../mugen
GAMEDIR ?=

DG      := third_party/doomgeneric/doomgeneric
B       := build

# The DOOM engine: doomgeneric's own list of engine files (SRC_DOOM in its
# Makefile) without its platform layer (i_video.c, doomgeneric_*.c) and
# sound back-ends, which payload/ replaces.
DG_SRC  := dummy am_map doomdef doomstat dstrings d_event d_items d_iwad d_loop \
           d_main d_mode d_net f_finale f_wipe g_game hu_lib hu_stuff info i_cdmus \
           i_endoom i_joystick i_scale i_sound i_system i_timer memio m_argv m_bbox \
           m_cheat m_config m_controls m_fixed m_menu m_misc m_random p_ceilng \
           p_doors p_enemy p_floor p_inter p_lights p_map p_maputl p_mobj p_plats \
           p_pspr p_saveg p_setup p_sight p_spec p_switch p_telept p_tick p_user \
           r_bsp r_data r_draw r_main r_plane r_segs r_sky r_things sha1 sounds \
           statdump st_lib st_stuff s_sound tables v_video wi_stuff w_checksum \
           w_file w_main w_wad z_zone w_file_stdc i_input doomgeneric mus2mid

# The payload's own code (payload/*.c).
GLUE    := mugen_glue mugen_video mugen_sound mugen_music dsp_emu libc_shim

# Payload compiler flags:
#  -m32 -march=i686 ...        code for the game's 32-bit process; no SSE (the
#                              game's 2002 code does not preserve SSE state)
#  -fno-pic -fno-pie           the image runs at a fixed address
#  -fno-stack-protector, -fcf-protection=none, -D_FORTIFY_SOURCE=0
#                              these need support code the game's C library
#                              does not have
#  -mpreferred-stack-boundary=2  the game calls the payload with a 4-byte
#                              aligned stack
#  -std=gnu99 -D_DEFAULT_SOURCE  current glibc headers redirect some functions
#                              to C23 names (__isoc23_*) under _GNU_SOURCE or
#                              C23; these settings keep the plain names, which
#                              the game's C library has
#  -DFEATURE_SOUND             doomgeneric with sound and music
#  -DDOOMGENERIC_RESX/RESY     size of doomgeneric's unused 32-bit frame buffer
P_CFLAGS := -m32 -march=i686 -O2 -std=gnu99 -fno-pic -fno-pie -fno-stack-protector \
            -fcf-protection=none -fno-asynchronous-unwind-tables -mno-sse -mno-mmx \
            -mpreferred-stack-boundary=2 -fno-strict-aliasing -fcommon \
            -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -D_DEFAULT_SOURCE -DNDEBUG \
            -DNORMALUNIX -DLINUX -DFEATURE_SOUND \
            -DDOOMGENERIC_RESX=320 -DDOOMGENERIC_RESY=200 \
            -Icompat -I$(DG) -Ipayload

DG_OBJ   := $(addprefix $(B)/dg/,$(addsuffix .o,$(DG_SRC)))
GLUE_OBJ := $(addprefix $(B)/glue/,$(addsuffix .o,$(GLUE)))
LIBGCC   := $(shell $(CC) -m32 -print-libgcc-file-name)

all: mugendoom

# The game's symbol table as a linker script of PROVIDE(name = address).
$(B)/mugen_syms.ld: tools/gen_syms.sh
	@test -f "$(MUGEN)" || { echo "Set MUGEN to your MUGEN executable: make MUGEN=/path/to/mugen" >&2; exit 1; }
	tools/gen_syms.sh "$(MUGEN)" $(B)

# doomgeneric, unmodified (its own warnings are not ours to fix).
$(B)/dg/%.o: $(DG)/%.c
	@mkdir -p $(@D)
	@echo "  CC $<"; $(CC) $(P_CFLAGS) -w -c -o $@ $<

# m_config.c: doomgeneric compiles out reading and writing DOOM's settings
# file; a copy with those two functions switched back on is compiled instead
# (the doomgeneric tree stays untouched). The test makes sure both were found.
$(B)/src/m_config.c: $(DG)/m_config.c
	@mkdir -p $(@D)
	sed '/^static void \(Save\|Load\)DefaultCollection/,/^#if ORIGCODE/ s|^#if ORIGCODE|#if 1 /* mugendoom: settings file enabled */|' $< > $@
	@test $$(grep -c 'mugendoom: settings file enabled' $@) = 2

$(B)/dg/m_config.o: $(B)/src/m_config.c
	@mkdir -p $(@D)
	@echo "  CC $< (patched copy)"; $(CC) $(P_CFLAGS) -w -c -o $@ $<

# The payload's own code, with warnings.
$(B)/glue/%.o: payload/%.c payload/mugen_api.h payload/mugendoom_cfg.h
	@mkdir -p $(@D)
	@echo "  CC $<"; $(CC) $(P_CFLAGS) -Wall -Wextra -c -o $@ $<

$(B)/glue/header.o: payload/header.S payload/mugendoom_cfg.h
	@mkdir -p $(@D)
	@echo "  AS $<"; $(CC) -m32 -Ipayload -c -o $@ $<

# Link the payload. First a relocatable link, to check that every symbol
# taken from the game is in payload/game_imports.txt: a name that only
# resolves because the game happens to contain a symbol of that name would
# otherwise link silently. libgcc supplies 64-bit arithmetic helpers.
$(B)/payload.elf: $(B)/glue/header.o $(GLUE_OBJ) $(DG_OBJ) payload/payload.ld \
                  $(B)/mugen_syms.ld payload/game_imports.txt tools/check_imports.sh
	ld -m elf_i386 -r -o $(B)/payload.r.o $(B)/glue/header.o $(GLUE_OBJ) $(DG_OBJ)
	tools/check_imports.sh $(B)/payload.r.o $(LIBGCC) payload/game_imports.txt $(B)/mugen_syms.ld
	ld -m elf_i386 -nostdlib -static --no-warn-rwx-segments -L$(B) -T payload/payload.ld \
	   -Map $(B)/payload.map -o $@ $(B)/glue/header.o $(GLUE_OBJ) $(DG_OBJ) $(LIBGCC)

# The raw image, then as a C array for the launcher.
$(B)/payload_bin: $(B)/payload.elf
	objcopy -O binary $< $@

$(B)/payload_bin.h: $(B)/payload_bin
	cd $(B) && xxd -i payload_bin > payload_bin.h

mugendoom: launcher/mugendoom.c payload/mugendoom_cfg.h $(B)/payload_bin.h
	$(CC) $(CFLAGS) -Ipayload -I$(B) -o $@ launcher/mugendoom.c

# Copies the launcher (self-contained) and the patch set next to the game.
install: mugendoom
	@test -n "$(GAMEDIR)" || { echo "Set GAMEDIR to your MUGEN folder: make install GAMEDIR=/path/to/game" >&2; exit 1; }
	@test -f "$(GAMEDIR)/mugen" || { echo "$(GAMEDIR) does not contain mugen" >&2; exit 1; }
	install -m 755 mugendoom "$(GAMEDIR)/mugendoom"
	install -m 644 patches.dat "$(GAMEDIR)/patches.dat"

# build/ contains an unpacked copy of the game executable: never distribute it.
clean:
	rm -rf $(B) mugendoom

.PHONY: all install clean
