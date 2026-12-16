#!/usr/bin/env python3
"""Build a local Debian package from the current MailCLI source tree."""
import argparse
import hashlib
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent


def command(args, cwd=ROOT):
    subprocess.run(args, cwd=cwd, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "build/dist")
    args = parser.parse_args()
    version = re.search(r'#define MAILCLI_VERSION "([0-9.]+)"',
                        (ROOT / "include/version.h").read_text()).group(1)
    architecture = {"x86_64": "amd64", "aarch64": "arm64"}.get(platform.machine())
    if architecture is None:
        raise SystemExit(f"Unsupported Debian architecture: {platform.machine()}")
    if shutil.which("dpkg-deb") is None:
        raise SystemExit("Install dpkg-deb to build a .deb package.")
    args.output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="mailcli-deb-") as temporary:
        root = Path(temporary)
        staging = root / "root"
        command(["make", "install", f"DESTDIR={staging}", "PREFIX=/usr",
                 "BINDIR=/usr/bin", "MANDIR=/usr/share/man",
                 "DOCDIR=/usr/share/doc/mailcli"])
        control_dir = staging / "DEBIAN"
        control_dir.mkdir()
        control = (f"Package: mailcli\nVersion: {version}\nSection: mail\n"
                   f"Priority: optional\nArchitecture: {architecture}\n"
                   "Depends: libc6, libcurl4 | libcurl4t64, "
                   "libglib2.0-0 | libglib2.0-0t64, libncursesw6, "
                   "libsqlcipher0 | libsqlcipher1, libjson-c5, "
                   "libssl3 | libssl3t64, libsecret-1-0, libxml2\n"
                   "Suggests: gnome-keyring\n"
                   "Maintainer: MailCLI contributors\n"
                   "Description: terminal email client for Linux\n"
                   " MailCLI provides command-line and ncurses email interfaces.\n")
        (control_dir / "control").write_text(control)
        os.chmod(control_dir / "control", 0o644)
        archive = args.output / f"mailcli_{version}_{architecture}.deb"
        command(["dpkg-deb", "--build", "--root-owner-group", str(staging), str(archive)])
        digest = hashlib.sha256(archive.read_bytes()).hexdigest()
        archive.with_suffix(archive.suffix + ".sha256").write_text(
            f"{digest}  {archive.name}\n")
        print(archive)


if __name__ == "__main__":
    main()
