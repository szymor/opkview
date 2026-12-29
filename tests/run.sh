#!/bin/sh
# Usage: run.sh OPKTOOL MKELF [THUMBNAILER]. Needs mksquashfs; exits with 77 (skipped) without it.
command -v mksquashfs >/dev/null || exit 77
T=$1; MKELF=$2; THUMB=$3
W=$(mktemp -d) || exit 1
trap 'chmod -R u+rwx "$W"; rm -rf "$W"' EXIT
export HOME="$W/home" XDG_CONFIG_HOME="$W/config" LC_ALL=C.UTF-8
fails=0; n=0

ok() { n=$((n+1)); if [ "$2" = "$3" ]; then :; else fails=$((fails+1)); echo "FAIL $1: expected [$2], got [$3]"; fi; }
has() { n=$((n+1)); case "$3" in *"$2"*) ;; *) fails=$((fails+1)); echo "FAIL $1: [$2] not in [$3]";; esac; }
hasnt() { n=$((n+1)); case "$3" in *"$2"*) fails=$((fails+1)); echo "FAIL $1: unexpected [$2] in [$3]";; esac; }
sq() { out=$1; shift; dir=$1; shift; mksquashfs "$dir" "$out" -noappend -all-root -no-progress "$@" >/dev/null 2>&1; }

# --- a good package ---
P="$W/good"; mkdir -p "$P/data/sub"
"$MKELF" "$P/game" mips32 hard uclibc libSDL-1.2.so.0 libown.so.1
"$MKELF" "$P/data/libown.so.1" mips32 hard none libstrange.so.3
chmod 755 "$P/game"
printf '\211PNG\r\n\032\n\0\0\0\rIHDR\0\0\0 \0\0\0 \10\2\0\0\0' > "$P/icon.png"
printf 'Zażółć\r\nmanual\r\n' > "$P/manual.txt"
head -c 400000 /dev/urandom > "$P/data/sub/big.bin"
truncate -s 300000 "$P/data/hole.bin"; : > "$P/data/empty"
ln -s big.bin "$P/data/sub/link"
cat > "$P/default.retrofw.desktop" <<E
# comment
[Desktop Entry]
Name=Test "Game" \\ x
Comment=Zażółć
Exec=game -a %f
Icon=icon
Categories=games;
X-OD-Manual=manual.txt
MimeType=application/x-rom;
broken line
[Other]
Name=Wrong
E
sq "$W/good.opk" "$P"; rc=$?; ok mksquashfs 0 $rc
G="$W/good.opk"

i=$("$T" info "$G"); ok info 0 $?
has name 'Test "Game" \ x' "$i"; has exec 'game -a %f' "$i"; has libs libSDL-1.2.so.0 "$i"
has elf 'MIPS32 release 1, hard-float, uClibc' "$i"; hasnt othergroup Wrong "$i"
if command -v python3 >/dev/null; then
	r=$("$T" info --json "$G" | python3 -Ic 'import json,sys; d=json.load(sys.stdin); print(d["apps"][0]["name"], d["programs"][0]["libraries"], len(d["files"]))')
	ok json "Test \"Game\" \\ x ['libSDL-1.2.so.0', 'libown.so.1'] 11" "$r"
fi
r=$("$T" check "$G"); ok check 0 $?; ok checktext "No problems found." "$r"

# --- extraction, for every compression the tools support ---
for c in gzip lzo xz lz4 zstd; do
	sq "$W/$c.opk" "$P" -comp $c || continue
	"$T" extract "$W/$c.opk" "$W/x-$c"; ok "extract $c" 0 $?
	r=$(diff -r "$P" "$W/x-$c" 2>&1); ok "contents $c" "" "$r"
done
ok mode "$(stat -c %a "$P/game")" "$(stat -c %a "$W/x-gzip/game")"
ok mtime "$(stat -c %Y "$P/game")" "$(stat -c %Y "$W/x-gzip/game")"
ok symlink big.bin "$(readlink "$W/x-gzip/data/sub/link")"
r=$("$T" extract "$G" "$W/x-gzip" 2>&1); ok "no silent overwrite" 2 $?; has exists exists "$r"
"$T" extract -f "$G" "$W/x-gzip"; ok overwrite 0 $?
"$T" extract "$G" "$W/one" data/sub/big.bin; cmp -s "$W/one/big.bin" "$P/data/sub/big.bin"; ok "single file" 0 $?
"$T" cat "$G" data/sub/link | cmp -s - "$P/data/sub/big.bin"; ok "cat through link" 0 $?

