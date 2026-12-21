#!/usr/bin/env python3
"""Works on the source archives that SOURCES.txt names.

    source-archives.py fetch    SOURCES.txt PACKAGE_LIST OUT_DIR
    source-archives.py licenses SOURCES.txt OUT_DIR

fetch:    downloads the listed packages' archives, verified against the pinned
          checksum, so they can ride along in Dolphin-sources.tar.xz.
licenses: downloads every package's archive and keeps its licence and notice
          files (top-level COPYING/LICENSE/NOTICE files and LICENSES/), because
          binary redistribution under BSD, MIT, zlib, AGPL and similar licences
          must carry the licence text, and a pointer to the source is not that.

Standard library only.
"""

from __future__ import annotations

import hashlib
import http.client
import lzma
import re
import shutil
import sys
import tarfile
import tempfile
import time
import urllib.request
import zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

# COPYING3, COPYINGv3 and COPYING.LESSER all count, as does libjpeg-turbo's README.ijg.
NOTICE_FILE = re.compile(r"^(copying|copyright|licen[sc]e|notice|unlicense)|^readme\.ijg$", re.IGNORECASE)
LICENSE_DIRS = {"LICENSES", "LICENSE", "licenses"}
# FreeType's top-level LICENSE.TXT only points at docs/FTL.TXT and docs/GPLv2.TXT.
DOC_DIRS = {"docs", "doc"}
DOC_LICENCE = re.compile(r"^(ftl|gplv?\d|lgplv?\d|licen[sc]e|copying)", re.IGNORECASE)
HASH_BY_LENGTH = {40: "sha1", 64: "sha256", 128: "sha512"}
# A download cut off mid-body raises http.client.IncompleteRead, which is not an OSError.
NETWORK_ERRORS = (OSError, http.client.HTTPException)
# Hosts that are slow or unreachable from CI runners (gmplib.org and the ftpmirror.gnu.org
# redirector both timed out there), with mirrors of the same files. The pinned checksum
# still decides whether a copy is the right one.
# GNU URLs appear both with and without a /gnu/ prefix on ftpmirror.gnu.org (e.g.
# libunistring vs gettext), so longest prefixes must be matched first.
GNU_MIRRORS = ("https://ftp.gnu.org/gnu/", "https://mirrors.kernel.org/gnu/", "https://ftpmirror.gnu.org/")
GNU_PREFIXES = (
    "https://ftpmirror.gnu.org/gnu/",
    "https://ftp.gnu.org/gnu/",
    "https://mirrors.kernel.org/gnu/",
    "https://www.mirrorservice.org/sites/ftp.gnu.org/gnu/",
    "https://ftpmirror.gnu.org/",
)
MIRRORS: dict[str, tuple[str, ...]] = {
    "https://gmplib.org/download/gmp/": ("https://ftp.gnu.org/gnu/gmp/", "https://mirrors.kernel.org/gnu/gmp/"),
    **{prefix: GNU_MIRRORS for prefix in GNU_PREFIXES},
}


def download_candidates(primary: str) -> list[str]:
    """Primary URL followed by deduplicated mirror fallbacks (longest prefix first)."""
    candidates = [primary]
    for host, mirrors in MIRRORS.items():
        if primary.startswith(host):
            rest = primary[len(host) :]
            for mirror in mirrors:
                url = mirror + rest
                if url not in candidates:
                    candidates.append(url)
            break
    return candidates


def entries(sources: str) -> dict[str, dict[str, str]]:
    found: dict[str, dict[str, str]] = {}
    for block in sources.split("\n\n"):
        lines = block.strip().splitlines()
        if not lines or lines[0].startswith(" ") or "/" not in lines[0].split(" ")[0]:
            continue
        fields: dict[str, str] = {}
        for line in lines[1:]:
            key, _, value = line.strip().partition(": ")
            fields[key] = value
        found[lines[0].split(" ")[0]] = fields
    return found


def download(url: str, target: Path) -> None:
    for attempt in range(3):
        try:
            with urllib.request.urlopen(url, timeout=60) as response, target.open("wb") as out:  # noqa: S310 (URL from the pinned recipe)
                shutil.copyfileobj(response, out)
            return
        except NETWORK_ERRORS:
            if attempt == 2:
                raise
            time.sleep(2 * (attempt + 1))


