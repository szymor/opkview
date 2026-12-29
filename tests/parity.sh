#!/bin/sh
# Usage: cd SAMPLES; parity.sh OPKTOOL. Compares the output of OPKTOOL with the files
# that samples.sh made, then tries everything that writes. For running a Windows build in
# Wine, OPKTOOL may be several words. SKIP="lzo lz4" is for builds without those.
write=; [ "$1" = --write ] && { write=1; shift; }
T=$1; fails=0; n=0
export LC_ALL=C.UTF-8
t() { $T "$@"; }
ok() { n=$((n+1)); [ "$2" = "$3" ] || { fails=$((fails+1)); echo "FAIL $1: expected [$2], got [$3]"; }; }

# every line: NAME ARGUMENTS
while read -r name args; do
	for c in $SKIP; do case $args in *$c.opk*) continue 2;; esac; done
	case $args in *.opk*) for f in $args; do case $f in *.opk) [ -f "$f" ] || continue 2;; esac; done;; esac
	t $args > out.tmp 2>/dev/null </dev/null; echo "exit $?" >> out.tmp
	if [ -n "$write" ]; then mv out.tmp "$name.expected"; continue; fi
	n=$((n+1))
	cmp -s out.tmp "$name.expected" || { fails=$((fails+1)); echo "FAIL $name:"; diff "$name.expected" out.tmp | head -10; }
done <<L
info-gzip info gzip.opk
info-lzo info lzo.opk
info-xz info xz.opk
info-lz4 info lz4.opk
info-zstd info zstd.opk
json info --json gzip.opk newer.opk case.opk
list list gzip.opk
cat cat gzip.opk manual.txt
cat-lzo cat lzo.opk data/sub/numbers.bin
cat-xz cat xz.opk data/sub/numbers.bin
cat-lz4 cat lz4.opk data/sub/numbers.bin
cat-zstd cat zstd.opk data/sub/numbers.bin
cat-link cat gzip.opk data/sub/link
cat-none cat gzip.opk nothing
check check gzip.opk newer.opk
compat compat gzip.opk
compat-one compat --device rs90 gzip.opk
devices devices
diff diff gzip.opk newer.opk
diff-same diff gzip.opk zstd.opk
cut info cut.opk
text info text.opk
none info none.opk
misuse nonsense
L
rm -f out.tmp
[ -n "$write" ] && exit 0

rm -rf work; mkdir work
for c in gzip lzo xz lz4 zstd; do
	[ -f $c.opk ] || continue; case " $SKIP " in *" $c "*) continue;; esac
	mkdir work/$c
	t extract $c.opk work/$c; ok "extract $c" 0 $?
	t cat gzip.opk data/sub/numbers.bin | cmp - work/$c/data/sub/numbers.bin; ok "contents $c" 0 $?
	cmp work/$c/data/sub/numbers.bin work/$c/data/sub/link; ok "link $c" 0 $?
	ok "hole $c" 300000 "$(($(wc -c < work/$c/data/hole.bin)))"
	[ -f "work/$c/data/zażółć ☃.txt" ]; ok "unicode name $c" 0 $?
	t pack --comp $c work/$c work/$c.opk; ok "pack $c" 0 $?
	t diff $c.opk work/$c.opk > work/diff 2>&1
	ok "pack $c keeps the files" "" "$(grep -E '^ *[-+~] ' work/diff | grep -v link)"
	cp $c.opk work/set.opk
	t set work/set.opk "Name=Nowe Zażółć"; ok "set $c" 0 $?
	r=$(t info work/set.opk | grep Name); ok "set $c name" "  Name         Nowe Zażółć" "$r"
done
ok time 1614834367 "$(stat -c %Y work/gzip/manual.txt)"
t extract gzip.opk work/gzip 2>/dev/null; ok "no silent overwrite" 2 $?
t extract -f gzip.opk work/gzip; ok overwrite 0 $?
cp gzip.opk work/put.opk; echo hello > work/new.txt
t put work/put.opk data/new.txt=work/new.txt icon.png=; ok put 0 $?
ok "put contents" hello "$(t cat work/put.opk data/new.txt)"
t cat work/put.opk icon.png >/dev/null 2>&1; ok "put deletes" 2 $?
t put work/put.opk ../evil=work/new.txt 2>/dev/null; ok "put outside" 2 $?
# modes are kept, and made up for new programs
ok "mode kept" "$(t list gzip.opk | grep -c rwxr-xr-x)" "$(t list work/put.opk | grep -c rwxr-xr-x)"
for p in case name device; do
	mkdir work/$p; r=$(t extract $p.opk work/$p 2>&1); rc=$?
	[ -n "$WINDOWS" ] && ok "refuse $p" 2 $rc
done
[ -e evil ] || [ -e work/evil ]; ok "nothing outside" 1 $?
ok "no temporary files" "" "$(find . -name '*.tmp')"
r=$(t scan work | grep -c "Nowe\|Test"); [ "$r" -gt 4 ]; ok "scan finds packages" 0 $?
rm -rf work
echo "$n checks, $fails failed"; [ $fails = 0 ]
