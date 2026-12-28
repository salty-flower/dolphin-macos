#!/usr/bin/env bash
# Decides whether a new Dolphin release is needed.
#
#   poll.sh <scratch dir>
#
# Writes changed=true|false, blueprint_sha and reason to $GITHUB_OUTPUT (or
# stdout). It compares the fingerprint stored in the latest release's
# manifest.json with one recomputed from today's blueprints and cache manifest
# over the same package closure. No release yet, or an unreadable one, counts as
# changed.
set -euo pipefail

scratch=$1
repo=$(cd "$(dirname "$0")/.." && pwd)
out=${GITHUB_OUTPUT:-/dev/stdout}
mkdir -p "$scratch"

emit() { printf '%s\n' "changed=$1" "reason=$2" "blueprint_sha=${3:-}" >>"$out"; }

# KDE's official GitHub mirror avoids invent.kde.org's intermittent HTTP 403s
# on Azure-hosted GitHub Actions runners.
blueprint_url=https://github.com/KDE/craft-blueprints-kde.git
sha=$(git ls-remote "$blueprint_url" refs/heads/master | cut -f1)
if [[ ! $sha =~ ^[0-9a-f]{40}$ ]]; then
  echo "cannot resolve the blueprint branch (got '$sha')" >&2
  exit 1
fi

if [[ ${FORCE:-false} == true ]]; then
  emit true "forced by workflow_dispatch" "$sha"
  exit 0
fi

# gh exits non-zero both when there is no release and on a real failure.
if ! release_json=$(gh release view --json tagName,assets 2>"$scratch/gh.err"); then
  if grep -q 'release not found' "$scratch/gh.err"; then
    emit true "no release yet" "$sha"
    exit 0
  fi
  cat "$scratch/gh.err" >&2
  exit 1
fi

tag=$(jq -r .tagName <<<"$release_json")
if ! gh release download "$tag" --pattern manifest.json --dir "$scratch" --clobber 2>/dev/null; then
  emit true "latest release $tag has no manifest.json" "$sha"
  exit 0
fi
previous=$(jq -r .fingerprint "$scratch/manifest.json")
jq -r '.closure[]' "$scratch/manifest.json" >"$scratch/closure.txt"

git init -q "$scratch/blueprints"
git -C "$scratch/blueprints" fetch -q --depth 1 --filter=blob:none "$blueprint_url" "$sha"

"$repo/tools/cache-manifest.sh" "$scratch/cache-manifest.json"

current=$("$repo/tools/fingerprint.sh" "$scratch/blueprints" "$sha" "$scratch/closure.txt" "$scratch/cache-manifest.json" "$repo")

if [[ $current == "$previous" ]]; then
  emit false "fingerprint unchanged since $tag" "$sha"
else
  emit true "fingerprint changed since $tag" "$sha"
fi
