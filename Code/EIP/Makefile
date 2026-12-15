# Makefile for eiphook.
#
# Builds the launcher `eiphook` (an x86-64 program) with the payload (i386
# code that runs inside the game) embedded in it:
#
#   payload_stubs.S, payload.c --(gcc -m32)--> payload_stubs.o, payload.o
#     --(ld, payload.ld)--> payload.elf    linked at PAYLOAD_BASE
#     --(objcopy -O binary)--> payload_bin raw image
#     --(xxd -i)--> payload_bin.h          C array, #included by eiphook.c
#   eiphook.c --(gcc)--> eiphook
#
# Needs: gcc able to build 32-bit code (-m32; "multilib" packages such as
# gcc-multilib on Debian/Ubuntu), GNU binutils (ld, objcopy) and xxd
# (usually shipped with vim). No 32-bit C library is needed: the payload
# uses none.
#
#   make                         build ./eiphook
#   make install GAMEDIR=dir     copy it into a MUGEN folder
#   make clean                   remove everything built

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
LD      ?= ld
OBJCOPY ?= objcopy

# Payload: freestanding i386 code that runs inside the game. No C library,
# no position independence (it is linked at a fixed address), nothing that
# needs runtime support (stack protector, CET, unwind tables), no SSE/MMX
# (the game is i686 code and does not expect it), and 4-byte stack
# alignment, as the game's own code (GCC 2.96) does not keep more.
P_CFLAGS = -m32 -march=i686 -O2 -Wall -Wextra -std=gnu99 -ffreestanding -fno-builtin \
           -fno-pic -fno-pie -fno-stack-protector -fcf-protection=none \
           -fno-asynchronous-unwind-tables -mno-sse -mno-mmx \
           -mpreferred-stack-boundary=2

all: eiphook

payload_stubs.o: payload_stubs.S eiphook_cfg.h
	$(CC) -m32 -c -o $@ $<

payload.o: payload.c eiphook_cfg.h
	$(CC) $(P_CFLAGS) -c -o $@ $<

payload.elf: payload_stubs.o payload.o payload.ld
	$(LD) -m elf_i386 -nostdlib -static --no-warn-rwx-segments -T payload.ld -o $@ payload_stubs.o payload.o

payload_bin: payload.elf
	$(OBJCOPY) -O binary $< $@

payload_bin.h: payload_bin
	xxd -i $< > $@

eiphook: eiphook.c eiphook_cfg.h payload_bin.h
	$(CC) $(CFLAGS) -o $@ eiphook.c

install: eiphook
	@test -n "$(GAMEDIR)" || { echo "usage: make install GAMEDIR=<MUGEN folder>"; exit 1; }
	@test -e "$(GAMEDIR)/mugen" || echo "note: $(GAMEDIR) has no 'mugen' file"
	install -m 755 eiphook "$(GAMEDIR)/eiphook"

clean:
	rm -f payload_stubs.o payload.o payload.elf payload_bin payload_bin.h eiphook

.PHONY: all install clean
