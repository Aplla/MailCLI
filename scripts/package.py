#!/usr/bin/env python3
"""Build local, deterministic tarballs from an explicit distribution manifest."""
import argparse
import gzip
import hashlib
import io
import os
from pathlib import Path
import platform
import re
import tarfile

ROOT = Path(__file__).resolve().parent.parent


def version():
    return re.search(r'#define MAILCLI_VERSION "([0-9.]+)"',
                     (ROOT / "include/version.h").read_text()).group(1)


def source_files():
    files = [Path(name) for name in (
        "Makefile", "LICENSE", "CHANGELOG.md", "README.md", "README.pt-BR.md",
        "README.es.md", ".gitignore", "packaging/arch/PKGBUILD")]
    # Never sweep the working directory: runtime databases, credentials, .git,
    # build products and unrecognized files do not belong in a source release.
    manifest = {
        "src": {".c", ".h"}, "include": {".h"}, "docs": {".md"},
        "tests": {".c", ".h", ".py", ".eml"}, "scripts": {".py"},
        "packaging": {".1"}, ".github/workflows": {".yml"},
    }
    for directory, suffixes in manifest.items():
        files.extend(p.relative_to(ROOT) for p in (ROOT / directory).rglob("*")
                     if p.is_file() and p.suffix in suffixes)
    return sorted(files)


def package(kind, output):
    release = version()
    name = f"mailcli-{release}"
    if kind == "source":
        entries = [(p, str(p)) for p in source_files()]
    else:
        name += f"-linux-{platform.machine()}"
        entries = [(Path("build/mailcli"), "bin/mailcli"),
                   (Path("packaging/mailcli.1"), "share/man/man1/mailcli.1")]
        entries += [(Path(p), f"share/doc/mailcli/{p}")
                    for p in ("LICENSE", "CHANGELOG.md", "README.md")]
        entries += [(p.relative_to(ROOT), f"share/doc/mailcli/{p.name}")
                    for p in sorted((ROOT / "docs").glob("*.md"))]
    output.mkdir(parents=True, exist_ok=True)
    archive = output / f"{name}.tar.gz"
    # Fixed default gives identical archives for identical input. Release builders
    # can supply the source commit timestamp without requiring git at build time.
    epoch = int(os.environ.get("SOURCE_DATE_EPOCH", "0"))
    with archive.open("wb") as raw:
        with gzip.GzipFile(filename="", fileobj=raw, mode="wb", mtime=epoch) as compressed:
            with tarfile.open(fileobj=compressed, mode="w") as tar:
                for relative, destination in sorted(entries, key=lambda item: item[1]):
                    path = ROOT / relative
                    if path.is_symlink() or not path.is_file():
                        raise ValueError(f"Not a regular distribution file: {relative}")
                    data = path.read_bytes()
                    info = tarfile.TarInfo(f"{name}/{destination}")
                    info.size = len(data)
                    info.mtime = epoch
                    info.mode = 0o755 if destination == "bin/mailcli" else 0o644
                    tar.addfile(info, io.BytesIO(data))
    checksum = hashlib.sha256(archive.read_bytes()).hexdigest()
    archive.with_suffix(archive.suffix + ".sha256").write_text(f"{checksum}  {archive.name}\n")
    print(archive)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kind", choices=("source", "binary"))
    parser.add_argument("--output", type=Path, default=ROOT / "build/dist")
    args = parser.parse_args()
    package(args.kind, args.output)
