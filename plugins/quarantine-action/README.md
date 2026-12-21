# Remove Quarantine context-menu action for Dolphin on macOS

Downloaded files and apps on macOS carry Gatekeeper's `com.apple.quarantine` extended attribute.
This `KAbstractFileItemActionPlugin` adds a **Remove Quarantine** action to Dolphin's context menu so you can clear it without dropping to a terminal.

## Behavior

- **Visibility**: hidden when no selected item carries `com.apple.quarantine`.
  For directories and `.app` bundles whose outer attribute was already cleared, a bounded breadth-first probe (512 entries, 15 ms budget) checks children so inner quarantined payloads still surface the action.
  On very large bundles where quarantined descendants sit beyond that bound, clearing the outer attribute can hide the action even though inner files remain quarantined.
- **Plain files**: single top-level **Remove Quarantine** action that clears the attribute in one click.
- **Directories and `.app` bundles**: submenu with **Recursive (Bundle & Contents)** and **Selected Item(s) Only**.
- **Symlink and special-file safety**: every open, stat, and xattr call uses `O_SYMLINK | O_NONBLOCK` descriptors with `openat`, `fgetxattr`, and `fremovexattr`, so symlinks inside an untrusted directory or archive are never followed and named pipes (FIFOs) or other special files cannot hang Dolphin.
- **Selection identity**: each selected root's device, inode, file type, and birth time are verified before removing `com.apple.quarantine`; if an item is replaced while the context menu is open, removal fails closed and reports an error.
- **Feedback**: silent on success; shows an error dialog with per-path `strerror` details when removal fails (for example on read-only files).

## Build and check

```sh
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=<craft root> -DBUILD_PROBE=ON
cmake --build build
QT_PLUGIN_PATH=$PWD/build/bin build/bin/quarantine-action-probe \
    build/bin/kf6/kfileitemaction/quarantineitemaction.so
```

`quarantine-action-probe` loads the plugin through `KFileItemActions`, the same path Dolphin's context menu uses, and verifies visibility, flat vs submenu shape, shallow vs recursive removal, symlink escape prevention, and error reporting.
Set `QUARANTINE_ACTION_NONMODAL_ERRORS=1` to emit `KAbstractFileItemActionPlugin::error` instead of opening a modal dialog (used by the probe).
