#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
"""A player for tools/dev/stack.ps1: a gamertag and PIN at the local Identity Provider, signed in in a folder of its own.

    tools/dev/player.py <folder> <gamertag> <six-digit PIN> [identity, http://127.0.0.1:7999]

Start the game with INFINITY_ACCOUNTS_DIR=<folder>, and with INFINITY_IDENTITY, INFINITY_BEHOLDER and INFINITY_RECORDS at
the local services: without them it asks the real Infinity, as whoever is signed in on this computer. The file is as
infinity-sdk's account.rs writes it (on Windows protected for this Windows user)."""
import ctypes
import json
import pathlib
import re
import sys
import time
import urllib.error
import urllib.request


def ask(url, body):
    request = urllib.request.Request(url, json.dumps(body).encode(), {"Content-Type": "application/json"})
    try:
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request, timeout=10) as r:
            return r.status, json.loads(r.read() or b"{}")
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read() or b"{}")


def store_key(identity):
    h = 0xCBF29CE484222325
    for b in identity.encode():
        h = ((h ^ b) * 0x100000001B3) & (1 << 64) - 1
    return f"{h:016x}"


def protected(data):
    if sys.platform != "win32":
        return data

    class Blob(ctypes.Structure):
        _fields_ = [("len", ctypes.c_uint32), ("data", ctypes.c_void_p)]

    def blob(b):
        return Blob(len(b), ctypes.cast(ctypes.create_string_buffer(b, len(b)), ctypes.c_void_p))

    given, entropy, out = blob(data), blob(b"infinity/accounts/v1"), Blob()
    if not ctypes.windll.crypt32.CryptProtectData(ctypes.byref(given), None, ctypes.byref(entropy), None, None, 1, ctypes.byref(out)):
        raise OSError("Windows could not protect the account file")
    result = ctypes.string_at(out.data, out.len)
    ctypes.windll.kernel32.LocalFree(ctypes.c_void_p(out.data))
    return result


def main():
    if len(sys.argv) not in (4, 5):
        sys.exit(__doc__)
    folder, name, pin = pathlib.Path(sys.argv[1]), sys.argv[2], sys.argv[3]
    identity = sys.argv[4].rstrip("/") if len(sys.argv) == 5 else "http://127.0.0.1:7999"
    if not re.fullmatch(r"http://(127\.0\.0\.1|localhost)(:\d+)?", identity):
        sys.exit("only an Identity Provider on this computer")
    status, said = ask(f"{identity}/identity/v1/profiles", {"name": name, "pin": pin})
    if status // 100 != 2 and said.get("error", {}).get("code", said.get("code")) != "NAME_REGISTERED":
        sys.exit(f"not registered: {status} {said.get('error', said)}")
    status, said = ask(f"{identity}/identity/v1/presence", {"name": name, "pin": pin})
    if status // 100 != 2:
        sys.exit(f"not signed in: {status} {said.get('error', said)}")
    at = f"acct.{store_key(identity)}"
    lines = [f"v=1", f"{at}.origin={identity}", f"{at}.identity=1", f"{at}.name={name}", f"{at}.pin={pin}", f"{at}.updated={int(time.time())}"]
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "accounts.dat").write_bytes(protected(("\n".join(lines) + "\n").encode()))
    print(f"{name} is signed in at {identity}, in {folder}")


if __name__ == "__main__":
    main()
