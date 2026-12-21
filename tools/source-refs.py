#!/usr/bin/env python3
"""Writes SOURCES.txt: where the corresponding source of every shipped package lives.

    source-refs.py --app Dolphin.app --craft-root ROOT --blueprints DIR \
        --blueprint-sha SHA --craft-revision REV --repo-commit SHA > SOURCES.txt

GPL-3.0 section 6(d) lets the source sit on another server when the binary
points to it, so this names each upstream package with the exact source
archive and its checksum (or the git revision), taken from the Craft recipe
pinned at --blueprint-sha. Only packages that contribute files to the bundle
are listed, found through Craft's install database. A bundle file that no
package owns fails the run, because its source would then go unnamed.

Standard library only.
"""

from __future__ import annotations

import argparse
import ast
import os
import re
import sqlite3
import subprocess
import sys
from pathlib import Path

RECIPES_URL = "https://invent.kde.org/packaging/craft-blueprints-kde/-/tree"
CRAFT_RECIPES_URL = "https://invent.kde.org/packaging/craft/-/tree"
CRAFT_URL = "https://invent.kde.org/packaging/craft.git"
BLUEPRINTS_GIT = "https://invent.kde.org/packaging/craft-blueprints-kde.git"

# Packages whose source is this repository's own work or is built on the runner;
# the full source is inside Dolphin-sources.tar.xz.
OUR_PACKAGES = {
    "libs/qt6/qtbase": "built on the runner from the archive below plus patches/qtbase (in Dolphin-sources.tar.xz)",
    "kde/applications/dolphin": "built on the runner; recipe override in blueprints/craft (in Dolphin-sources.tar.xz)",
    "kde/applications/quicklook-thumbnailer": "this repository, plugins/quicklook-thumbnailer (in Dolphin-sources.tar.xz)",
    "kde/applications/quarantine-action": "this repository, plugins/quarantine-action (in Dolphin-sources.tar.xz)",
}

THIS_REPOSITORY = {
    "kde/applications/quicklook-thumbnailer",
    "kde/applications/quarantine-action",
}

# Bundle paths no Craft package owns: written by the packaging itself.
GENERATED = (
    "_CodeSignature/",
    "Resources/mime/",  # update-mime-database output over shared-mime-info's XML
    "Resources/licenses/",  # NOTICE, LICENSE, licence texts, this file
    "Resources/qt.conf",  # written by Craft's packager
)

ATTRIBUTES = ("targets", "svnTargets", "targetDigests", "targetDigestUrls")

# Recipe grouping directories that only apply to other platforms.
OTHER_PLATFORM_GROUPS = {"_msvc", "_mingw", "_windows", "_android"}

# Packages whose code is compiled into shipped binaries without leaving a file in the
# bundle (header-only libraries), so the install database's file lists never find them.
COMPILED_IN = {"libs/boost"}


def bundle_files(contents: Path) -> set[str]:
    found: set[str] = set()
    for directory, _, names in os.walk(contents):
        for name in names:
            found.add(str(Path(directory, name).relative_to(contents)))
    return found


def candidates(filename: str) -> list[str]:
    """Where Craft's packager puts a prefix file inside Contents/."""
    base = Path(filename).name
    if filename.startswith("plugins/"):
        return ["PlugIns/" + filename[len("plugins/") :]]
    if filename.startswith(("bin/", "lib/libexec/", "libexec/")):
        return ["MacOS/" + base]
    if filename.startswith("lib/qml/"):
        return ["Resources/qml/" + filename[len("lib/qml/") :]]
    if filename.startswith("qml/"):
        return ["Resources/" + filename]
    if filename.startswith("lib/"):
        return ["Frameworks/" + filename[len("lib/") :]]
    if filename.startswith("translations/"):
        return ["Resources/Translations/" + filename[len("translations/") :]]
    if filename.startswith("share/"):
        return ["Resources/" + filename[len("share/") :]]
    marker = "Applications/KDE/dolphin.app/Contents/"
    if filename.startswith(marker):
        return [filename[len(marker) :]]
    return []


