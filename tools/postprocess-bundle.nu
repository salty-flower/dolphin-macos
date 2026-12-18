#!/usr/bin/env nu
# Finishes a Dolphin.app that Craft packaged, in the order the signature needs:
# every change to the bundle comes before the single ad-hoc signing at the end.
#
#   postprocess-bundle.nu <Dolphin.app> [--bundle-id org.kde.dolphin]

const plist_buddy = "/usr/libexec/PlistBuddy"

def set-plist [plist: path, key: string, value: string] {
    let present = (do { ^$plist_buddy -c $"Print :($key)" $plist } | complete | get exit_code) == 0
    if $present {
        ^$plist_buddy -c $"Set :($key) ($value)" $plist
    } else {
        ^$plist_buddy -c $"Add :($key) string ($value)" $plist
    }
}

def main [app: path, --bundle-id: string = "org.kde.dolphin"] {
    let contents = ($app | path join "Contents")
    let plist = ($contents | path join "Info.plist")
    if not ($plist | path exists) {
        error make { msg: $"no Info.plist in ($app)" }
    }

    # Craft leaves the identifier empty; macOS keys privacy grants and Dock
    # state on it.
    set-plist $plist CFBundleIdentifier $bundle_id
    set-plist $plist CFBundleName "Dolphin"
    set-plist $plist CFBundleDisplayName "Dolphin"

    # The MIME database is generated after install by Craft's prefix, so the
    # package carries only the XML sources; without mime.cache every MIME type
    # is "not found" and KService finds no applications.
    let mime = ($contents | path join "Resources" "mime")
    ^($contents | path join "MacOS" "update-mime-database") $mime

    # Every edit above invalidated Craft's signature, so sign once, last.
    ^/usr/bin/codesign --force --deep --sign - $app
    ^/usr/bin/codesign --verify --strict --deep $app
    print $"post-processed ($app) as ($bundle_id)"
}
