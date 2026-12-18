# Quick Look thumbnails for Dolphin on macOS

Dolphin on macOS has no thumbnail plugin for video, PDF or Office documents.
This plugin asks the system's own Quick Look generator (`QLThumbnailGenerator`) for the image,
so the bundle needs no third-party codec.
That matters for redistribution: KDE's prebuilt FFmpeg is configured with `--enable-nonfree`
and cannot be shipped, which is why this repository's releases carry no FFmpeg at all.

## What it covers

`quicklookthumbnail.json` lists the MIME types:
`video/*`, `application/pdf`, and the legacy and OOXML Office types.
Types that KDE already handles (images, ODF, audio, text) are left to their own plugins.
Only local files work, because Quick Look reads from disk; `sftp://` and other remote URLs fall back to the file icon.

## Build and check

```sh
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=<craft root> -DBUILD_PROBE=ON
cmake --build build
QT_PLUGIN_PATH=$PWD/build/bin build/bin/preview-probe.app/Contents/MacOS/preview-probe \
    sample.mp4 video/mp4 out.png
```

`preview-probe` goes through `KIO::PreviewJob` and the `thumbnail` KIO worker, the path Dolphin uses,
so it proves the plugin is found and runs in a process that is not a GUI application.
`quicklook-probe` calls the plugin directly and prints timing.
Set `QUICKLOOKTHUMBNAIL_DEBUG=1` to log Quick Look's error when it refuses a file.
