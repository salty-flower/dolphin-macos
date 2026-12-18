#!/usr/bin/env nu
# Parses every given Nushell file and fails on the first that does not, so a
# syntax error is caught by the lint job, not after hours of compiling Qt.

def main [...files: path] {
    mut failed = []
    for file in $files {
        if not (open --raw ($file | path expand) | nu-check) {
            $failed = ($failed | append $file)
        }
    }
    if ($failed | is-not-empty) {
        error make { msg: $"does not parse: ($failed | str join ', ')" }
    }
}
