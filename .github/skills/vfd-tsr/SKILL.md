---
name: vfd-tsr
description: Project knowledge for VFD, an MS-DOS 6.22 TSR in Turbo C++ 3.0 that emulates floppy drive A from .img files. Use for any work on VFD.CPP, including compile errors, INT 13h, XMS, INT 2Fh, TSR behaviour, disk swapping and testing.
---

# VFD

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

## Status (27 Dec 2026)
- Fixed Turbo C++ declaration errors for `flushCaches` by adding its forward
  prototype before its first use.
- Fixed: interrupt pointer type mismatch in C++ mode.
- Help reports resident status and each queued image's filename, FAT volume
  label, per-disk mode, and mounted status. Labels come from the FAT root
  directory, with the boot-sector label as fallback.
- Fixed FAT label entries with additional attribute bits being missed, and
  corrected far-string formatting and fixed-width table columns in help output.
- Added `/UNLOAD` to unhook VFD and release its XMS handles and DOS memory.
- Added `/DEBUG FAT` with a directory to bypass XMS and require FAT mapping.
- Help disk table uses `#`, `Disk Label`, `File Name`, and `Mode` tab-separated
  columns; the mounted disk is marked by `*` beside its row number.
- F11 advances to the next image and beeps; the INT 15h keyboard intercept is
  restored by `/UNLOAD`, which also refuses if another TSR hooks it afterward.
  An older resident version must be unloaded before installing a build with
  F11 support.

## Test order
1. One image in XMS mode: `DIR A:`, `COPY A:\*.* C:\TEST`.
2. Two different images: `/NEXT` must refresh the listing.
3. `/DEBUG FAT <dir>`: compare copies with `FC /B`.
4. Help with and without a resident VFD: verify the queue shows volume labels,
   image filenames, per-disk modes, and the mounted-image marker; confirm the
   columns align and test a root volume-label entry with extra attribute bits.
5. `/DEBUG FAT` with a directory: verify all disks report FAT and work; test
    both accepted argument orders.
6. `/UNLOAD`: verify hooks are restored, memory is released, and a later run
    reports that VFD is not resident. Verify unload is refused if another TSR
    has hooked any VFD vector afterward.
7. Press F11 with two images queued: verify the mounted image advances, DOS
    rereads the disk, a beep sounds, and F11 does not reach the foreground app.
    Verify replacing an older resident build requires unloading it first.
