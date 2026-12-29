#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
# Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
"""Build the RaidersMP mod for SPR-Recomp-Project with zig cc.

    python native/build_plugin.py [--target windows|linux|all] [--package] [--install GAMEDIR] [--debug] [--zig PATH]
    python native/build_plugin.py --test

Writes native/build/mods/raidersmp/ (mod.json, plugin/raidersmp.dll|libraidersmp.so, i18n/<lang>.json, assets/, hooks.txt,
CHANGELOG.md, the mod's updater and Infinity's library) and, with --package, native/build/raidersmp-mod-<VERSION>.zip, which extracts into
SPR-Recomp-Project's mods folder and is the asset the updater downloads. --install copies the mod folder into
GAMEDIR/mods/. --test builds and runs native/tests/test_plugin.c against a fake runtime and fake_seat.py, and
native/tests/online.py, which has two players meet on this mod's own server with a whole Infinity on this computer.

Two git submodules (git submodule update --init): infinity-sdk, the player's account, friends, server list, updater and bug
report; and npln/mod-core, the client of the seat server. Needs Zig 0.15+ and Rust, and for the Linux library
cargo-zigbuild (cargo install cargo-zigbuild) and rustup target add x86_64-unknown-linux-gnu.
"""
import argparse
import ipaddress
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
SRC = HERE / "src"
BUILD = HERE / "build"
PACKAGE = HERE / "package"
I18N = PACKAGE / "i18n"
CORE_DIR = ROOT / "npln" / "mod-core"
if not (CORE_DIR / "modcore.py").exists():
    sys.exit("npln/mod-core is not here: git submodule update --init")
SDK = ROOT / "infinity-sdk"
if not (SDK / "parts" / "parts.py").exists():
    sys.exit("infinity-sdk is not here: git submodule update --init")
sys.dont_write_bytecode = True
sys.path[:0] = [str(CORE_DIR), str(SDK / "parts")]
import modcore  # noqa: E402
import parts  # noqa: E402

MOD_ID = "raidersmp"
GAME_ID = "raidersmp"          # at Infinity
# The App ID of the mod's app on Infinity's site: no secret. Its secret is only for official servers, never here.
APP_ID = "app_raidersmp_36837e1fa3c4c3625e6f8513"
MOD_NAME = "RaidersMP"
MOD_REPO = "anarqz/RaidersMP"   # the updater's GitHub repo
RUNTIME_NAME = "SPR-Recomp-Project"
ENV = "RAIDERSMP"
# (no default server: which one is the official one is Infinity's list's to say, and package() looks for any address)
PRODUCT = [*modcore.product_defines(id=MOD_ID, game=GAME_ID),
           *parts.defines(id=MOD_ID, name=MOD_NAME, repo=MOD_REPO, env=ENV), f'-D{ENV}_APP_ID="{APP_ID}"']

SOURCES = [
    "plugin.c",
    "config.c",
    "log.c",
    "clean.c",
    "i18n.c",
    "core_host.c",
    "ui.c",
    "ui_online.c",
    "net.c",
    "own.c",
    "hostmap.c",
    "fiber.c",
    "seat.c",
    "tell.c",
    "netsock.c",
    "online.c",
    "game.c",
    "nettrace.c",
]
# Linux: glibc 2.31, so the library also loads on older distributions and container runtimes.
TARGETS = {"windows": ("x86_64-windows-gnu", f"{MOD_ID}.dll"), "linux": ("x86_64-linux-gnu.2.31", f"lib{MOD_ID}.so")}
WARN = ["-Wall", "-Wextra", "-Werror", "-std=c11"]
INCLUDE = ["-I", str(SRC), "-I", str(modcore.SRC), "-I", str(SDK), "-I", str(SDK / "include"), "-I", str(SDK / "parts" / "include")]
# No game server's address is in what players get: Infinity's own two names are all there is of its network. (The compiler
# keeps the end of id.infinitymp.dev as a text of its own in Infinity's library, which also has 1.1.1.1.)
A_SERVER = re.compile(rb"(?i)([a-z0-9-]+(?:\.[a-z0-9-]+)*)\.(?:infinitymp|anarqz)\.dev|(?<![\d.])((?:\d{1,3}\.){3}\d{1,3})(?![\d.])")
NOT_GAME_SERVERS = {b"id", b"d", b"beholder"}
# What is taken of the mod core: the seat server's client, and the system layer under it
SEAT_CLIENT = {
    "windows": (["seatapi.c", "plat_win.c", "plat_http_win.c", "plat_secret_win.c"], ["-lws2_32", "-lwinhttp", "-lcrypt32"]),
    "linux": (["seatapi.c", "plat_posix.c", "plat_http_posix.c", "plat_secret_posix.c"], ["-lpthread", "-ldl"]),
}
# Infinity's library: Rust's target, how cargo names it, and the file in the mod's folder. Not in plugin/: the runtime
# loads whatever is in there as a plugin.
LIBRARY = {
    "windows": ("x86_64-pc-windows-msvc", "infinity.dll"),
    "linux": ("x86_64-unknown-linux-gnu.2.31", "libinfinity.so"),
}

