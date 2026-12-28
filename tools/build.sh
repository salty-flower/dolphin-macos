#!/usr/bin/env bash
# Builds Dolphin.app with Craft on a macOS runner.
#
#   build.sh <work dir> <blueprint sha> <output dir>
#
# Steps, in the order the patched Qt needs them:
#   1. bootstrap Craft at the pinned revision and pin the blueprint repository;
#   2. install KDE's prebuilt Qt dependencies;
#   3. rebuild qtbase from source with the macOS accessibility patches;
#   4. build and package Dolphin, post-process it, check it;
#   5. write the closure list and fingerprint next to the archive.
set -euo pipefail

# GitHub's macOS image exports the Android SDK and NDK. CraftBootstrap.py takes
# that as "build for Android" and then picks the android-clang-arm64 cache and
# a different Qt, so none of them may reach Craft.
unset ANDROID_SDK_ROOT ANDROID_NDK ANDROID_NDK_ROOT ANDROID_NDK_HOME ANDROID_NDK_LATEST_HOME ANDROID_HOME

work=$1 blueprint_sha=$2 out=$3
repo=$(cd "$(dirname "$0")/.." && pwd)
craft_root=$work/craft
craft_rev=$(<"$repo/craft/craft-revision.txt")

mkdir -p "$work" "$out"

# 1. Craft and blueprints.
# The bootstrap script and the Craft sources both come from the pinned
# revision: --branch master would run today's master before any checkout.
if [[ ! -d $craft_root/craft ]]; then
  craft_src=$work/craft-src
  rm -rf "$craft_src"
  git init -q "$craft_src"
  git -C "$craft_src" fetch -q --depth 1 https://github.com/KDE/craft.git "$craft_rev"
  git -C "$craft_src" checkout -q --detach FETCH_HEAD
  python3 "$craft_src/setup/CraftBootstrap.py" --prefix "$craft_root" \
    --localDev "$craft_src" --use-defaults
fi
echo "$craft_rev" >"$work/craft-revision.used"

blueprints=$craft_root/etc/blueprints/locations/craft-blueprints-kde
git -C "$blueprints" fetch --quiet https://github.com/KDE/craft-blueprints-kde.git "$blueprint_sha"
git -C "$blueprints" checkout --quiet --detach "$blueprint_sha"
if [[ $(git -C "$blueprints" rev-parse HEAD) != "$blueprint_sha" ]]; then
  echo "blueprints are not at the requested revision" >&2
  exit 1
fi

python3 - "$craft_root/etc/CraftSettings.ini" "$repo/craft/blueprints" <<'PY'
import re, sys
path, locations = sys.argv[1], sys.argv[2]
text = open(path).read()

def set_key(text, section, key, value):
    """Sets `key` inside `[section]`, appending it when the section lacks it."""
    block = re.search(rf"(?ms)^\[{re.escape(section)}\]\s*$(.*?)(?=^\[|\Z)", text)
    if block is None:
        raise SystemExit(f"CraftSettings.ini has no [{section}]")
    body = block.group(1)
    line = rf"(?m)^{re.escape(key)}\s*=.*$"
    if re.search(line, body):
        body = re.sub(line, f"{key} = {value}", body)
    else:
        body = f"\n{key} = {value}" + body
    return text[:block.start(1)] + body + text[block.end(1):]

text = set_key(text, "BlueprintVersions", "EnableDailyUpdates", "False")
text = set_key(text, "Blueprints", "Locations", locations)
# CI mode: no interactive prompts; free the build tree after each package so the
# runner's disk lasts; skip the debug-symbol archives nobody installs.
text = set_key(text, "ContinuousIntegration", "Enabled", "True")
text = set_key(text, "ContinuousIntegration", "ClearBuildFolder", "True")
text = set_key(text, "Packager", "PackageDebugSymbols", "False")
open(path, "w").write(text)
PY

# craftenv.sh reads unset variables (PS1, CRAFT_PYTHON_BIN), so it cannot be
# sourced under `set -u`. It defines a `craft` shell function; run it in a
# subshell so the environment it exports does not leak into this script.
run_craft() {
  (
    export PATH=/usr/bin:/bin:$PATH
    export PS1=${PS1:-}
    set +u
    # shellcheck disable=SC1091
    source "$craft_root/craft/craftenv.sh"
    craft "$@"
  )
}

# 2. Prebuilt dependencies of Qt and Dolphin.
run_craft --install-deps libs/qt6/qtbase

# 3. qtbase from source with the patch queue.
run_craft --no-cache --fetch --unpack libs/qt6/qtbase
qt_src=$(run_craft -q --ci-mode --get "sourceDir()" libs/qt6/qtbase | tail -n 1)
if [[ ! -d $qt_src ]]; then
  echo "qtbase source directory not found: $qt_src" >&2
  exit 1
