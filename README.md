# Tiny OPK Viewer

A small, fast tool for looking into OpenDingux and RetroFW packages, written in C with GTK 3.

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
- package icons in file managers
- `opktool`, a command line tool that does all of this without GTK

## Download

Every push to `master` that passes the tests is published as the
[latest release](https://github.com/szymor/opkview/releases/latest), for 64-bit Linux.
Older automatic builds are removed.

## Building

You need a C compiler, Meson, GTK 3, zlib and LZO. liblzma, LZ4 and Zstandard are used when
present. Writing packages needs `mksquashfs` from squashfs-tools at run time.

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

`-Dgui=disabled` builds only `opktool`. `meson test -C build` runs the tests.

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
device, or replace a built-in one of the same name, in `~/.config/opkview/devices/NAME.ini`:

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

## Licence

GNU Library General Public License, version 2, see [COPYING](COPYING). The bundled part of
[squashfuse](https://github.com/vasi/squashfuse) has a [BSD licence](subprojects/squashfuse/LICENSE).
LZO itself is under the GPL, which matters if you distribute binaries.