C_STRING = r'"(?:[^"\\\n]|\\.)*"'
MOD_KEY_RE = re.compile(rf'\bK\(\s*({C_STRING})\s*,\s*((?:{C_STRING}\s*)+)\)')
HOLE_RE = re.compile(r'\{[A-Za-z_][A-Za-z0-9_]*\}')


def version():
    return (ROOT / "VERSION").read_text(encoding="utf-8").strip()


def library_licenses(out):
    """What Infinity's library is made of, with everybody's license texts: into one file beside it."""
    crates = {}
    for triple in ("x86_64-pc-windows-msvc", "x86_64-unknown-linux-gnu"):
        said = subprocess.run(["cargo", "metadata", "--locked", "--format-version", "1", "--filter-platform", triple],
                              check=True, cwd=SDK, stdout=subprocess.PIPE).stdout
        meta = json.loads(said)
        packages = {p["id"]: p for p in meta["packages"]}
        nodes = {n["id"]: n for n in meta["resolve"]["nodes"]}
        todo = [i for i, p in packages.items() if p["name"] == "infinity"]
        while todo:
            i = todo.pop()
            if i in crates:
                continue
            crates[i] = packages[i]
            todo += [d["pkg"] for d in nodes[i]["deps"] if any(k["kind"] is None for k in d["dep_kinds"])]
    lines, texts = [], {}
    for p in sorted(crates.values(), key=lambda p: (p["name"], p["version"])):
        folder = pathlib.Path(p["manifest_path"]).parent
        files = [f for f in sorted(folder.iterdir()) if f.is_file() and re.match(r"(?i)(licen[cs]e|copying|notice|unlicense)", f.name)]
        if not files and p["source"] is None or "git+" in (p["source"] or ""):   # one of a repository's: its license is at the top
            up = next((d for d in folder.parents if (d / "LICENSE").exists()), None)
            files = files or ([up / "LICENSE"] if up else [])
        named = f"{p['name']} {p['version']}"
        lines.append(f"{named}: {p['license'] or 'see its text'}" + (f", {p['repository']}" if p["repository"] else ""))
        for f in files:
            texts.setdefault(f.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n").strip(), []).append(named)
    # and what the mod and its updater take of the SDK in C
    theirs = (SDK / "parts" / "src" / "qrcodegen.c").read_text(encoding="utf-8").replace("\r\n", "\n")
    notice = next(c for c in re.findall(r"/\*(.*?)\*/", theirs, re.S) if "Copyright" in c)
    notice = "\n".join(line.strip().removeprefix("*").strip() for line in notice.strip().splitlines())
    for named, text in (("Infinity SDK, parts", (SDK / "parts" / "LICENSE").read_text(encoding="utf-8").replace("\r\n", "\n").strip()),
                        ("QR Code generator library", notice)):
        texts.setdefault(text, []).append(named)
    said = [f"The mod and its updater have parts of the Infinity SDK (MIT, https://github.com/InfinityMP/infinity-sdk) in them, with the "
            "QR Code generator library (MIT, https://www.nayuki.io/page/qr-code-generator-library).", "",
            "Infinity's library (infinity.dll, libinfinity.so) is built from these:", "", *lines]
    for text, of in texts.items():
        said += ["", "=" * 100, ", ".join(dict.fromkeys(of)), "=" * 100, "", text]
    out.write_text("\n".join(said) + "\n", encoding="utf-8", newline="\n")
    print(f"licenses: {len(crates)} crates, {len(texts)} texts", flush=True)


def core_sources(target):
    client, libs = SEAT_CLIENT[target]
    system = parts.SYSTEM[target]
    optional = [s for part in ("page", "update", "report") for s in parts.PARTS[part]]
    sources = [modcore.SRC / s for s in client] + [SDK / "parts" / s for s in [*optional, *system["sources"], *system["http"]]]
    return [str(s) for s in sources], list(dict.fromkeys(libs + system["link"]))


def build_library(zig, target):
    """Infinity's library from the SDK's source, into rust/target with the server's build. Returns the file."""
    triple, name = LIBRARY[target]
    tool = ["cargo", "zigbuild"] if target == "linux" else ["cargo", "build"]
    env = dict(os.environ, CARGO_ZIGBUILD_ZIG_PATH=str(zig))
    cmd = [*tool, "--release", "--locked", "-p", "infinity", "--target", triple, "--target-dir", str(ROOT / "rust" / "target")]
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True, cwd=SDK, env=env)   # in its own folder: .cargo/config.toml is there
    return ROOT / "rust" / "target" / triple.removesuffix(".2.31") / "release" / name


