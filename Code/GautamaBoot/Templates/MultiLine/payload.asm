BITS 32
org 0
; GautamaBoot SCAFFOLD payload (multi-line). No launch code. Executes in place from
; the heap after stage 1 jumps to line 1. Only stack alignment and a clean exit.
;
; Logical layout (build.py splits it at instruction boundaries into K = 3 lines,
; each line but the last ends in EB 01 over the engine's NUL separator):
;   0..2   line 1:  and esp,-16          16-byte stack alignment
;   3..6   line 2:  xor ebx,ebx ; xor eax,eax
;   7..10  line 3:  mov al,0xfc ; int 0x80   exit_group(0)

  and esp, -16
  xor ebx, ebx
  xor eax, eax
  mov al, 0xfc
  int 0x80
