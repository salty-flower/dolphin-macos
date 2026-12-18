# AI Agent Instructions

Builds KDE Dolphin for macOS arm64 with Craft in CI and publishes a release.
Entry point: `.github/workflows/release.yml`; the layout is in [README](./README.md), licences in [NOTICE](./NOTICE).

## Contracts other repos depend on

These cross the repo boundary, so a change here breaks a consumer that this repo cannot see.

- The release assets are named `Dolphin-macos-arm64.tar.xz` and `Dolphin-sources.tar.xz`, and tags start with `v`, because machine-state derives the download URL from the tag alone (nvfetcher `$ver`).
- `Contents/Frameworks` of the bundle holds code only, because a loose file there is signed through extended attributes and machine-state's installer copies without them, which then fails `codesign --verify`.
  `tools/check-bundle.nu` enforces it; keep it enforcing.
- FFmpeg never ships, because KDE's cached build is `--enable-nonfree`; video thumbnails come from Quick Look.
  `check-bundle.nu` fails on FFmpeg libraries.
- The bundle must run with the Craft prefix unreadable; `check-bundle.nu` blocks it and starts the tools.

## Rules for changes

- `patches/` and `LICENSES/` are byte-exact: whitespace in a patch's context lines is significant, so the whitespace hooks exclude them and nothing should reformat them.
- The fingerprint hashes `craft/`, `patches/`, `plugins/` and `tools/`, so any change there triggers a rebuild; that is intended, but batch such changes.
- Only `publish` and `keepalive` hold a write token, because the other jobs run third-party build code; keep new jobs read-only and pin actions to commit SHAs.
- Run `prek run --all-files` before committing; CI runs the same checks.
- Do not push or create releases without the owner's say-so.
