#!/bin/sh
# package-windows.sh BUILD_DIR NUMBER: makes dist/opkview-VERSION-NUMBER-windows-x86_64.zip
# For a cross build, set STRIP, OBJDUMP and MINGW_PREFIX.
set -eu
build=$1
version=$(sed -n "s/^project('opkview'.* version: '\([^']*\)'.*/\1/p" meson.build)
name=opkview-$version-$2-windows-x86_64

rm -rf dist
mkdir -p "dist/$name/licenses"
for exe in opkview opktool; do
	"${STRIP:-strip}" -o "dist/$name/$exe.exe" "$build/src/$exe.exe"
	# the program must not need any DLL that Windows does not have
	other=$("${OBJDUMP:-objdump}" -p "dist/$name/$exe.exe" | sed -n 's/.*DLL Name: //p' |
		grep -viE '^(api-ms-win-crt-.*|(kernel|user|gdi|shell|ole|comctl|msimg)32|windowscodecs)\.dll$' || true)
	[ -z "$other" ] || { echo "$exe.exe needs $other"; exit 1; }
done
cp README.md COPYING "dist/$name"
cp subprojects/squashfuse/LICENSE "dist/$name/licenses/squashfuse.txt"
# these are linked into the programs
for lib in zlib lzo2 xz lz4 zstd; do
	if [ -d "$MINGW_PREFIX/share/licenses/$lib" ]; then
		cp -r "$MINGW_PREFIX/share/licenses/$lib" "dist/$name/licenses/$lib"
	else
		echo "no licence text for $lib"
	fi
done
(cd dist && zip -qr "$name.zip" "$name" && rm -r "$name" && sha256sum "$name.zip" > "$name.zip.sha256")
ls -l dist
