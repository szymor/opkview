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
- Repacking calls `mksquashfs` (squashfs-tools), an optional runtime dependency.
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
- [ ] GTK viewer: file tree, previews, extraction, drag and drop, several windows
- [ ] GTK viewer: compatibility, problems, comparison, editing, library window
- [ ] Desktop integration: launcher, MIME type, thumbnailer
- [ ] Automated tests, including damaged and hostile packages
- [ ] Remove the Python version, update the readme

## Bugs of the Python version that must not come back

- An empty `Exec=` stops the package from loading.
- A bad file given on the command line ends in a traceback.
- The program starts only from its own directory.
- Extraction drops permissions, mishandles symlinks and reports no errors.
- File names from the package are used unchecked when extracting.
