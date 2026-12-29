#!/bin/sh
# publish.sh NUMBER COMMIT: publishes dist/ as release build-NUMBER, then removes
# lower-numbered build-* releases. Releases with any other tag are never touched.
set -eu
number=$1
commit=$2
tag=build-$number

# Running an old job again must not replace a newer release.
head=$(gh api "repos/$GH_REPO/commits/master" --jq .sha)
if [ "$head" != "$commit" ]; then
	echo "master has moved on to $head, leaving the release to its own run"
	exit 0
fi

# Left over if this very run is being repeated.
if gh release view "$tag" >/dev/null 2>&1; then
	gh release delete "$tag" --yes --cleanup-tag
fi

file=$(basename dist/*.tar.gz)
zip=$(basename dist/*.zip)
[ -f "dist/$file" ] && [ -f "dist/$zip" ]
cat > notes.md <<END
Built from $commit. All tests passed.

**Windows** (64-bit, 10 or newer): unpack \`$zip\` and start \`opkview.exe\`. Nothing to install.

**Linux** (64-bit, with GTK 3, Ubuntu 24.04 or newer or similar):

    sudo tar -xzf $file -C /usr/local --strip-components=1 --no-overwrite-dir
END
gh release create "$tag" dist/* --target "$commit" --latest \
	--title "Tiny OPK Viewer, build $number" --notes-file notes.md

tags=$(gh release list --limit 1000 --json tagName --jq '.[].tagName')
for old in $tags; do
	n=${old#build-}
	case $n in "$old" | "" | *[!0-9]*) continue ;; esac
	if [ "$n" -lt "$number" ]; then
		echo "removing $old"
		gh release delete "$old" --yes --cleanup-tag
	fi
done