# --- compatibility ---
r=$("$T" compat "$G"); ok "compat warns" 1 $?; has "bundled library followed" libstrange.so.3 "$r"; hasnt "bundled library found" 'needs libown' "$r"
r=$("$T" compat --device rs90 "$G"); has softfloat "use soft-float" "$r"; has musl "the device has musl" "$r"
Q="$W/r2"; mkdir "$Q"; "$MKELF" "$Q/run.bin" mips32r2 hard uclibc libSDL-1.2.so.0; chmod 755 "$Q/run.bin"
printf '#!/bin/sh\ncd data\nexec ./run.bin "$@"\n' > "$Q/run.sh"; chmod 755 "$Q/run.sh"
printf '[Desktop Entry]\nName=R2\nExec=run.sh\n' > "$Q/default.all.desktop"
sq "$W/r2.opk" "$Q"
r=$("$T" compat --device retrofw "$W/r2.opk"); has "script followed" "needs MIPS32 release 2" "$r"
r=$("$T" compat --device gcw0 "$W/r2.opk"); ok "r2 on gcw0" 0 $?
mkdir -p "$W/config/opkview/devices"
printf '[Device]\nName=Mine\nPlatforms=retrofw;\nISA=32\nRelease=2\nLibraries=libSDL-1.2.so.0;libstrange.so.3\n' > "$W/config/opkview/devices/mine.ini"
has "own device" Mine "$("$T" devices)"
"$T" compat --device mine "$G" >/dev/null; ok "own device libraries" 0 $?

# --- mistakes ---
Q="$W/bad"; mkdir "$Q"
printf '[Desktop Entry]\nExec=\nIcon=foo.png\n' > "$Q/default.gcw0.desktop"
printf 'Name=x\nExec=nothere\nMimeType=a/b\n' > "$Q/plain.desktop"
printf '#!/bin/sh\r\necho\r\n' > "$Q/crlf.sh"
printf '[Desktop Entry]\nName=C\nExec=./crlf.sh\nIcon=foo\nX-OD-Manual=no\n' > "$Q/c.gcw0.desktop"
: > "$Q/foo.png"; ln -s /etc/passwd "$Q/abs"; ln -s nowhere "$Q/dangling"
sq "$W/bad.opk" "$Q"
r=$("$T" check "$W/bad.opk"); ok "check fails" 1 $?
for m in 'default.gcw0.desktop: Exec is missing' 'default.gcw0.desktop: Name is missing' 'without .png' \
	'plain.desktop: no platform' '[Desktop Entry] line is missing' 'not marked as executable' \
	'Windows line endings' 'not a PNG' 'manual no is not' 'abs points outside' 'dangling is broken'; do has mistakes "$m" "$r"; done
"$T" info "$W/bad.opk" >/dev/null; ok "empty Exec loads" 0 $?

# --- comparing and changing ---
r=$("$T" diff "$G" "$W/lzo.opk"); ok "same contents" 0 $?
"$T" set "$G" -o "$W/new.opk" 'Name=New Name' Version=2 MimeType=; ok set 0 $?
r=$("$T" diff "$G" "$W/new.opk"); ok "diff found" 1 $?
has renamed 'Name: Test "Game" \ x -> New Name' "$r"; has "only one change" '0 added, 0 removed, 1 changed' "$r"
r=$("$T" cat "$W/new.opk" default.retrofw.desktop)
has "keeps comments" '# comment' "$r"; has "keeps bad lines" 'broken line' "$r"; has "other group kept" 'Name=Wrong' "$r"; hasnt removed MimeType "$r"
ok "added inside group" 1 "$(printf %s "$r" | sed '/^\[Other\]/,$d' | grep -c '^Version=2$')"
cp "$G" "$W/inplace.opk"; printf hi > "$W/hi"
"$T" put "$W/inplace.opk" data/new.txt="$W/hi" data/empty=; ok put 0 $?
r=$("$T" diff "$G" "$W/inplace.opk"); has "put result" '1 added, 1 removed, 0 changed' "$r"
cp "$G" "$W/keep.opk"; "$T" put "$W/keep.opk" nodir/x="$W/hi" 2>/dev/null; ok "bad path" 2 $?
"$T" put "$W/keep.opk" ../evil="$W/hi" 2>/dev/null; ok "path above the root" 2 $?
cmp -s "$G" "$W/keep.opk"; ok "failed change leaves the file" 0 $?
ok "no temporary files" 0 "$(ls "$W" | grep -c 'opk\.')"
"$T" pack "$P" "$W/packed.opk"; ok pack 0 $?; "$T" diff "$G" "$W/packed.opk" >/dev/null; ok "pack contents" 0 $?

