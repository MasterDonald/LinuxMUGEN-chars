# GautamaBoot - LINMUGEN SuperNull (StateDef Overflow)

# Summary
This file serves to explain how different LINMUGEN StateDef Overflow is from newer MUGEN engine
versions such as WinMUGEN and to illustrate the underlying restrictions and challenges it poses.

## 1. The vulnerability

- **Where:** `SCtrlParseState` (0x080d1c90) copies the header text of a `[Statedef …]` line
  with an unbounded `strcpy` (`call 0x081e05d0`) into `group`, a 76-byte stack buffer at ESP+0x50.
- **Offsets from `group`:** saved EBX/ESI/EDI/EBP at 76/80/84/88, **return address at 92**,
  then the parameters: `tp` at 96, `out` at 100, header text at 104, expression owner at 108.
- **Threshold:** the header must reach offset 92 to overwrite the return address.
- **Trigger:** the character's state file is parsed. That happens when the character is
  selected into a match, or named on the quick-VS command line. A scan-time trigger was
  audited and found unreachable.
- **Callers:** two functions call `SCtrlParseState`, and they pass `tp` at different
  offsets (see section 2).

## 2. The `tp` handle (important)

The overflow destroys `tp` in the callee's frame (`group+96` is overwritten), so the payload
must find the handle somewhere else. The handle is the caller's argument, and the overflow
does not reach it.

| caller | when used | `tp` at `group+…` | at entry (ESP = group+112) |
|---|---|---|---|
| `SctrlReadFileTP` 0x080d19b0 | main `st=` file of a folder character (via `PlayerSTLoadTP`) | **336** | `[esp+0xe0]` |
| `SctrlAddFileTP` 0x080d1b30 | zip characters, `st0..st9`, `cmd`, `stcommon` (via `PlayerSTLoadAppend`, `PlayerDefLoadZip`) | **340** | `[esp+0xe4]` |

**Rule:** the stage-1 offset is only correct for the caller that is actually in use. A payload
placed in an appended file would read the wrong slot. The current stage 1 reads `[esp+0xe0]`,
so it is correct only for the main `st=` file.

**How the handle is used:** `tp+0x4` is the resident text buffer (one heap allocation),
`tp+0x20` is the line-pointer array in file order, and `tp+0x24` is the line count. At the
header parse, count = 4 for the test file (header + 3 payload lines). `[TPEnd]` is not in
the array.

## 3. Header-line layout (`MultiLine.st`, line 1)

| offset (from `group`) | content | role |
|---|---|---|
| 0..8 | `Statedef ` | keyword required by `strimatch` |
| 9..91 | `0x90` pad | the hole before the return address |
| 92 | `0x08048c34` | return to `add esp,0xc ; ret` |
| 96 | `0x082d33a1` | `tp` = ZERO_BSS |
| 100 | `0x082d33a1` | `elems` = ZERO_BSS |
| 104 | `0x082d33a1` | `expr` = ZERO_BSS |
| 108 | `0x08232817` | `jmp esp` |
| 112 | stage 1 (21 bytes of code) | reads `tp`, jumps to the payload in the heap |

- **Why ZERO_BSS at 96/100/104:** the pre-return `TPGroupSeek(tp,…)` runs on the overwritten
  `tp`. A zeroed `.bss` address makes it fail cleanly (count word at `+0x2c` is 0), so the
  function returns through the chain instead of faulting.
- **Why `add esp,0xc`, not `0x10`:** the three reused parameter slots (96/100/104) are popped
  by the gadget, and then `jmp esp` lands on 112.
- The header is `[` + image + `]`, and must end in `]`.

**Stage 1** (current, `GautamaBoot/MultiLine/stub.asm`):

    lea esi,[esp+0x70] ; mov esi,[esi+0x70]   esi = tp (group+336 for ReadFileTP)
    mov ebx,[esi+0x20] ; mov eax,[esi+0x24]   line array, count
    sub eax,3          ; mov ebp,[ebx+eax*4]  ebp = payload line 1 (heap)
    jmp ebp                                   run in place

## 4. Payload layout

The payload lives in its own lines after the header. The entry point is line 1, and the
payload runs in place from the heap.

- **Line count K = 3** (`build.py` asserts it equals the `K` in `stub.asm`).
- **Separators:** TextParser packs lines into one heap buffer with one NUL between them.
  Each payload line except the last ends in **`EB 01`**, a 2-byte jump over that NUL. Without
  these, execution breaks at the first separator (`00 31 c0` decodes as `add %dh,(%ecx)`,
  which faults with `ecx = 0`).
- **Split points** must be instruction boundaries. Check them with objdump.
- **The first line's `jmp`** (at the start of line 1) has to be patched to the physical address
  of line 2. Physical offset = logical offset + 3 per separator crossed.
- **Heap is `rwxp`** on this build (`info proc mappings`), so in-place execution is allowed.

Current stage 2 (logical offsets from the payload start):

| offset | content |
|---|---|
| 0 | `EB 2B` (`EB 2E` after patching): jump over the names to code |
| 2 | `GautamaBoot/Gautama.def`, NUL slot at 25 |
| 27 | `GautamaBoot/2.def`, NUL slot at 44 |
| 45 | code: NUL the names, `ParseCmdLine`, `QuickVSSetup`, `MainLoop(0)`, `exit_group(0)` |

