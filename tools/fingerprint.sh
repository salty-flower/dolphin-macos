#!/usr/bin/env bash
# Prints one digest over everything that decides what a Dolphin build contains.
#
#   fingerprint.sh <blueprint clone> <blueprint sha> <closure file> <cache manifest> <this repo>
#
# Inputs hashed, one line each:
#   - the pinned Craft revision;
#   - the tree hash of this repo's craft/, patches/, plugins/ and tools/;
#   - for each package in the closure: the tree hash of its blueprint directory
#     (including `_mac`-style override directories), the hash of every ancestor
#     info.ini and version.ini, and its entry in KDE's binary cache manifest.
# A package with no blueprint directory or no cache entry gets a MISSING
# sentinel, so a package that vanishes changes the digest as well.
# The poll job and the build job both call this script, so they cannot disagree.
set -euo pipefail

blueprints=$1 sha=$2 closure=$3 manifest=$4 own=$5

{
  echo "craft $(<"$own/craft/craft-revision.txt")"
  for dir in craft patches plugins tools; do
    echo "own:$dir $(git -C "$own" rev-parse "HEAD:$dir")"
  done

  while IFS= read -r pkg; do
    [[ -z $pkg ]] && continue
    parent=${pkg%/*}
    base=${pkg##*/}

    candidates=("$parent/$base")
    while IFS= read -r sibling; do
      [[ ${sibling##*/} == _* ]] && candidates+=("$sibling/$base")
    done < <(git -C "$blueprints" ls-tree -d --name-only "$sha" "$parent/" 2>/dev/null)

    found=0
    for candidate in "${candidates[@]}"; do
      if tree=$(git -C "$blueprints" rev-parse --verify -q "$sha:$candidate"); then
        echo "tree:$candidate $tree"
        found=1
      fi
    done
    [[ $found -eq 1 ]] || echo "tree:$pkg:MISSING"

    # info.ini and version.ini of every ancestor directory re-parent or re-version
    # children; the Dolphin override reads kde/version.ini directly.
    ancestor=$parent
    while [[ $ancestor != . ]]; do
      for file in info.ini version.ini; do
        if blob=$(git -C "$blueprints" rev-parse --verify -q "$sha:$ancestor/$file"); then
          echo "$file:$ancestor $blob"
        fi
      done
      [[ $ancestor == */* ]] && ancestor=${ancestor%/*} || ancestor=.
    done
  done <"$closure"

  # One jq run for every package: a run per package costs a minute on the full manifest.
  jq -r --rawfile closure "$closure" '
    (.packages["macos-clang-arm64"] // []) as $entries
    | ($closure | split("\n") | map(select(length > 0)))[] as $pkg
    | ($entries | map(select(.name == $pkg)) | first) as $entry
    | if $entry == null then "cache:\($pkg):MISSING"
      else "cache:\($pkg) " + ($entry.build | map(.files.Binary.checksum) | join(","))
      end' "$manifest"
} | LC_ALL=C sort | shasum -a 256 | cut -d' ' -f1
