#!/usr/bin/env bash
# Downloads KDE's binary-cache manifest for the pinned Craft revision.
#
#   cache-manifest.sh <output file>
#
# The cache directory name carries Craft's CacheVersion, which changes with
# KDE's release train, so it is read from the pinned revision's own settings
# instead of being written down here.
set -euo pipefail

out=$1
repo=$(cd "$(dirname "$0")/.." && pwd)
rev=$(<"$repo/craft/craft-revision.txt")

version=$(curl -fsSL "https://invent.kde.org/packaging/craft/-/raw/$rev/etc/CraftCoreSettings.ini" |
  awk -F' *= *' '$1 == "CacheVersion" { print $2; exit }')
if [[ ! $version =~ ^[0-9]+\.[0-9]+$ ]]; then
  echo "cannot read CacheVersion from Craft $rev (got '$version')" >&2
  exit 1
fi

curl -fsSL "https://files.kde.org/craft/Qt6/$version/macos/clang/arm64/RelWithDebInfo/manifest.json" -o "$out"
