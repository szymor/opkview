# Tiny OPK Viewer

A small, fast tool for looking into OpenDingux and RetroFW packages, for Linux and Windows.
Written in C, with GTK 3 on Linux and plain Win32 on Windows.

![Screenshot](screenshot1.png)

## Features

- file tree with text and image previews, extraction of everything or a single file
- application details, required libraries and manuals
- compatibility check for GCW Zero, RetroFW handhelds, the Dingoo A320 family and the RS-90:
  processor, floating point, C library and shared libraries
- search for packaging mistakes, such as a missing icon or a program that is not executable
- comparison of two packages
- editing of the application details and the icon
- folder view with search and duplicate detection (*File > Open Folder*)
- package icons in file managers (Linux only)
- `opktool`, a command line tool that does all of this without windows

## Download

Every push to `master` that passes the tests is published as the
[latest release](https://github.com/szymor/opkview/releases/latest), for 64-bit Linux and Windows.
The Windows version is a single `opkview.exe` that needs no installation.
Older automatic builds are removed.

## Building

You need a C compiler, Meson, GTK 3, zlib and LZO. liblzma, LZ4 and Zstandard are used when
present. The tests need `mksquashfs` from squashfs-tools; the programs do not.

On Arch Linux:

```bash
sudo pacman -S --needed base-devel meson gtk3 lzo squashfs-tools
```

Then:

```bash
meson setup build
```

```bash
meson install -C build
```

`-Dgui=disabled` builds only `opktool`, and `-Dglib=disabled` builds it without GLib.
`meson test -C build` runs the tests.

On Windows, install [MSYS2](https://www.msys2.org) and run this in its UCRT64 terminal:

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,meson,ninja,pkgconf,zlib,lzo2,xz,lz4,zstd}
```

```bash
meson setup build
```

```bash
meson compile -C build
```

The programs are `build/src/opkview.exe` and `build/src/opktool.exe`. To build them on Linux
instead, use MinGW-w64 with `meson setup --cross-file windows.ini build-win`.

## Command line

```
opkview [PACKAGE or FOLDER...]

opktool info [--json] game.opk          describe a package
opktool extract game.opk DIR            unpack it
opktool check game.opk                  find packaging mistakes
opktool compat --device gcw0 game.opk   will it run there?
opktool diff old.opk new.opk            compare two packages
opktool set game.opk Version=2          change the .desktop file
opktool put game.opk icon.png=new.png   add or replace a file
opktool pack DIR game.opk               make a package
opktool scan --duplicates DIR           find duplicates
```

`opktool --help` lists everything.

## Devices

The built-in profiles follow the build configurations of OpenDingux and RetroFW. Their library
lists are approximate, so a warning about a library is a hint and not a verdict. Add your own
device, or replace a built-in one of the same name, in `~/.config/opkview/devices/NAME.ini`
(`%LOCALAPPDATA%\opkview\devices\NAME.ini` on Windows):

```ini
[Device]
Name=My handheld
Platforms=gcw0;
Arch=mips
ISA=32
Release=2
Float=hard
Libc=uclibc
# library names, or a folder with the unpacked system of the device
Libraries=libSDL-1.2.so.0;libz.so.1
RootFS=/path/to/rootfs
```

## Differences on Windows

Windows has no file modes, so new files get them from their contents: programs and scripts become
executable. Files already in a package keep theirs. Links are extracted as copies. Packages with
file names that Windows does not allow can be viewed but not extracted.

## Licence

GNU Library General Public License, version 2, see [COPYING](COPYING). The bundled part of
[squashfuse](https://github.com/vasi/squashfuse) has a [BSD licence](subprojects/squashfuse/LICENSE).
LZO itself is under the GPL, which matters if you distribute binaries.
