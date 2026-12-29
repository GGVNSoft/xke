# FASM for Xeno OS

flat assembler by **Tomasz Grysztar**
Copyright (c) 1999-2026, Tomasz Grysztar. All rights reserved.
License: see `LICENSE.TXT` (same as upstream FASM).

Port to the **Xeno** operating system (x86-64).

## Layout

- `source/*.inc`     — common FASM sources (unmodified upstream)
- `source/xeno64/`   — Xeno-specific port

## Changes from upstream `source/linux/x64/`

- **`source/xeno64/system.inc`** — `syscall` instruction replaced with
  `int $0x80` (Xeno implements Linux x64 syscall numbers via `int 0x80`,
  same ABI: rax=nr, rdi/rsi/rdx/r10/r8/r9=args, return in rax).
  `gettimeofday`/`time`/`getenv` handlers left as stubs (return 0/-1) —
  non-critical for compilation.
- **`source/xeno64/fasm.asm`** — include paths adjusted:
  `include '..\..\...'` -> `include '..\...'`
  (moved from `source/linux/x64/` two levels deep to `source/xeno64/` one level).
- **`source/xeno64/modes.inc`** — unchanged.

## Build

From `xenolith/xeno/`:

    make build/FASM.ELF

## Self-hosting verified

    > fasm /FASM.ASM /FASM2.ELF
    flat assembler  version 1.73.35  (16384 kilobytes memory, x64)
    5 passes, 120512 bytes.
    fasm: exited 0

`FASM2.ELF` byte-identical (120512 bytes) to `FASM.ELF`.