def mod_dir():
    return BUILD / "mods" / MOD_ID


def run(cmd):
    print("+", " ".join(str(c) for c in cmd), flush=True)
    subprocess.run([str(c) for c in cmd], check=True)


def source_mod_texts():
    texts = {}
    for p in sorted(SRC.glob("*.[ch]")):
        clean = re.sub(r"(?m)^[ \t]*//.*$", "", p.read_text(encoding="utf-8"))
        for m in MOD_KEY_RE.finditer(clean):
            key = json.loads(m.group(1))
            val = "".join(json.loads(part) for part in re.findall(C_STRING, m.group(2)))
            if not key.startswith("raidersmp."):
                sys.exit(f"{p.name}: key {key!r} must start with 'raidersmp.'")
            if texts.setdefault(key, val) != val:
                sys.exit(f"{p.name}: duplicate differing English text for {key}")
    return texts


def check_and_merge_catalogs(out_i18n: pathlib.Path | None = None):
    if parts.check_texts():
        sys.exit(1)
    texts = source_mod_texts()
    en_path = I18N / "en.json"
    if not en_path.exists():
        sys.exit(f"missing {en_path}")
    en = json.loads(en_path.read_text(encoding="utf-8"))
    faults = []
    for k in sorted(set(texts) - set(en)):
        faults.append(f"en.json: missing key {k}: {texts[k]!r}")
    for k in sorted(set(en) - set(texts)):
        faults.append(f"en.json: unused key {k}")
    for k, val in texts.items():
        if k in en and en[k] != val:
            faults.append(f"en.json: {k} differs from source ({en[k]!r} != {val!r})")

    langs = sorted(p.stem for p in (SDK / "parts" / "texts").glob("*.json"))
    for p in sorted(I18N.glob("*.json")):
        lang = p.stem
        if lang not in langs:
            faults.append(f"{p.name}: unsupported catalog language")
            continue
        cat = json.loads(p.read_text(encoding="utf-8"))
        for k, val in cat.items():
            if k not in en:
                faults.append(f"{p.name}: unknown key {k}")
            elif val and sorted(HOLE_RE.findall(val)) != sorted(HOLE_RE.findall(en[k])):
                faults.append(f"{p.name}: {k} placeholders differ from en.json")
    if faults:
        sys.exit("\n".join(faults))

    if out_i18n is not None:
        out_i18n.mkdir(parents=True, exist_ok=True)
        for lang in langs:
            merged = {}
            merged.update(json.loads((SDK / "parts" / "texts" / f"{lang}.json").read_text(encoding="utf-8")))   # infinity.*
            local_path = I18N / f"{lang}.json"
            local_cat = json.loads(local_path.read_text(encoding="utf-8")) if local_path.exists() else {}
            for k, en_val in en.items():
                val = local_cat.get(k, "")
                merged[k] = val if val else en_val
            (out_i18n / f"{lang}.json").write_text(
                json.dumps(merged, indent=2, ensure_ascii=False) + "\n",
                encoding="utf-8",
            )
    return len(langs), len(texts)