fi
for patch in "$repo"/patches/qtbase/*.patch; do
  patch -d "$qt_src" -p1 --forward --silent <"$patch" || {
    echo "patch does not apply: $patch" >&2
    exit 1
  }
done
run_craft --no-cache --options "libs/qt6/qtbase.buildTests=False" \
  --compile --install --qmerge libs/qt6/qtbase

# 4. Dolphin and everything it needs that the cache lacks.
run_craft --install-deps kde/applications/dolphin
run_craft --options "kde/applications/dolphin.buildTests=False" kde/applications/dolphin
run_craft --package kde/applications/dolphin

archive=$(find "$craft_root/tmp" -maxdepth 1 -name 'dolphin-*-macos-clang-arm64.tar.xz' | sort | tail -n 1)
if [[ -z $archive ]]; then
  echo "Craft produced no dolphin archive" >&2
  exit 1
fi

stage=$work/stage
rm -rf "$stage" && mkdir -p "$stage"
/usr/bin/tar -xJf "$archive" -C "$stage"
app=$(find "$stage" -maxdepth 2 -name '*.app' -print -quit)
if [[ -z $app ]]; then
  echo "archive holds no .app" >&2
  exit 1
fi
# A case-insensitive volume rejects a direct rename of dolphin.app to Dolphin.app.
if [[ $(basename "$app") != Dolphin.app ]]; then
  mv "$app" "$stage/tmp-rename.app" && mv "$stage/tmp-rename.app" "$stage/Dolphin.app"
  app=$stage/Dolphin.app
fi

# Licence texts travel with the binaries; they go in before the single signing.
mkdir -p "$app/Contents/Resources/licenses"
cp "$repo/NOTICE" "$repo/LICENSE" "$app/Contents/Resources/licenses/"
cp "$repo"/LICENSES/*.txt "$app/Contents/Resources/licenses/"
# Where each shipped package's source lives; fails when a bundle file has no owner.
python3 -I "$repo/tools/source-refs.py" --app "$app" --craft-root "$craft_root" --blueprints "$blueprints" \
  --blueprint-sha "$blueprint_sha" --craft-revision "$craft_rev" --repo-commit "$(git -C "$repo" rev-parse HEAD)" \
  >"$app/Contents/Resources/licenses/SOURCES.txt"
cp "$app/Contents/Resources/licenses/SOURCES.txt" "$out/SOURCES.txt"
# Binary redistribution also needs each package's own licence and notice files.
python3 -I "$repo/tools/source-archives.py" licenses "$out/SOURCES.txt" "$app/Contents/Resources/licenses/third-party"

nu "$repo/tools/postprocess-bundle.nu" "$app"
nu "$repo/tools/check-bundle.nu" "$app" "$craft_root"

# 5. Release payload.
version=$(jq -rn --arg a "$(basename "$archive")" '$a | capture("^dolphin-(?<v>[0-9.]+)-").v')
# A fixed name keeps the download URL derivable from the tag alone.
asset=Dolphin-macos-arm64.tar.xz
/usr/bin/tar -C "$stage" -cJf "$out/$asset" Dolphin.app
(cd "$out" && shasum -a 256 "$asset" >"$asset.sha256")

run_craft --shelve "$out/shelve.ini"
awk '/^\[/{ gsub(/[\[\]]/, ""); print }' "$out/shelve.ini" |
  grep -Ev '^(General|core/|craft/|dev-utils/|libs/dbus$|libs/ffmpeg$|kde/kdemultimedia/ffmpegthumbs$)' >"$out/closure.txt"
"$repo/tools/cache-manifest.sh" "$work/cache-manifest.json"
fingerprint=$("$repo/tools/fingerprint.sh" "$blueprints" "$blueprint_sha" "$out/closure.txt" "$work/cache-manifest.json" "$repo")

jq -n \
  --arg version "$version" --arg asset "$asset" \
  --arg fingerprint "$fingerprint" --arg blueprint "$blueprint_sha" \
  --arg craft "$craft_rev" --arg commit "$(git -C "$repo" rev-parse HEAD)" \
  --rawfile closure "$out/closure.txt" \
  '{version: $version, asset: $asset, fingerprint: $fingerprint, blueprintSha: $blueprint,
    craftRevision: $craft, repoCommit: $commit, closure: ($closure | split("\n") | map(select(length > 0)))}' \
  >"$out/manifest.json"
echo "built $asset, fingerprint $fingerprint"

cat >"$out/RELEASE-NOTES.md" <<NOTES
Dolphin $version for macOS (arm64), built from KDE Craft blueprints at \`${blueprint_sha:0:12}\`.

- Qt: \`qtbase\` rebuilt with the macOS accessibility patches in \`patches/qtbase\`.
- Thumbnails: Quick Look for video, PDF and Office files; FFmpeg is not included.
- Context menu: Remove Quarantine clears \`com.apple.quarantine\` on selected files, folders and \`.app\` bundles without following symlinks.
- Source: \`SOURCES.txt\` (also inside the app, \`Contents/Resources/licenses\`) names the upstream source archive and checksum of every shipped package; \`Dolphin-sources.tar.xz\` holds our patches, plugins, recipe overrides and build scripts, the archives of the packages built on the runner, and the archives of every package with no third-party-server option (the KDE packages, libgit2, cairo, taglib).
- Verify: \`shasum -a 256 -c $asset.sha256\`.
NOTES
