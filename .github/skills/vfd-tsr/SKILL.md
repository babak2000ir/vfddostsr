---
name: vfd-tsr
description: Project knowledge for VFD, an MS-DOS 6.22 TSR in Turbo C++ 3.0 that emulates floppy drive A from .img files. Use for any work on VFD.CPP, including compile errors, INT 13h, XMS, INT 2Fh, TSR behaviour, disk swapping and testing.
---

# VFD

## Status
Version 1.0 release preparation: `VFD.cpp` identifies itself as v1.0 and the
repository includes a prebuilt DOS executable, `VFD.EXE`. The GitHub release
has not yet been published.

## Goal
A TSR that mounts floppy images as A: and lets the user swap between a queue of
images. Saving to images is not a goal, so the drive is read-only.
Wanted later: a popup dialog to unmount and mount, drive B:.

## Command line
- `VFD <dir>`: load all *.IMG; install, or replace the resident list
- `VFD /NEXT`: mount the next image
- F11: mount the next image and beep when the mounted image changes
- `VFD /UNLOAD`: unload VFD if resident, restoring the previous INT 13h and
  INT 2Fh and INT 15h vectors (when F11 support is present), and releasing its
  XMS and DOS memory
- `VFD <dir> /DEBUG FAT` (also `VFD /DEBUG FAT <dir>`): force FAT mode for all
  loaded images instead of trying XMS
- No argument, extra arguments or an unknown switch: help
- Help also reports whether VFD is resident; if so, it lists each queued image
  filename, its FAT volume label, that disk's XMS/FAT mode, and marks the disk
  mounted on A:.

## Toolchain constraints
- Turbo C++ 3.0, 16-bit real mode, small model, stack checking off.
- The developer builds on a DOS machine. When fixing code, also list the exact
  lines to change so they can be typed in by hand.
- Use no modern C features. Declare variables at the start of a block.
- `dir.h` defines MAXEXT and similar MAX* names; do not reuse them.
- `VFD.CPP` should work whether compiled as C or C++ (see the `Isr` typedef).
- Inline asm may need TASM with command-line TCC.

## Design
- INT 13h hook serves DL=0 and chains every other drive.
- XMS mode: whole image in one XMS block.
- FAT mode (not enough XMS): at load time, map the file's hard disk sector runs;
  read them through INT 13h DL=80h. C: only, active primary partition.
- `/DEBUG FAT` skips XMS loading and forces that FAT mapping path.
- INT 2Fh AH=D7h, AL=0 returns signature 'VF' and a far pointer to the resident
  table; AL=1 returns the volume-label table; AL=2 returns unload metadata;
  AL=3 reports F11 hook support. A second run edits resident state directly.
  Auxiliary data stays outside the original resident table to preserve its
  layout.
- Unload metadata records the PSP segment and previous and installed INT 13h/
  INT 2Fh vectors, plus INT 15h when F11 support is present. Unload refuses if
  metadata is absent or another TSR is currently hooked above VFD.
- After a swap, return AH=06h once so DOS rereads the disk.

## Rules for resident code
- No DOS calls and no C library I/O inside interrupt handlers.
- SS differs from DS there: never pass a near pointer to a local.
- HIMEM.SYS is required for XMS loading and freeing XMS-backed resident disks.
  A forced-FAT load does not need HIMEM unless it replaces XMS-backed disks.