def shipped_packages(db: Path, contents: Path) -> tuple[dict[str, str], list[str]]:
    """Returns ({package: version}, bundle files no package owns)."""
    bundle = bundle_files(contents)
    owned: set[str] = set()
    owners: set[int] = set()
    connection = sqlite3.connect(f"file:{db}?mode=ro", uri=True)
    try:
        for package_id, filename in connection.execute("SELECT packageId, filename FROM fileList"):
            for candidate in candidates(filename):
                if candidate in bundle:
                    owned.add(candidate)
                    owners.add(package_id)
        versions = {
            package_id: (path, version)
            for package_id, path, version in connection.execute("SELECT packageId, packagePath, version FROM packageList")
        }
    finally:
        connection.close()
    unowned = sorted(f for f in bundle - owned if not f.startswith(GENERATED))
    shipped = {versions[i][0]: versions[i][1] for i in owners}
    for path, version in versions.values():
        if path in COMPILED_IN:
            shipped[path] = version
    return shipped, unowned


def craft_get(craft_root: Path, attribute: str, packages: list[str]) -> list[dict]:
    """`craft --get subinfo.<attribute>` for each package, in order, as dicts.

    One call handles many packages, but Craft stops at the first package it
    cannot answer for (no such attribute, unknown package). A short answer is
    therefore split in halves until the failing packages stand alone and get {}.
    """
    script = (
        "set +u; export PS1=${PS1:-}; "
        f'source "{craft_root}/craft/craftenv.sh" >/dev/null 2>&1; '
        f'craft -q --get "subinfo.{attribute}" "$@"'
    )
    done = subprocess.run(["bash", "-c", script, "bash", *packages], capture_output=True, text=True, check=False)
    lines = [line for line in done.stdout.splitlines() if line.startswith("{")]
    if done.returncode == 0 and len(lines) == len(packages):
        results: list[dict] = []
        for line in lines:
            # Digests print as (['<hex>'], <HashAlgorithm.SHA256: 3>).
            cleaned = re.sub(r"<HashAlgorithm\.(\w+): \d+>", r"'\1'", line)
            try:
                results.append(ast.literal_eval(cleaned))
            except (SyntaxError, ValueError):
                results.append({})
        return results
    if len(packages) == 1:
        return [{}]
    middle = len(packages) // 2
    return craft_get(craft_root, attribute, packages[:middle]) + craft_get(craft_root, attribute, packages[middle:])


def resolve(craft_root: Path, packages: dict[str, str]) -> dict[str, dict[str, dict]]:
    # First-party plugins have no upstream recipe to ask.
    names = sorted(n for n in packages if n not in THIS_REPOSITORY)
    table: dict[str, dict[str, dict]] = {name: {} for name in packages}
    for attribute in ATTRIBUTES:
        for name, result in zip(names, craft_get(craft_root, attribute, names)):
            table[name][attribute] = result
    return table


def recipe_index(root: Path) -> dict[str, str]:
    """Package path -> recipe directory relative to root.

    Recipes may sit in grouping directories whose names start with an
    underscore (libs/_autotools/ntbtls), which Craft ignores in package paths.
    Several groups can hold the same package (libs/_msvc/ntbtls and
    libs/_autotools/ntbtls); the ones for other platforms are skipped, because
    a link to the Windows recipe would hide the patches this build applies.
    """
    index: dict[str, str] = {}
    if not root.is_dir():
        return index
    for directory, subdirs, names in os.walk(root):
        subdirs[:] = sorted(d for d in subdirs if d != ".git" and d not in OTHER_PLATFORM_GROUPS)
        relative = Path(directory).relative_to(root)
        if relative.parts and any(n.endswith(".py") for n in names):
            package = "/".join(p for p in relative.parts if not p.startswith("_"))
            index.setdefault(package, relative.as_posix())
    return index


def format_digest(entry: object) -> tuple[str, str]:
    """(algorithm, hex) from Craft's ([hex, ...], algorithm) pair; anything else verbatim."""
    if isinstance(entry, tuple) and len(entry) == 2 and isinstance(entry[0], list):
        return str(entry[1]).lower(), " ".join(str(v) for v in entry[0])
    if isinstance(entry, str) and re.fullmatch(r"[0-9a-fA-F]+", entry):
        # A bare hex string: the algorithm follows from its length.
        return {40: "sha1", 64: "sha256", 128: "sha512"}.get(len(entry), "digest"), entry.lower()
    return "digest", str(entry)


def join_values(value: object) -> str:
    """Recipes give a URL or a list of URLs."""
    if isinstance(value, (list, tuple)):
        return " ".join(str(v) for v in value)
    return str(value)