def fetch_text(url: str) -> str | None:
    """The body at url, retried like download(); None when it stays unreachable."""
    for attempt in range(3):
        try:
            with urllib.request.urlopen(url, timeout=60) as response:  # noqa: S310 (URL from the pinned recipe)
                return response.read().decode("utf-8", "replace")
        except NETWORK_ERRORS:
            time.sleep(2 * (attempt + 1))
    return None


def digest_of(path: Path, algorithm: str) -> str:
    hasher = hashlib.new(algorithm)
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            hasher.update(chunk)
    return hasher.hexdigest()


def pinned_digest(fields: dict[str, str]) -> tuple[str, str] | None:
    """(algorithm, hex) from a `sha256:`-style line, or from the checksum file it points to."""
    for algorithm in ("sha256", "sha512", "sha1"):
        if algorithm in fields:
            return algorithm, fields[algorithm].split()[0]
    # An untyped `digest:` line (recipes may give a bare hex string) names its algorithm by length.
    untyped = fields.get("digest", "").split(" ")[0]
    if len(untyped) in HASH_BY_LENGTH and re.fullmatch(r"[0-9a-fA-F]+", untyped):
        return HASH_BY_LENGTH[len(untyped)], untyped.lower()
    url = fields.get("checksum", "").split(" ")[0]
    if url.startswith("http"):
        text = fetch_text(url)
        if text is None:
            return None
        name = Path(fields["source"].split(" ")[0]).name
        for line in text.splitlines():
            match = re.match(r"^([0-9a-fA-F]{40}|[0-9a-fA-F]{64}|[0-9a-fA-F]{128})\s+\*?(.+)$", line.strip())
            if match and Path(match.group(2)).name == name:
                return HASH_BY_LENGTH[len(match.group(1))], match.group(1).lower()
        bare = re.fullmatch(r"\s*([0-9a-fA-F]{40}|[0-9a-fA-F]{64}|[0-9a-fA-F]{128})\s*", text)
        if bare:
            return HASH_BY_LENGTH[len(bare.group(1))], bare.group(1).lower()
    return None


def verified_download(fields: dict[str, str], target: Path, require_pin: bool = False) -> str | None:
    """Downloads the archive; returns an error text, or None when it matches its pin.

    A recipe that pins nothing passes unless require_pin is set.
    """
    url = fields.get("source", "")
    if not url.startswith("http"):
        return "no downloadable source archive named"
    pin = pinned_digest(fields)
    if pin is None:
        if require_pin:
            return "no pinned checksum to verify the archive against"
        if "checksum" in fields:
            return "its pinned checksum could not be read"
    candidates = download_candidates(url.split(" ")[0])
    problems: list[str] = []
    for candidate in candidates:
        # A mirror can hand out a cut-off or stale copy now and then, so a mismatch is
        # retried before it counts; a host that stays down hands over to its mirror.
        problem = ""
        for attempt in range(3):
            try:
                download(candidate, target)
            except NETWORK_ERRORS as error:
                problem = f"{type(error).__name__}: {error} ({candidate})"
                break
            if pin is None:
                return None
            algorithm, expected = pin
            if digest_of(target, algorithm) == expected:
                return None
            problem = f"{candidate} does not match the pinned {algorithm}"
            if attempt < 2:
                time.sleep(5 * (attempt + 1))
        if problem:
            problems.append(problem)
    return "; ".join(problems)


def fetch(sources_file: Path, package_list: Path, out_dir: Path) -> int:
    known = entries(sources_file.read_text())
    wanted: list[str] = []
    for line in package_list.read_text().splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        if line.endswith("/*"):
            # A whole group (kde/*): every package under it that has an archive to fetch.
            wanted += sorted(
                name for name, f in known.items() if name.startswith(line[:-1]) and f.get("source", "").startswith("http")
            )
        else:
            wanted.append(line)
    out_dir.mkdir(parents=True, exist_ok=True)
    status = 0
    for package in wanted:
        fields = known.get(package)
        if fields is None:
            print(f"{package}: not in SOURCES.txt, so it does not ship; drop it from the list", file=sys.stderr)
            continue
        target = out_dir / f"{package.replace('/', '_')}-{Path(fields.get('source', 'archive')).name}"
        error = verified_download(fields, target, require_pin=True)
        if error:
            print(f"{package}: {error}", file=sys.stderr)
            target.unlink(missing_ok=True)
            status = 1
            continue
        print(f"{package}: {target.name} ({target.stat().st_size} bytes)")
    return status


