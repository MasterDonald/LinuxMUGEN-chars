# GautamaBoot

## WARNING
This character is a primitive Proof of Concept. Expect random crashes, stalled threads and/or crashes!!
**It's also only stable in WATCH mode**

## Overview
This is the first LINMUGEN SuperNull, which utilizes StateDef Oveflow to start a match via `ParseCmdLine` with a dummy file
when selected on the select screen. Includes two variations of execution:

- `GautamaBoot.st` => Single line StateDef Overflow execution.
- `MultiLine.st` => Multi line StateDef Overflow execution.

Finer details on the payload's origin can be found inside `Code/` directory.

## Plug n play
- Drag `GautamaBoot` within the `char/` dir.
- Write `GautamaBoot` under `[Characters]` within `data/select.def`.
- Select the character in the select screen.
