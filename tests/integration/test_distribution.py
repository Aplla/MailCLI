#!/usr/bin/env python3
"""Check reproducible manifests and DESTDIR installation without system writes."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def run(*args, cwd=ROOT, **kwargs):
    subprocess.run(args, cwd=cwd, check=True, **kwargs)


with tempfile.TemporaryDirectory(prefix="mailcli-dist-") as temporary:
    root = Path(temporary)
    for kind in ("source", "binary"):
        for repeat in ("first", "second"):
            run("python3", "scripts/package.py", kind, "--output", str(root / kind / repeat))
        first = next((root / kind / "first").glob("*.tar.gz"))
        second = next((root / kind / "second").glob("*.tar.gz"))
        assert first.read_bytes() == second.read_bytes(), "Non-reproducible archive"
        assert first.with_suffix(".gz.sha256").read_text().split()[0] == hashlib.sha256(first.read_bytes()).hexdigest()
        with tarfile.open(first) as archive:
            members = archive.getmembers()
            assert all(m.isfile() and not Path(m.name).is_absolute() and ".." not in Path(m.name).parts
                       and m.uid == 0 and m.gid == 0 for m in members)
            names = {"/".join(Path(m.name).parts[1:]) for m in members}
            assert not any(name.startswith((".git/", "build/")) for name in names)
            if kind == "source":
                assert {"Makefile", "include/version.h", "src/main.c", "scripts/package.py",
                        "scripts/package_deb.py", "packaging/arch/PKGBUILD"} <= names
                # Members above were validated as regular files with safe paths.
                destination = root / "source-tree"
                destination.mkdir()
                for member in members:
                    target = destination / member.name
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_bytes(archive.extractfile(member).read())
                source = next(destination.iterdir())
            else:
                assert {"bin/mailcli", "share/man/man1/mailcli.1", "share/doc/mailcli/LICENSE"} <= names
    # A fresh tree, no .git or prebuilt objects, using the installed toolchain.
    run("make", "test", cwd=source)
    stage = root / "stage"
    run("make", "install", f"DESTDIR={stage}", "PREFIX=/usr", cwd=source)
    binary = stage / "usr/bin/mailcli"
    assert os.access(binary, os.X_OK)
    run(str(binary), "--version")
    assert (stage / "usr/share/man/man1/mailcli.1").is_file()
    assert (stage / "usr/share/doc/mailcli/CLI_JSON.md").is_file()
    if "--sanitizers" in sys.argv[1:]:
        run("make", "asan-ubsan-test", cwd=source)
    print("Distribution, clean source build and staged installation tests passed")
