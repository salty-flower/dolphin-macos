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
#   - SOURCES.txt: every package of the installed closure, its version and the blueprint
#     revision that names its upstream source. Packages taken from KDE's binary
#     cache are not downloaded here; NOTICE carries the written offer for them.
set -euo pipefail

craft_root=$1 payload=$2 out=$3
repo=$(cd "$(dirname "$0")/.." && pwd)
manifest=$payload/manifest.json
name=Dolphin-sources
work=$(mktemp -d)/$name
mkdir -p "$work/downloads" "$out"

# Downloaded source archives; skip Craft's own tool downloads.
if [[ -d $craft_root/download/archives ]]; then
  find "$craft_root/download/archives" -type f \
    \( -name '*.tar.*' -o -name '*.tgz' -o -name '*.zip' \) -exec cp {} "$work/downloads/" \;
fi

cp -R "$repo/patches" "$repo/plugins" "$repo/tools" "$work/"
mkdir -p "$work/.github"
cp -R "$repo/.github/workflows" "$work/.github/"
mkdir -p "$work/blueprints"
cp -R "$repo/craft" "$work/blueprints/"
cp "$repo/NOTICE" "$repo/LICENSE" "$work/"
cp -R "$repo/LICENSES" "$work/"

{
  echo "Blueprint repository: https://invent.kde.org/packaging/craft-blueprints-kde.git @ $(jq -r .blueprintSha "$manifest")"
  echo "Craft: https://invent.kde.org/packaging/craft.git @ $(jq -r .craftRevision "$manifest")"
  echo "This repository: commit $(jq -r .repoCommit "$manifest")"
  echo
  echo "Packages installed in the Craft prefix the bundle was assembled from (name = version)."
  echo "The bundle ships a subset of these; Craft's blacklist decides which."
  python3 - "$payload/shelve.ini" <<'PY'
import configparser, sys
cp = configparser.ConfigParser()
cp.read(sys.argv[1])
for section in cp.sections():
    if section in ("General",) or section.startswith(("core/", "craft/")):
        continue
    print(f"  {section} = {cp[section].get('version', '?')}")
PY
} >"$work/SOURCES.txt"

/usr/bin/tar -C "$(dirname "$work")" -cJf "$out/$name.tar.xz" "$name"
size=$(stat -f %z "$out/$name.tar.xz")
echo "source bundle: $size bytes"
# One release asset may not exceed 2 GiB.
if ((size >= 2147483648)); then
  echo "source bundle exceeds the release asset limit" >&2
  exit 1
fi
(cd "$out" && shasum -a 256 "$name.tar.xz" >"$name.tar.xz.sha256")
