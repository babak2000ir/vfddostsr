# VFD

VFD is a read-only MS-DOS 6.22 TSR that presents floppy disk image files as
drive A:. It can load a queue of images and switch the mounted image without
restarting DOS.

## Download

Download `VFD.EXE` from the [GitHub Releases](https://github.com/babak2000ir/vfddostsr/releases)
page and copy it to a directory on the DOS machine.

## Requirements

- MS-DOS 6.22 or a compatible real-mode DOS environment.
- `HIMEM.SYS` for the default XMS loading mode.
- For forced FAT mode, the image files must be on `C:` on an active primary
  partition. Forced FAT mode does not require `HIMEM.SYS`, unless replacing
  images already loaded in XMS.

## Usage

Run these commands from DOS:

```text
VFD <directory>                 Load all *.IMG files from a directory
VFD /NEXT                       Mount the next image
VFD /UNLOAD                     Unload VFD and restore its interrupt vectors
VFD <directory> /DEBUG FAT      Force FAT mode
VFD /DEBUG FAT <directory>      Force FAT mode (alternate order)
```

Press **F11** to mount the next image. The drive is read-only. VFD loads up to
20 images; the first image is mounted as A: when loaded. Running `VFD` without
arguments displays help and resident status.

## Building from source

The source is `VFD.cpp`. Build it with Turbo C++ 3.0 for the 16-bit real-mode
small model, with stack checking disabled. Inline assembly may require TASM
when using command-line TCC. The included `VFD.EXE` is the prebuilt DOS binary.

## Release

The v1.0 release notes are in [CHANGELOG.md](CHANGELOG.md). To publish a
release, create the `v1.0` tag and attach `VFD.EXE` to the GitHub release.

## License

This project is distributed under the MIT License; see [LICENSE](LICENSE).
