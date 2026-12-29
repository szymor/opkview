#!/bin/sh
# package.sh BUILD_DIR NUMBER: makes dist/opkview-VERSION-NUMBER-linux-ARCH.tar.gz
set -eu
build=$1
version=$("$build/src/opktool" --version | cut -d' ' -f2)
name=opkview-$version-$2-linux-$(uname -m)

rm -rf dist
mkdir dist
DESTDIR="$PWD/dist/root" meson install -C "$build" --strip --no-rebuild
mv dist/root/usr/local "dist/$name"
rm -r dist/root
doc=dist/$name/share/doc/opkview
mkdir -p "$doc"
cp README.md COPYING "$doc"
cp subprojects/squashfuse/LICENSE "$doc/LICENSE.squashfuse"
tar -C dist --owner=0 --group=0 --sort=name -czf "dist/$name.tar.gz" "$name"
rm -r "dist/$name"
(cd dist && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
ls -l dist
