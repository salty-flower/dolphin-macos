# dolphin-macos

[KDE Dolphin](https://apps.kde.org/dolphin/) for Apple silicon, built from KDE's Craft dependency closure and published as a release.

## Pipeline

A daily workflow decides whether a build is needed; a build is a Craft run on a macOS runner.

| Stage | What it does |
| --- | --- |
| **poll** | Compares the last release's fingerprint with a fresh one; no change → stop in seconds |
| **build** | Installs KDE's cached dependencies, rebuilds `qtbase` with the patch queue, packages Dolphin, post-processes and checks the bundle |
| **publish** | Release with the app archive, `Dolphin-sources.tar.xz`, `SOURCES.txt`, checksums and `manifest.json` |
| **keepalive** | Monthly empty commit; GitHub disables schedules of a repo idle for 60 days |

- **Fingerprint** = Craft revision + blueprint trees of the closure + KDE cache manifest entries + this repo's own trees.
- Only `qtbase` and the pieces in this repo compile; the rest of the closure comes from KDE's cache.

## What differs from KDE's build

| Change | Why |
| --- | --- |
| `qtbase` + six patches ([`patches/qtbase`](patches/qtbase)) | Qt 6.12.1's macOS accessibility bridge raises `NSRangeException` when a file view changes selection while an assistive client (voice input, Karabiner, a screen reader) is attached; the fixes are on Qt's 6.12 branch but in no release |
| Quick Look thumbnails ([`plugins/quicklook-thumbnailer`](plugins/quicklook-thumbnailer)) | Video, PDF and Office previews; FFmpeg is not shipped ([NOTICE](NOTICE)) |
| Remove Quarantine action ([`plugins/quarantine-action`](plugins/quarantine-action)) | Context-menu action to clear `com.apple.quarantine` on downloaded files, folders and `.app` bundles without following symlinks |
| Relocatable, no D-Bus | Trash, KIO workers and the MIME database work from inside `Dolphin.app` |
| Slimmed | CLI tools, development files and Qt helpers are dropped |

The patches touch only `.mm` and `.cpp` files, so KDE's cached packages stay link-compatible.

## Using a release

1. Download `Dolphin-macos-arm64.tar.xz` and its `.sha256`; check with `shasum -a 256 -c`.
2. Unpack; the bundle is ad-hoc signed.
3. Clear the quarantine flag (`xattr -dr com.apple.quarantine Dolphin.app`) or sign the copy locally.

## Layout

| Path | Purpose |
| --- | --- |
| `craft/craft-revision.txt` | Craft revision every build uses |
| `craft/blueprints/dolphin-macos-overrides` | Dolphin and plugin blueprints overriding upstream |
| `patches/qtbase` | Patch queue applied before `qtbase` compiles |
| `plugins/quicklook-thumbnailer` | KIO thumbnail plugin and its probes |
| `plugins/quarantine-action` | KIO context-menu plugin for removing `com.apple.quarantine` and its probe |
| `tools/poll.sh`, `tools/fingerprint.sh` | Build-or-not decision |
| `tools/build.sh` | Build, package, post-process, check |
| `tools/postprocess-bundle.nu`, `tools/check-bundle.nu` | Bundle identity, MIME database, signing; relocation check |
| `tools/source-refs.py` | `SOURCES.txt`: source archive and checksum of each shipped package |
| `tools/source-archives.py` | Per-package licence texts for the bundle; verified source archives for `tools/source-included.txt` |
| `tools/source-bundle.sh` | Archive of our own source: patches, plugin, overrides, scripts |
| `.github/workflows/` | `release.yml` pipeline, `lint.yml` checks |

## Development

Checks run with [prek](https://github.com/j178/prek): `prek run --all-files`.
They cover whitespace, YAML, `actionlint`, `shellcheck` and `shfmt`.
`patches/` and `LICENSES/` are excluded because their bytes are significant.

Licences: [NOTICE](NOTICE).
