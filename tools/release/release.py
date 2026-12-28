#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
# Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
"""The release's three files, in native/build/release/<version>/: raidersmp-mod-<version>.zip, raidersmp-server-<version>.zip
and SHA256SUMS.

    python tools/release/release.py [--zig PATH] [--skip-tests]

SHA256SUMS's first line is "# raidersmp <version>"; the updater checks the zip against it. There is no release without the
mod's App ID (APP_ID in native/build_plugin.py): Infinity would sign nobody in.
.github/workflows/release.yml runs this for a tag.
"""
import argparse
import hashlib
import pathlib
import shutil
import os
import subprocess
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "native"))
import build_plugin  # noqa: E402
BUILD = ROOT / "native" / "build"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--zig")
    ap.add_argument("--skip-tests", action="store_true")
    a = ap.parse_args()
    if not build_plugin.APP_ID.startswith(f"app_{build_plugin.GAME_ID}_"):
        sys.exit("no release: APP_ID in native/build_plugin.py is not the App ID from Infinity's site")
    v = (ROOT / "VERSION").read_text().strip()
    zig = ["--zig", a.zig] if a.zig else []
    py = [sys.executable, "-X", "utf8", str(ROOT / "native" / "build_plugin.py")]
    if not a.skip_tests:
        subprocess.run(py + ["--test"] + zig, check=True)
    subprocess.run(py + ["--target", "all", "--package"] + zig, check=True)
    out = BUILD / "release" / v
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    name = f"raidersmp-mod-{v}.zip"
    shutil.copy2(BUILD / name, out / name)
    names = [name, server_zip(v, out, a.zig)]
    sums = "".join(f"{hashlib.sha256((out / n).read_bytes()).hexdigest()}  {n}\n" for n in names)
    (out / "SHA256SUMS").write_text(f"# raidersmp {v}\n{sums}", encoding="utf-8", newline="\n")
    print("release files in", out)


def server_zip(v, out, zig):
    """raidersmp-server-<v>.zip, flat as MKWRecompMP's server zip (its tools/release/make_zips.py): `server` for Linux
    x86-64, static (musl, so it runs on any distribution), and `server.exe` for Windows. Returns its name."""
    rust = ROOT / "rust"
    env = dict(os.environ)
    if zig:  # cargo-zigbuild runs `zig` from PATH
        env["PATH"] = str(pathlib.Path(zig).parent) + os.pathsep + env["PATH"]
    builds = {
        "server": ("x86_64-unknown-linux-musl", ["cargo", "zigbuild"]),
        "server.exe": ("x86_64-pc-windows-msvc", ["cargo", "build"]),
    }
    for file, (target, tool) in builds.items():
        subprocess.run(tool + ["--release", "--locked", "-p", "raidersmp-server", "--target", target], cwd=rust, env=env, check=True)
    name = f"raidersmp-server-{v}.zip"
    with zipfile.ZipFile(out / name, "w", zipfile.ZIP_DEFLATED) as z:
        for file, (target, _) in builds.items():
            info = zipfile.ZipInfo(file, (2026, 1, 1, 0, 0, 0))
            info.external_attr = 0o100755 << 16  # executable when unzipped on Linux
            info.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(info, (rust / "target" / target / "release" / file).read_bytes())
    return name


if __name__ == "__main__":
    main()