def build(zig, target, debug):
    triple, name = TARGETS[target]
    out_dir = mod_dir() / "plugin"
    out_dir.mkdir(parents=True, exist_ok=True)
    out = out_dir / name
    core, libs = core_sources(target)
    cmd = [zig, "cc", "-target", triple, "-shared", "-fvisibility=hidden", "-O0" if debug else "-O2", "-g" if debug else "-s",
           *WARN, *INCLUDE, *PRODUCT, f'-D{ENV}_VERSION="{version()}"', "-o", out,
           *[SRC / s for s in SOURCES], *core]
    if target == "linux":
        cmd += ["-fPIC", "-D_GNU_SOURCE=", "-Wl,--no-undefined"]
    run(cmd + libs)
    for junk in list(out_dir.glob("*.lib")) + ([] if debug else list(out_dir.glob("*.pdb"))):
        junk.unlink()
    print("built", out, out.stat().st_size, "bytes", flush=True)


def build_updater(zig, target):
    triple, ext, extra = parts.UPDATER_TARGETS[target]
    out = mod_dir() / f"{MOD_ID}-updater{ext}"
    out.parent.mkdir(parents=True, exist_ok=True)
    run(parts.updater_command(zig, out, triple, extra, parts.defines(id=MOD_ID, name=MOD_NAME, repo=MOD_REPO, env=ENV)))
    for junk in mod_dir().glob("*.pdb"):
        junk.unlink()
    if target == "linux":
        (mod_dir() / f"{MOD_ID}-updater.sh").write_bytes((SDK / "parts" / "updater" / "updater.sh").read_bytes().replace(b"\r\n", b"\n"))
    print("built", out, out.stat().st_size, "bytes", flush=True)