Every `ebp`-relative access must stay inside line 1 (names and terminator slots). Code in lines
2 and 3 must not reference other lines, except the one patched jump.

## 4b. Single-line vs multi-line execution

Both variants run the same redirect (section 6). They differ in where the payload sits,
how control reaches it, and how they fail.

| | Single-line | Multi-line (current build) |
|---|---|---|
| Where the payload sits | In the header line. `strcpy` copies it onto the **stack** (the `group` buffer) | In payload lines after the header, in the **heap** buffer |
| How control gets there | The return chain lands on `jmp esp` at 112 and runs from the stack. The legacy image hops from 112 back into a body at 9 | Stage 1 at 112 reads `tp` from `[esp+0xe0]`, sets `ebp` to payload line 1, and jumps there |
| Separators | None: all code is on one line | One NUL between lines. Each line but the last ends in `EB 01` to skip it |
| Size limit | About 253 bytes, the `fgets` line cap. The legacy image is 158 bytes | No fixed cap. K = 3 lines in the current build, and K can grow |
| Extra dependencies | None | The caller's `tp` slot (336 for `SctrlReadFileTP`, 340 for `SctrlAddFileTP`), the heap being `rwxp`, and the `tp+0x20` / `tp+0x24` struct offsets |
| Byte rules | Every header byte must avoid the section 5 forbidden set, including the payload | Header bytes follow the same rules. Each payload line also needs no leading `[`, no leading or trailing whitespace, and splits only at instruction boundaries |
| Failure modes | Overflow too long for the line, or a forbidden byte in the image | Wrong `tp` slot for the caller, a missing `EB 01`, a split inside an instruction, a `K` mismatch, or a non-executable heap |
| Address dependence at run time | None. All addresses are fixed or stack-relative | The heap address is read at run time, so the payload is position-independent |

What stays the same in both: the trigger, the return chain, the three ZERO_BSS slots, the
`ParseCmdLine` / `QuickVSSetup` / `MainLoop` / `exit_group` sequence, and the forbidden-byte
rules. Only the transport changes.

Where to find each one:
- Single-line: `gautboot/SingleLine/stub_singleline.asm`, `gautboot/SingleLine/build_singleline.py`.
- Multi-line: `gautboot/MultiLine/stub.asm`, `gautboot/MultiLine/payload.asm`, `gautboot/MultiLine/build.py`.
- Templates: `gautboot/Templates/SingleLine/` and `gautboot/Templates/MultiLine/`.
  Both reached `exit_group` under gdb.

Tradeoff: single-line has fewer moving parts and no lookup, but it is capped near 250 bytes.
Multi-line has no size cap, but it depends on the handle offset, the heap, and the separator
jumps.

## 5. Forbidden bytes and line rules

These apply to both single-line and multi-line payloads. The line rules apply to multi-line
only. These come from `fgets` (256-byte buffer), TextParser cleaning, and `strcpy`.

| rule | why | enforced |
|---|---|---|
| no `00` | `strcpy` stops, which truncates the line | build.py (header and payload) |
| no `0A` | line end; cleaned out of the line | build.py |
| no `0D` | line end; cleaned out | build.py |
| no `1A` | DOS EOF; the reader stops on it | build.py |
| no `3B` (`;`) | comment; the rest of the line is dropped | build.py |
| no `5D` (`]`) in the **header** | ends the statedef number early | build.py (header) |
| a payload line must not start with `[` | it would be read as a group header | build.py |
| a line must not start or end with whitespace (`09`–`0D`, `20`) | the reader trims them | build.py |
| each line < 255 bytes | `fgets` cap | build.py |

Notes for writing code:

- **NUL inside the code.** Names need NUL terminators at run time. Write placeholders (`'X'`)
  in the file and zero them from the code (`mov [ebp+off], al` with `al = 0`).
- **Displacements.** Keep `ebp`-relative displacements (`[ebp+0x19]`, `[ebp+0x1b]`, …) free of
  forbidden bytes. For example, `0x1a` as a displacement is forbidden. Moving a name by
  one byte fixed this.
- **Absolute addresses** are allowed only for engine functions (static binary). Check each
  address for forbidden bytes too, e.g. `0x08048c34` is fine, but any `…0a…` or `…00…`
  inside an immediate would not be.
- **Stack.** The opts block is reserved with `lea esp,[esp-0x3a0]`. This keeps `opts` below the
  payload, and the displacement has no forbidden bytes. Any value below 0x393 would let
  `ParseCmdLine` overwrite code that is still running.
- **Stack alignment.** `and esp,-16` (`83 e4 f0`) keeps esp 16-byte aligned for calls.

## 6. The redirect

    ParseCmdLine(&opts, 3, {argv0 = name1, argv1 = name1, argv2 = name2})   0x0808ca40
    QuickVSSetup(&opts)                                                      0x0809c6f0
    MainLoop(0)                                                              0x0809cb60
    exit_group(0)                                                            (int 0x80, eax = 0xfc)

- `ParseCmdLine` ignores argv[0]. It fills p1 and p2 from argv[1] and argv[2].
- `name1` = `GautamaBoot/Gautama.def`, `name2` = `GautamaBoot/2.def`. The loader resolves
  them under `chars/`.
- `MainLoop` runs the match, and `GamePlay` reloads the stage and both characters, so the
  half-built state of the hijacked load is discarded.
- The payload never returns. `exit_group` ends the process when the match ends.
