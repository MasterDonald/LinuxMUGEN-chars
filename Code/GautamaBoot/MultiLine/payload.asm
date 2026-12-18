BITS 32
org 0
; GautamaBoot -- STAGE 2 (the gathered payload, copied to S by stage 1).
; ebp = S (payload base), esp = S-0x20. Position-independent: every address
; is ebp-relative; the only absolute addresses are engine functions.
;
; Layout (offsets from S):  0: jmp over names   2: name1 (+NUL slot, 25)
;                           27: name2 (+NUL slot)   45: code
;
; Chunking: build.py splits these bytes into K = 3 ordinary file lines (no marker).

  jmp short code                       ; EB 2B : skip the names

name1: db "GautamaBoot/Gautama.def"    ; argv[1] -> chars/GautamaBoot/Gautama.def
term1: db 'X'                          ; runtime NUL (placeholder: 'X')
       db 'X'                          ; pad (avoids 0x1a in the name2 displacement)
name2: db "GautamaBoot/2.def"          ; argv[2] -> chars/GautamaBoot/2.def
term2: db 'X'                          ; runtime NUL

code:
  xor eax, eax
  mov [ebp + 0x19], al                  ; term1 = 25
  mov [ebp + 0x2c], al                  ; term2 = 44
  lea esp, [esp - 0x3a0]               ; opts (0x32c) ends below S
  mov ebx, esp                         ; &opts
  lea eax, [ebp + 0x1b]                 ; name2 = 27
  push eax                             ; argv[2]
  lea eax, [ebp + 0x02]                 ; name1 = 2
  push eax                             ; argv[1]
  push eax                             ; argv[0] dummy
  mov ecx, esp
  push ecx                             ; argv
  push byte 3
  push ebx                             ; &opts
  mov eax, 0x0808ca40                  ; ParseCmdLine
  call eax
  add esp, 0xc
  push ebx
  mov eax, 0x0809c6f0                  ; QuickVSSetup
  call eax
  add esp, 4
  xor eax, eax
  push eax
  mov eax, 0x0809cb60                  ; MainLoop(0)
  call eax
  xor ebx, ebx
  xor eax, eax
  mov al, 0xfc                         ; exit_group
  int 0x80