def write_manifest():
    manifest = {
        "id": MOD_ID,
        "name": MOD_NAME,
        "version": version(),
        "api": 1,
        "game": ["1.1.0"],
        "has_plugin": True,
        "hooks": "hooks.txt",
        "description": "Online multiplayer for Splatoon Raiders (SPR-Recomp-Project) on community NPLN servers.",
        "homepage": f"https://github.com/{MOD_REPO}",
    }
    (mod_dir() / "mod.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    hooks = HERE / "hooks.txt"
    if hooks.exists():
        shutil.copy2(hooks, mod_dir() / "hooks.txt")


def copy_package():
    n_langs, n_keys = check_and_merge_catalogs(mod_dir() / "i18n")
    print(f"catalogs: staged {n_langs} languages ({n_keys} mod keys + infinity.*)", flush=True)
    assets = PACKAGE / "assets"
    if assets.exists():
        shutil.copytree(assets, mod_dir() / "assets", dirs_exist_ok=True)
    shutil.copy2(ROOT / "CHANGELOG.md", mod_dir() / "CHANGELOG.md")


def game_server(data, library=False):
    """The address of a server that these bytes have, as text or as Windows' wide text; "" when there is none. library:
    they are Infinity's, where another text may stand right before the end of id.infinitymp.dev."""
    wide = b"\n".join(m[0][::2] for m in re.finditer(rb"(?:[ -~]\0){7,}", data))
    for m in [*A_SERVER.finditer(data), *A_SERVER.finditer(wide)]:
        if m[1] and m[1].lower() not in NOT_GAME_SERVERS and not (library and m[1].endswith(b"d") and m.string[:m.start()][-3:] != b"://"):
            return m[0].decode()
        if m[2] and m[2] != b"1.1.1.1":
            try:
                if ipaddress.ip_address(m[2].decode()).is_global:
                    return m[0].decode()
            except ValueError:   # a number too large: no address
                pass
    return ""


def package():
    """raidersmp-mod-<version>.zip: mod folder under raidersmp/, preserving Unix executable modes for Linux."""
    for f in sorted(mod_dir().rglob("*")):
        if f.is_file() and (server := game_server(f.read_bytes(), f.name in [name for _, name in LIBRARY.values()])):
            sys.exit(f"{f.relative_to(BUILD)} has a server's address, {server}: not packaged")
    zpath = BUILD / f"{MOD_ID}-mod-{version()}.zip"
    runs = {f"{MOD_ID}-updater", f"{MOD_ID}-updater.sh"}
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        for f in sorted(mod_dir().rglob("*")):
            if f.is_file():
                rel = f.relative_to(BUILD / "mods").as_posix()
                info = zipfile.ZipInfo.from_file(f, rel)
                info.compress_type = zipfile.ZIP_DEFLATED
                info.create_system = 3
                info.external_attr = (0o100000 | (0o755 if f.name in runs or f.suffix == ".so" else 0o644)) << 16
                z.writestr(info, f.read_bytes())
    print("packaged", zpath, flush=True)
    return zpath


def check_report(folder):
    """The bug report that test_plugin.c made: this version's logs, and no address in them."""
    made = list(folder.glob("*.zip"))
    if len(made) != 1:
        sys.exit(f"bug report: {len(made)} zips")
    with zipfile.ZipFile(made[0]) as z:
        inside = {n: z.read(n).decode("utf-8", "replace") for n in z.namelist()}
    said = "\n".join(inside.values())
    faults = [f"{x} is in it" for x in ("203.0.113", "example.net", "127.0.0.1", "an old line") if x in said]
    faults += [f"no {n}" for n in ("raidersmp.log", "SPR-Recomp-Project/spr.log", "SPR-Recomp-Project/dkb.ini") if n not in inside]
    faults += [f"{p.name} is still there" for p in folder.glob("bug-*")]
    if "peer <address>:5000 at http://<address>/x" not in inside.get("SPR-Recomp-Project/spr.log", ""):
        faults.append("spr.log isn't as it should be")
    if faults:
        sys.exit(f"bug report {sorted(inside)}: " + ", ".join(faults))
    print(f"bug report: {sorted(inside)}, without addresses", flush=True)


def test(zig):
    """Build and run native/tests/test_plugin.c against a fake runtime + seat_with_ca.py."""
    for has, text in ((0, "https://id.infinitymp.dev https://beholder.anarqz.dev anarqz.dev 127.0.0.1 0.0.0.0 1.2.3"), (1, "x.infinitymp.dev"),
                      (1, "http://8.8.8.8:7002"), (1, "https://Play.id.anarqz.dev/")):
        for data in (text.encode(), b"\0\1" + text.encode("utf-16-le"), b"\1" + text.encode("utf-16-le")):
            assert bool(game_server(data)) == bool(has), (text, data)
    assert game_server(b"another textd.infinitymp.dev") and not game_server(b"another textd.infinitymp.dev", True)
    assert game_server(b"https://world.infinitymp.dev", True)
    n_langs, n_keys = check_and_merge_catalogs()
    print(f"catalogs: OK ({n_langs} languages, {n_keys} mod keys)", flush=True)
    target = "windows" if sys.platform == "win32" else "linux"
    core, libs = core_sources(target)
    out = BUILD / "tests" / ("test_plugin.exe" if target == "windows" else "test_plugin")
    out.parent.mkdir(parents=True, exist_ok=True)
    tests = [HERE / "tests" / "test_plugin.c"]
    cmd = [zig, "cc", "-O1", "-g", *WARN, *INCLUDE, *PRODUCT, "-DRAIDERSMP_TESTING",
           f'-D{ENV}_VERSION="{version()}"', "-o", out, *tests,
           *[SRC / s for s in SOURCES], *core]
    if target == "linux":
        cmd += ["-D_GNU_SOURCE="]
    run(cmd + libs)

    with tempfile.TemporaryDirectory() as tmp, tempfile.TemporaryDirectory() as side:
        portfile = pathlib.Path(side) / "port-seat"
        seat = subprocess.Popen(
            [sys.executable, "-I", str(HERE / "tests" / "seat_with_ca.py"),
             str(modcore.TESTS / "fake_seat.py"), str(portfile)]
        )
        try:
            modcore.wait_portfile(portfile, seat, "fake_seat.py")
            env = dict(os.environ, NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", TEMP=tmp, TMP=tmp, TMPDIR=tmp)
            # never the real Infinity, nor the accounts of whoever runs this
            env.update(INFINITY_ACCOUNTS_DIR=str(pathlib.Path(tmp) / "accounts"), INFINITY_IDENTITY="http://127.0.0.1:9",
                       INFINITY_BEHOLDER="http://127.0.0.1:9", INFINITY_RECORDS="http://127.0.0.1:9")
            env.pop("INFINITY_PLAY", None)
            env.pop("RAIDERSMP_DIRECTORY", None)
            env.pop("RAIDERSMP_UPDATE_API", None)
            env.pop("RAIDERSMP_DATA_DIR", None)
            env.pop("RAIDERSMP_SEAT", None)
            env.pop("RAIDERSMP_PIN_NAME", None)
            env.pop("RAIDERSMP_PIN", None)
            env.pop("RAIDERSMP_SERVER", None)
            game = pathlib.Path(tmp) / "game"
            mod, logs = game / "mods" / MOD_ID, game / "logs"
            mod.mkdir(parents=True)
            logs.mkdir()
            ours = f"{MOD_NAME} {version()} on SPR-Recomp-Project 0.1.0, game 1.1.0\n"
            (logs / "spr.log").write_text(ours + "peer 203.0.113.7:5000 at http://play.example.net:7000/x\n", encoding="utf-8")
            (logs / "spr.1.log").write_text(ours.replace(version(), "0.3.0") + "an old line\n", encoding="utf-8")
            (game / "dkb.ini").write_text("directory=https://play.example.net\n", encoding="utf-8")
            r = subprocess.run([str(out), str(mod), str(portfile)], env=env)
            if r.returncode != 0:
                sys.exit(r.returncode)
            check_report(mod)
        finally:
            seat.kill()
            seat.wait()

    # The same program with the real library, on this mod's server and a whole Infinity on this computer
    library = build_library(zig, target)
    exe = ".exe" if target == "windows" else ""
    builds = ROOT / "rust" / "target"
    for cwd, package in ((SDK, "infinity-dev"), (ROOT / "rust", "raidersmp-server")):
        cmd = ["cargo", "build", "--locked", "-p", package, "--target-dir", str(builds)]
        print("+", " ".join(cmd), flush=True)
        subprocess.run(cmd, check=True, cwd=cwd)
    sys.path.insert(0, str(HERE / "tests"))
    import online
    online.run(out, library, builds / "debug" / f"server{exe}", builds / "debug" / f"infinity-dev{exe}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--target", choices=["windows", "linux", "all"], default="all")
    ap.add_argument("--package", action="store_true")
    ap.add_argument("--install", metavar="GAMEDIR")
    ap.add_argument("--debug", action="store_true")
    ap.add_argument("--test", action="store_true")
    ap.add_argument("--zig")
    a = ap.parse_args()
    zig = modcore.zig_path(a.zig)
    if a.test:
        test(zig)
        return
    if mod_dir().exists():
        shutil.rmtree(mod_dir())
    for t in (["windows", "linux"] if a.target == "all" else [a.target]):
        build(zig, t, a.debug)
        build_updater(zig, t)
        shutil.copy2(build_library(zig, t), mod_dir() / LIBRARY[t][1])
    library_licenses(mod_dir() / "infinity-licenses.txt")
    write_manifest()
    copy_package()
    if a.package:
        package()
    if a.install:
        dest = pathlib.Path(a.install) / "mods" / MOD_ID
        shutil.copytree(mod_dir(), dest, dirs_exist_ok=True)
        print("installed", dest, flush=True)


if __name__ == "__main__":
    main()
