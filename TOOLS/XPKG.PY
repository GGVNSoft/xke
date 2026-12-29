#!/usr/bin/env python3
"""Build and maintain an Xeno package repository.

The Invoker in the kernel reads a flat index over HTTP and downloads one
ZIP per package (the contract is written down in KERNEL/INVOKER.H); this
tool is the host half of it:

    python3 TOOLS/XPKG.PY pack <dir> --name NAME --version VER \\
            [--desc TEXT] [-P PASS] [--repo DIR]
    python3 TOOLS/XPKG.PY index [--repo DIR]
    python3 TOOLS/XPKG.PY list  [--repo DIR]

`pack` zips a staging directory - its entries are the paths as they
should appear on the volume, e.g. SYSX/BIN/FOO.ELF - stores the archive
in <repo>/pkgs/ and writes <repo>/<name>.meta beside it.  `index`
rebuilds <repo>/index.txt from every meta file plus the size and
SHA-256 of each archive, which is exactly the line format the kernel
parses:

    name version size sha256 file description...
"""
from __future__ import annotations

import argparse
import hashlib
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

NAME_RE = re.compile(r"^[a-z0-9][a-z0-9._-]{0,31}$")
HEADER = [
    "# Xeno package repository - built by TOOLS/XPKG.PY",
    "# index format: name version size sha256 file description...",
    "#",
]


def fail(msg: str) -> int:
    print(f"xpkg: {msg}", file=sys.stderr)
    return 1


def sha256_of(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def read_meta(path: Path) -> dict[str, str]:
    """`key = value` lines, '#' comments - same shape as SETTINGS.INI."""
    out: dict[str, str] = {}
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, _, val = line.partition("=")
        out[key.strip().lower()] = val.strip()
    return out


def zip_dir(src: Path, dest: Path, password: str | None) -> None:
    """Zip `src` into `dest`; entries keep their path relative to `src`."""
    if not src.is_dir():
        raise SystemExit(f"xpkg: not a directory: {src}")
    entries = sorted(p.name for p in src.iterdir())
    if not entries:
        raise SystemExit(f"xpkg: nothing to pack in {src}")
    cmd = ["zip", "-r", "-q"]
    if password:
        cmd += ["-P", password]
    cmd += [str(dest)] + entries
    subprocess.run(cmd, cwd=src, check=True, capture_output=True)


def cmd_pack(args: argparse.Namespace) -> int:
    if not NAME_RE.match(args.name):
        return fail("name must be lower case [a-z0-9._-], max 32 chars")

    repo = Path(args.repo)
    pkgs = repo / "pkgs"
    pkgs.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="xpkg-") as tmp:
        archive = Path(tmp) / f"{args.name}.zip"
        zip_dir(Path(args.dir), archive, args.password)
        target = pkgs / f"{args.name}.zip"
        shutil.copyfile(archive, target)

    size = target.stat().st_size
    digest = sha256_of(target)

    meta = repo / f"{args.name}.meta"
    meta.write_text(
        "# written by TOOLS/XPKG.PY\n"
        f"name = {args.name}\n"
        f"version = {args.version}\n"
        f"file = pkgs/{args.name}.zip\n"
        f"desc = {args.desc}\n",
        encoding="utf-8",
    )
    print(f"xpkg: {target} ({size} bytes, sha256 {digest[:16]}...)")

    args.repo = str(repo)
    return cmd_index(args)


def cmd_index(args: argparse.Namespace) -> int:
    repo = Path(args.repo)
    rows: list[str] = []
    for meta in sorted(repo.glob("*.meta")):
        info = read_meta(meta)
        name = info.get("name") or meta.stem
        version = info.get("version", "0")
        desc = info.get("desc", "")
        rel = info.get("file", f"pkgs/{name}.zip")
        archive = repo / rel
        if not archive.is_file():
            return fail(f"{meta.name}: missing archive {rel}")
        size = archive.stat().st_size
        rows.append(f"{name} {version} {size} {sha256_of(archive)} {rel} {desc}")

    index = repo / "index.txt"
    index.write_text("\n".join(HEADER + rows) + "\n", encoding="utf-8")
    print(f"xpkg: {index} ({len(rows)} package(s))")
    return 0


def cmd_list(args: argparse.Namespace) -> int:
    repo = Path(args.repo)
    index = repo / "index.txt"
    if not index.is_file():
        return fail(f"no index.txt in {repo} - run `xpkg index` first")
    for line in index.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        fields = line.split(None, 5)
        if len(fields) < 5:
            continue
        name, ver, size, _sha, rel = fields[:5]
        desc = fields[5] if len(fields) > 5 else ""
        print(f"{name:<16}{ver:<10}{int(size):>9}  {rel:<24}{desc}")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Xeno package repository tool")
    ap.add_argument("--repo", default=".", help="repository directory")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("pack", help="zip a staging directory into the repo")
    p.add_argument("dir", help="staging directory (volume paths inside)")
    p.add_argument("--name", required=True, help="package name")
    p.add_argument("--version", required=True, help="package version")
    p.add_argument("--desc", default="", help="one line description")
    p.add_argument("-P", "--password", help="ZipCrypto password")
    p.set_defaults(func=cmd_pack)

    p = sub.add_parser("index", help="rebuild index.txt from *.meta")
    p.set_defaults(func=cmd_index)

    p = sub.add_parser("list", help="print the index as a table")
    p.set_defaults(func=cmd_list)

    args = ap.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
