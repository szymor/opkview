# C port plan

Goal: a small, fast, native OPK viewer in C with GTK 3 and squashfuse.
All work happens on `master`, one commit per step.

## Decisions

- C11, GLib/GTK 3, Meson. No Python at runtime.
- squashfuse is bundled in `subprojects/squashfuse` (unmodified sources, only the
  files needed) and linked statically, so LZO packages open everywhere.
- Three programs share one static core library:
  - `opkview`: the GTK viewer
  - `opktool`: the command line tool, needs GLib but not GTK
  - `opkview-thumbnailer`: icons for file managers
- `.desktop` files are read by a small tolerant parser instead of `GKeyFile`:
  real packages contain malformed lines, and edits must keep the other lines intact.
- Packages were first written with `mksquashfs`; the Windows port replaced that, see below.
- Device profiles come from the OpenDingux and RetroFW buildroot configurations.
  Users can add their own.

## Steps

- [x] Bundle squashfuse
- [x] Core: open, list, read and extract packages; `.desktop`, ELF and file type parsing
- [x] `opktool`: `info` (text and JSON), `list`, `cat`, `extract`
- [x] Validation for packagers: `opktool check`
- [x] Device compatibility: architecture, float ABI, libc, libraries
- [x] Comparing two packages: `opktool diff`
- [x] Metadata editing and repacking: `opktool set`, `opktool pack`
- [x] Folder scan with search and duplicate detection: `opktool scan`
- [x] GTK viewer: file tree, previews, extraction, drag and drop, several windows
- [x] GTK viewer: compatibility, problems, comparison, editing, library window
- [x] Desktop integration: launcher, MIME type, thumbnailer
- [x] Automated tests, including damaged and hostile packages
- [x] Remove the Python version, update the readme

## Bugs of the Python version that must not come back

- An empty `Exec=` stops the package from loading.
- A bad file given on the command line ends in a traceback.
- The program starts only from its own directory.
- Extraction drops permissions, mishandles symlinks and reports no errors.
- File names from the package are used unchecked when extracting.

# Windows port plan

Goal: a native Win32 app next to the GTK one, sharing the C core. One `.exe` without DLLs.

## Decisions

- Separate interfaces: GTK 3 on Linux, plain Win32 on Windows. No framework.
- Everything that is not drawing belongs in the core: previews and editing rules move there.
- The core is one source for both systems. On Windows, `glite` replaces the few GLib
  functions it uses. `-Dglib=disabled` builds `opktool` that way on Linux too, for testing.
- Packages are written by our own squashfs writer, not `mksquashfs`. It copies modes and links
  straight from the old package, which Windows could not keep in a temporary folder.
- Paths are UTF-8 inside and converted to wide strings at the system calls.
- Built with MinGW-w64, locally and in CI (MSYS2). Tested with Wine and on a Windows runner.

## Left out on Windows

Dark mode, thumbnails in Explorer, an installer and file associations. The file tree shows sizes
after the names instead of in a column, messages appear in the status bar instead of a bar on top.
Links are extracted as copies, because creating links needs special rights.

## Steps

- [x] Own squashfs writer, used on Linux as well
- [x] Previews and editing rules moved into the core
- [x] `glite` and the platform layer
- [x] `opktool.exe`, passing the tests
- [x] Win32 viewer: file tree, previews, compatibility, problems, extraction, drag and drop
- [x] Win32 comparison, editing and library windows
- [x] CI builds and tests both systems and publishes them in one release
- [x] Readme
