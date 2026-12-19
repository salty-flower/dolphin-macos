#!/usr/bin/env bash
# Collects the corresponding source for a release.
#
#   source-bundle.sh <craft root> <release payload dir> <output dir>
#
# Produces Dolphin-sources.tar.xz with:
#   - the source tarballs Craft downloaded for packages built on this runner
#     (qtbase, Dolphin and anything the cache lacked);
#   - this repo's patch queue, plugin source and blueprint overrides;
#   - the build scripts and workflows that produced the release;
#   - the pinned source archives of packages without a third-party-server option
#     (tools/source-included.txt);
#   - SOURCES.txt: every shipped upstream package with its source archive and checksum
#     (tools/source-refs.py). Upstream sources are not copied; GPL-3.0 section 6(d)
#     lets the binary point to the server that already holds them.
set -euo pipefail

craft_root=$1 payload=$2 out=$3
repo=$(cd "$(dirname "$0")/.." && pwd)
name=Dolphin-sources
work=$(mktemp -d)/$name
mkdir -p "$work/downloads" "$out"

# Downloaded source archives of the packages built on this runner.
# core/ and dev-utils/ are Craft's own prebuilt tools, not part of the release.
# Files from different packages share one directory, so a name clash must fail, not overwrite.
archives=$craft_root/download/archives
if [[ -d $archives ]]; then
  while IFS= read -r -d '' archive; do
    if [[ -e $work/downloads/$(basename "$archive") ]]; then
      echo "source bundle: two downloaded archives are named $(basename "$archive")" >&2
      exit 1
    fi
    cp "$archive" "$work/downloads/"
  done < <(find "$archives" \( -path "$archives/core" -o -path "$archives/dev-utils" \) -prune -o \
    -type f \( -name '*.tar.*' -o -name '*.tgz' -o -name '*.zip' \) -print0)
fi

cp -R "$repo/patches" "$repo/plugins" "$repo/tools" "$work/"
mkdir -p "$work/.github"
cp -R "$repo/.github/workflows" "$work/.github/"
mkdir -p "$work/blueprints"
cp -R "$repo/craft" "$work/blueprints/"
cp "$repo/NOTICE" "$repo/LICENSE" "$work/"
cp -R "$repo/LICENSES" "$work/"

cp "$payload/SOURCES.txt" "$work/SOURCES.txt"

# GPL-2.0-only and LGPL-2.1-only components have no third-party-server option,
# so their verified source archives go in.
python3 -I "$repo/tools/source-archives.py" fetch "$payload/SOURCES.txt" "$repo/tools/source-included.txt" "$work/downloads"

/usr/bin/tar -C "$(dirname "$work")" -cJf "$out/$name.tar.xz" "$name"
size=$(stat -f %z "$out/$name.tar.xz")
echo "source bundle: $size bytes"
# One release asset may not exceed 2 GiB.
if ((size >= 2147483648)); then
  echo "source bundle exceeds the release asset limit" >&2
  exit 1
fi
(cd "$out" && shasum -a 256 "$name.tar.xz" >"$name.tar.xz.sha256")
