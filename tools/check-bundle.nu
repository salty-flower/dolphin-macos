#!/usr/bin/env nu
# Fails when the bundle still points into the Craft prefix it was built in, then
# starts it with that prefix made unreadable, so a hidden dependency shows up as
# a crash instead of working by accident on the build machine.
#
#   check-bundle.nu <Dolphin.app> <craft root>

def main [app: path, craft_root: string] {
    let contents = ($app | path join "Contents")
    let files = (glob ($contents | path join "{MacOS,Frameworks,PlugIns}/**/*") | where {|f| ($f | path type) == "file" })
    let machos = ($files | where {|f| (^file -b $f | str contains "Mach-O") })

    let bad = ($machos | each {|f|
        let libs = (^otool -L $f | complete)
        let loads = (^otool -l $f | complete)
        if $libs.exit_code != 0 or $loads.exit_code != 0 {
            error make { msg: $"otool failed on ($f)" }
        }
        let refs = ($libs.stdout | lines | where {|l| $l | str contains $craft_root })
        let rpaths = ($loads.stdout | lines | where {|l| $l | str contains $"path ($craft_root)" })
        { file: ($f | str replace $contents ""), refs: ($refs | length), rpaths: ($rpaths | length) }
    } | where {|r| $r.refs > 0 or $r.rpaths > 0 })
    print $"Mach-O files: ($machos | length), pointing into the Craft prefix: ($bad | length)"
    if ($bad | length) > 0 {
        print ($bad | first 20)
        error make { msg: "bundle references the build prefix" }
    }

    # Policy checks the release depends on.
    let ffmpeg = (glob ($contents | path join "**" "*") | where {|f|
        let name = ($f | path basename)
        ($name =~ '^(libavcodec|libavformat|libavutil|libavfilter|libavdevice|libswscale|libswresample|libpostproc)') or ($name | str contains "ffmpeg")
    })
    if ($ffmpeg | is-not-empty) {
        print ($ffmpeg | first 10)
        error make { msg: "the bundle contains FFmpeg, which cannot be redistributed" }
    }

    # Frameworks holds code only: a loose file there is signed through extended
    # attributes, which a plain copy drops, and the copy then fails verification.
    let frameworks = ($contents | path join "Frameworks")
    let loose = (glob ($frameworks | path join "**" "*") | where {|f|
        # Relative to Frameworks: the bundle's own ".app/" must not count as nesting.
        let relative = ($f | path relative-to $frameworks)
        let nested = ($relative | str contains ".framework/") or ($relative | str contains ".app/")
        if ($f | path type) != "file" or $nested { false } else { not (^file -b $f | str contains "Mach-O") }
    })
    if ($loose | is-not-empty) {
        print ($loose | first 10)
        error make { msg: "non-code files under Contents/Frameworks" }
    }

    let thumbnailer = ($contents | path join "PlugIns" "kf6" "thumbcreator" "quicklookthumbnail.so")
    if not ($thumbnailer | path exists) {
        error make { msg: $"the Quick Look thumbnail plugin is missing: ($thumbnailer)" }
    }

    let quarantine_action = ($contents | path join "PlugIns" "kf6" "kfileitemaction" "quarantineitemaction.so")
    if not ($quarantine_action | path exists) {
        error make { msg: $"the Remove Quarantine plugin is missing: ($quarantine_action)" }
    }

    # The source pointers travel with the binary (GPL-3.0 section 6(d)).
    let licenses = ($contents | path join "Resources" "licenses")
    let sources = ($licenses | path join "SOURCES.txt")
    if not ($sources | path exists) {
        error make { msg: "SOURCES.txt is missing from Contents/Resources/licenses" }
    }
    if not ($licenses | path join "third-party" "INDEX.txt" | path exists) {
        error make { msg: "third-party licence texts are missing from Contents/Resources/licenses" }
    }
    if (open --raw ($licenses | path join "NOTICE") | str lowercase | str contains "written offer") {
        error make { msg: "NOTICE still carries a written offer, which does not cover network distribution" }
    }

    # Plain (non-interpolated) strings: parentheses are literal profile syntax.
    let profile = [
        "(version 1)"
        "(allow default)"
        ('(deny file-read* file-write* (subpath "' + $craft_root + '"))')
    ] | str join "\n"
    let profile_file = (mktemp --suffix .sb)
    $profile | save --force $profile_file

    let home = (mktemp --directory)
    for tool in [dolphin kbuildsycoca6 kiconfinder6 ktrash6 kreadconfig6] {
        let run = (with-env { HOME: $home } {
            ^/usr/bin/env -i $"HOME=($home)" PATH=/usr/bin:/bin /usr/bin/sandbox-exec -f $profile_file ($contents | path join "MacOS" $tool) --help | complete
        })
        print $"($tool) --help under the prefix block: exit ($run.exit_code)"
        if $run.exit_code != 0 {
            print $run.stderr
            error make { msg: $"($tool) cannot start without the build prefix" }
        }
    }
    print "bundle check passed"
}
