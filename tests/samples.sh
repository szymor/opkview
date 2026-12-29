#!/bin/sh
# Usage: samples.sh OPKTOOL MKELF DIR. Makes packages in DIR, together with what
# OPKTOOL prints about them, for parity.sh to compare with a build for another system.
set -e
T=$(realpath "$1"); MKELF=$(realpath "$2"); HERE=$(realpath "$(dirname "$0")")
mkdir -p "$3"; cd "$3"
P=$(mktemp -d); trap 'rm -rf "$P"' EXIT
mkdir -p "$P/data/sub"
"$MKELF" "$P/game" mips32 hard uclibc libSDL-1.2.so.0 libown.so.1
"$MKELF" "$P/data/libown.so.1" mips32 hard none libstrange.so.3
printf '#!/bin/sh\nexec ./game\n' > "$P/run.sh"
chmod 755 "$P/game" "$P/run.sh"
printf '\211PNG\r\n\032\n\0\0\0\rIHDR\0\0\0 \0\0\0 \10\2\0\0\0' > "$P/icon.png"
printf 'Zażółć\r\nmanual\r\n' > "$P/manual.txt"
seq 60000 > "$P/data/sub/numbers.bin"
truncate -s 300000 "$P/data/hole.bin"; : > "$P/data/empty"; : > "$P/data/zażółć ☃.txt"
ln -s numbers.bin "$P/data/sub/link"
printf '[Desktop Entry]\nName=Test "Game" \\\\ x\nComment=Zażółć\nExec=run.sh %%f\nIcon=icon\nCategories=games;\nX-OD-Manual=manual.txt\nMimeType=application/x-rom;\nType=Application\n' > "$P/default.retrofw.desktop"
find "$P" -exec touch -h -d '2021-03-04 05:06:07 UTC' {} +
for c in gzip lzo xz lz4 zstd; do
	mksquashfs "$P" $c.opk -noappend -all-root -no-progress -comp $c >/dev/null 2>&1 || rm -f $c.opk
done
sed -i 's/^Name=.*/Name=Newer/; s/^Exec=.*/Exec=missing/' "$P/default.retrofw.desktop"
rm "$P/data/empty"; echo new > "$P/added"
mksquashfs "$P" newer.opk -noappend -all-root -no-progress >/dev/null 2>&1
rm -rf "$P"/*; echo x > "$P/a.txt"; mkdir "$P/d"; echo y > "$P/d/A"; echo z > "$P/d/a"
mksquashfs "$P" case.opk -noappend -all-root -no-progress >/dev/null 2>&1
rm -rf "$P"/*; echo x > "$P/a.txt"; echo y > "$P/up\\..\\evil"
mksquashfs "$P" name.opk -noappend -all-root -no-progress >/dev/null 2>&1
rm -rf "$P"/*; echo x > "$P/a.txt"; echo y > "$P/nul.txt"
mksquashfs "$P" device.opk -noappend -all-root -no-progress >/dev/null 2>&1
head -c 3000 gzip.opk > cut.opk; echo 'not a package' > text.opk
"$HERE/parity.sh" --write "$T"