def format_digest_url(entry: object) -> str:
    """Recipes give a checksum-file URL, alone or with its algorithm."""
    if isinstance(entry, tuple) and len(entry) == 2:
        return f"{join_values(entry[0])} ({str(entry[1]).lower()})"
    return join_values(entry)


def describe(name: str, version: str, attrs: dict[str, dict]) -> list[str]:
    targets = attrs.get("targets", {})
    git = attrs.get("svnTargets", {})
    digests = attrs.get("targetDigests", {})
    digest_urls = attrs.get("targetDigestUrls", {})
    # Craft appends its own patch level to the version it records ("1.4-2").
    for candidate in (version, re.sub(r"-\d+$", "", version)):
        if candidate in targets or candidate in git:
            version = candidate
            break
    out: list[str] = []
    if version in targets:
        out.append(f"  source: {join_values(targets[version])}")
        if version in digests:
            algorithm, value = format_digest(digests[version])
            out.append(f"  {algorithm}: {value}")
        elif version in digest_urls:
            out.append(f"  checksum: {format_digest_url(digest_urls[version])}")
        else:
            out.append("  checksum: none pinned in the recipe")
    elif version in git:
        url, _, rest = git[version].partition("|")
        branch, _, revision = rest.partition("|")
        out.append(f"  source: git {url}")
        if revision:
            out.append(f"  revision: {revision}")
        else:
            out.append(f"  branch: {branch or 'default'} (no fixed revision in the recipe; version {version})")
    else:
        out.append(f"  source: not named for version {version} by the recipe's targets; read the recipe")
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--craft-root", type=Path, required=True)
    parser.add_argument("--blueprints", type=Path, required=True)
    parser.add_argument("--blueprint-sha", required=True)
    parser.add_argument("--craft-revision", required=True)
    parser.add_argument("--repo-commit", required=True)
    args = parser.parse_args()

    db = args.craft_root / "etc" / "blueprints" / "install.db"
    packages, unowned = shipped_packages(db, args.app / "Contents")
    if unowned:
        print(f"{len(unowned)} bundle files belong to no Craft package, so their source would go unnamed:", file=sys.stderr)
        for path in unowned[:50]:
            print(f"  {path}", file=sys.stderr)
        return 1

    attributes = resolve(args.craft_root, packages)
    kde_recipes = recipe_index(args.blueprints)
    craft_recipes = recipe_index(args.craft_root / "craft" / "blueprints")
    lines = [
        "Corresponding source of Dolphin.app",
        "===================================",
        "",
        "This release's own work (patches, plugin, recipe overrides, scripts, workflows)",
        "is in Dolphin-sources.tar.xz next to the download.",
        "Every upstream package below is named with its exact source archive and checksum",
        "(or git revision); fetch it from there and apply the recipe's patches,",
        "which live in the recipe directory at the pinned revision.",
        "",
        f"Recipes: {BLUEPRINTS_GIT} @ {args.blueprint_sha}",
        f"Craft: {CRAFT_URL} @ {args.craft_revision}",
        f"This repository: https://github.com/salty-flower/dolphin-macos @ {args.repo_commit}",
        "",
        f"{len(packages)} packages contribute files to the bundle.",
        "",
    ]
    unresolved: list[str] = []
    for name in sorted(packages):
        version = packages[name]
        lines.append(f"{name} {version}")
        if name in OUR_PACKAGES:
            lines.append(f"  {OUR_PACKAGES[name]}")
        if name not in THIS_REPOSITORY:
            described = describe(name, version, attributes[name])
            if described[0].startswith("  source: not named"):
                unresolved.append(name)
            lines.extend(described)
        # Bootstrap libraries (zlib, gettext, ...) have their recipes in Craft itself.
        if name in kde_recipes:
            lines.append(f"  recipe: {RECIPES_URL}/{args.blueprint_sha}/{kde_recipes[name]}")
        elif name in craft_recipes:
            lines.append(f"  recipe: {CRAFT_RECIPES_URL}/{args.craft_revision}/blueprints/{craft_recipes[name]}")
        lines.append("")
    if unresolved:
        # An unnamed source is a compliance gap, so the build stops instead of publishing it.
        print("no source named for these packages at their installed version; fix the recipe lookup:", file=sys.stderr)
        for name in unresolved:
            print(f"  {name} {packages[name]}", file=sys.stderr)
        return 1
    print("\n".join(lines).rstrip() + "\n")
    print(f"source-refs: {len(packages)} packages, all with a named source", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