def licence_members(names: list[str]) -> list[str]:
    """Top-level notice files, a top-level LICENSES directory, and licence texts under docs/."""
    chosen = []
    for name in names:
        parts = [p for p in name.split("/") if p and p != "."]
        if len(parts) < 2 or name.endswith("/"):
            continue
        rest = parts[1:]  # drop the archive's own top directory
        if len(rest) == 1 and NOTICE_FILE.match(rest[0]):
            chosen.append(name)
        elif len(rest) == 2 and rest[0] in LICENSE_DIRS:
            chosen.append(name)
        elif len(rest) == 2 and rest[0] in DOC_DIRS and DOC_LICENCE.match(rest[1]):
            chosen.append(name)
    return chosen


def extract_licences(archive: Path, out: Path) -> list[str]:
    kept: list[str] = []
    if zipfile.is_zipfile(archive):
        with zipfile.ZipFile(archive) as zf:
            for member in licence_members(zf.namelist()):
                relative = Path(*Path(member).parts[1:])
                (out / relative).parent.mkdir(parents=True, exist_ok=True)
                (out / relative).write_bytes(zf.read(member))
                kept.append(str(relative))
        return kept
    with tarfile.open(archive, "r:*") as tf:
        by_name = {m.name: m for m in tf.getmembers() if m.isfile()}
        for member in licence_members(list(by_name)):
            handle = tf.extractfile(by_name[member])
            if handle is None:
                continue
            relative = Path(*Path(member).parts[1:])
            (out / relative).parent.mkdir(parents=True, exist_ok=True)
            (out / relative).write_bytes(handle.read())
            kept.append(str(relative))
    return kept


def licences(sources_file: Path, out_dir: Path) -> int:
    known = entries(sources_file.read_text())
    out_dir.mkdir(parents=True, exist_ok=True)

    def one(item: tuple[str, dict[str, str]]) -> tuple[str, str, list[str]]:
        package, fields = item
        if "source" not in fields:
            return package, "", ["(this repository's own work: see LICENSES/ and NOTICE)"]
        if not fields["source"].startswith("http"):
            return package, "no source archive to read licences from", []
        with tempfile.TemporaryDirectory() as scratch:
            archive = Path(scratch) / "archive"
            try:
                error = verified_download(fields, archive)
                if error:
                    return package, error, []
                kept = extract_licences(archive, out_dir / package.replace("/", "_"))
            except (*NETWORK_ERRORS, tarfile.TarError, zipfile.BadZipFile, EOFError, lzma.LZMAError) as problem:
                return package, f"{type(problem).__name__}: {problem}", []
        return package, "", kept

    with ThreadPoolExecutor(max_workers=8) as pool:
        results = sorted(pool.map(one, sorted(known.items())))
        # A host that timed out once often answers a minute later, so failures get one more pass.
        failed_again = [(p, known[p]) for p, error, _ in results if error and not error.startswith("no source")]
        if failed_again:
            print(f"licences: retrying {len(failed_again)} failed package(s) after a pause", file=sys.stderr)
            time.sleep(60)
            retried = {r[0]: r for r in pool.map(one, failed_again)}
            results = sorted(retried.get(r[0], r) for r in results)

    index = ["Licence and notice files taken from each package's source archive.", ""]
    failed = 0
    missing = []
    for package, error, kept in results:
        if error:
            failed += 1
            print(f"{package}: {error}", file=sys.stderr)
            index.append(f"{package}: NOT COLLECTED ({error})")
        elif not kept:
            missing.append(package)
            index.append(f"{package}: the archive has no top-level licence file; see its sources")
        else:
            index.append(f"{package}: {', '.join(sorted(kept))}")
    (out_dir / "INDEX.txt").write_text("\n".join(index) + "\n")
    print(f"licences: {len(results) - failed - len(missing)} packages with files, {len(missing)} without, {failed} failed")
    for package in missing:
        print(f"  no licence file at the top level of {package}", file=sys.stderr)
    return 1 if failed else 0


def main() -> int:
    if len(sys.argv) == 5 and sys.argv[1] == "fetch":
        return fetch(Path(sys.argv[2]), Path(sys.argv[3]), Path(sys.argv[4]))
    if len(sys.argv) == 4 and sys.argv[1] == "licenses":
        return licences(Path(sys.argv[2]), Path(sys.argv[3]))
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main())