# --- our own writer, read by other programs ---
Q="$W/many"; mkdir -p "$Q/dir with ąę" "$Q/ro" "$Q/none"; chmod 555 "$Q/ro"
i=0; while [ $i -lt 700 ]; do echo "file $i" > "$Q/dir with ąę/$(printf 'a_rather_long_name_for_a_file_%04d.txt' $i)"; i=$((i+1)); done
i=0; while [ $i -lt 4200 ]; do : > "$Q/none/empty_file_number_$i"; i=$((i+1)); done
head -c 131072 /dev/urandom > "$Q/exact"; head -c 131073 "$P/data/sub/big.bin" > "$Q/oneover"; head -c 131071 /dev/zero > "$Q/zeros"
chmod 700 "$Q/exact"; ln -s ../nowhere "$Q/dangling"; truncate -s 5000000 "$Q/sparse"; printf x >> "$Q/sparse"
for c in gzip lzo xz lz4 zstd; do
	"$T" pack --comp $c "$Q" "$W/w-$c.opk"; ok "write $c" 0 $?
	r=$(unsquashfs -q -n -d "$W/u-$c" "$W/w-$c.opk" 2>&1 >/dev/null); ok "unsquashfs $c" "" "$r"
	r=$(diff -r --no-dereference "$Q" "$W/u-$c" 2>&1); ok "unsquashfs contents $c" "" "$r"
	(cd "$Q" && find . -printf '%P %m %l %s %Ts\n' | sed 's/ 4096 \| [0-9]* \([0-9]*\)$/ \1/' | sort) > "$W/l1"
	(cd "$W/u-$c" && find . -printf '%P %m %l %s %Ts\n' | sed 's/ 4096 \| [0-9]* \([0-9]*\)$/ \1/' | sort) > "$W/l2"
	cmp -s "$W/l1" "$W/l2"; ok "modes and times $c" 0 $?
	r=$(unsquashfs -s "$W/w-$c.opk" | grep -c "^Compression $c"); ok "header $c" 1 "$r"
	"$T" set "$W/$c.opk" -o "$W/s-$c.opk" Version=3; ok "repack $c" 0 $?
	has "repack keeps $c" "$c, 128" "$("$T" info "$W/s-$c.opk")"
done
sq "$W/ref.opk" "$Q"
r=$(( $(stat -c %s "$W/w-gzip.opk") * 100 / $(stat -c %s "$W/ref.opk") )); [ $r -lt 105 ]; ok "size close to mksquashfs ($r%)" 0 $?
mkdir "$W/nil"; "$T" pack "$W/nil" "$W/nil.opk"; ok "empty package" 0 $?; ok "empty listing" "" "$("$T" list "$W/nil.opk")"
"$T" pack "$P" "$P/inside.opk" 2>/dev/null; ok "not into itself" 2 $?

# --- folders ---
mkdir -p "$W/lib/deep"; cp "$G" "$W/lib/a.opk"; cp "$G" "$W/lib/deep/b.OPK"; cp "$W/lzo.opk" "$W/lib/c.opk"; cp "$W/r2.opk" "$W/lib"; echo no > "$W/lib/broken.opk"
r=$("$T" scan "$W/lib"); ok scan 0 $?; has "broken listed" 'Not an OPK' "$r"
ok "identical files" 2 "$(printf '%s\n' "$r" | grep -c 'identical file')"; ok "same app" 1 "$(printf '%s\n' "$r" | grep -c 'same application')"
ok search 1 "$("$T" scan --find 'r2 ALL' "$W/lib" | grep -c '\[')"

# --- hostile and damaged packages ---
Q="$W/evil"; mkdir "$Q"; echo owned > "$Q/aaXevil"
sq "$W/evil.opk" "$Q" -noI -noD -noF
LC_ALL=C sed 's|aaXevil|../evil|' "$W/evil.opk" > "$W/evil2.opk"
mkdir "$W/out"; r=$("$T" extract "$W/evil2.opk" "$W/out/in" 2>&1); ok "path traversal refused" 2 $?; has traversal forbidden "$r"
[ -e "$W/out/evil" ]; ok "nothing written outside" 1 $?
Q="$W/links"; mkdir -p "$Q/d" "$W/target"; echo x > "$Q/d/file"; sq "$W/links.opk" "$Q"
mkdir "$W/dest"; ln -s "$W/target" "$W/dest/d"
"$T" extract -f "$W/links.opk" "$W/dest" 2>/dev/null; ok "existing link not followed" 2 $?
ok "link target untouched" "" "$(ls "$W/target")"
head -c 3000 "$G" > "$W/cut.opk"; "$T" info "$W/cut.opk" >/dev/null 2>&1; ok truncated 2 $?
"$T" info "$W/nothing.opk" 2>/dev/null; ok "missing file" 2 $?
"$T" info "$W" 2>/dev/null; ok "a folder" 2 $?

# --- thumbnails ---
if [ -n "$THUMB" ]; then
	"$THUMB" 128 "$W/evil.opk" "$W/t.png"; ok "thumbnail without an icon" 1 $?
	"$THUMB" 128 "$G" "$W/t.png"; ok "thumbnail of a damaged icon" 1 $?
	[ -e "$W/t.png" ]; ok "no output on failure" 1 $?
	# a valid 1x1 PNG
	printf 'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==' | base64 -d > "$W/icon.png"
	"$T" put "$G" -o "$W/icon.opk" icon.png="$W/icon.png"
	"$THUMB" 64 "$W/icon.opk" "$W/t.png"; ok thumbnail 0 $?
	ok "thumbnail size" 0000004000000040 "$(od -An -tx1 -j16 -N8 "$W/t.png" | tr -d ' ')"
fi

echo "$n checks, $fails failed"
[ $fails = 0 ]
