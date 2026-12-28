# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
"""Players with Infinity accounts on this mod's own server, all on this computer: a whole Infinity (infinity-sdk's
infinity-dev, ports 7461 to 7464), the server's seats and lobby on 127.0.0.1, and tests/test_plugin.c as each player with
Infinity's real library. The players are made up, and everything is in one temporary folder.

Run by build_plugin.py --test, which builds the parts.
"""
import http.server
import json
import os
import pathlib
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request

GAME = "raidersmp"
OTHERS = ("slow", "count", "theirs", "alias")   # servers, not lists (Lists)
ONE = ("away", "returns", "moves", "older", "there")   # the players whose list has one official server
# A name, as Infinity lists no server at an address like 127.0.0.1. It is the only one, with a port for each server: not every
# computer knows names under .localhost, so CI has this one in its hosts file, and run() looks for it.
NAME = "http://raidersmp.localhost"
SEAT = NAME + ":7470"


def answers(url, process, seconds=30):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if process.poll() is not None:
            raise RuntimeError(f"it ended with {process.returncode} before {url} answered")
        try:
            with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(url, timeout=2):
                return
        except urllib.error.HTTPError:
            return   # an answer too
        except OSError:
            time.sleep(0.2)
    raise RuntimeError(f"{url} never answered")


class Lists(http.server.BaseHTTPRequestHandler):
    """The network's Beholder, with servers in its list. The server's kind: "late", it can't be read at first; "community", none
    of its servers is official; "typed", it has one more, OTHERS' "count"; "one", it has one official server, and OTHERS' "theirs"
    when that is back. OTHERS are servers in those lists: "slow", official and far away; "count", which only counts who asks it;
    "theirs", a community server with accounts of its own that is away until `back` is set, and keeps which ones it was sent; and
    one in no list, "alias": the official one at another address."""
    at = {}   # where they are

    def log_message(self, *_):
        pass

    def do_GET(self):
        self.answer(None)

    def do_POST(self):
        self.answer(self.rfile.read(int(self.headers.get("content-length") or 0)))

    do_PUT = do_POST
    do_DELETE = do_GET

    def answer(self, body):
        kind = self.server.kind
        self.server.asked += 1
        if kind == "theirs" and body and b'"pin"' in body:
            self.server.sent.append(tuple(json.loads(body).get(k) for k in ("name", "pin")))
        if kind == "count" or (kind == "theirs" and not self.server.back):
            status, said = 503, b"{}"
        elif kind == "slow":
            time.sleep(0.4)
            status, said = 200, b'{"bootId": "b", "name": "slow", "lobbyEndpoint": "x:1", "seatsTotal": 1, "seated": 0, "queued": 0, "lobbies": {}}'
        elif kind in ("theirs", "alias"):
            status, said = self.passed_on(self.server.to, body)
        elif self.path.split("?")[0].endswith("/listings"):
            def item(n, name, official, endpoint):
                return {"id": f"S{n}", "name": name, "region": "test", "version": "1", "players": n, "capacity": 50,
                        "endpoint": endpoint, "official": official, "meta": {}}
            known = kind != "community"
            status, said = 200, json.dumps({"kind": "server", "items": [
                *([item(3, "Far", True, self.at["slow"])] if kind == "" else []),
                *([item(0, "Down, and official", known, NAME + ":9")] if kind != "one" else []),
                *([item(4, "Home", False, self.at["theirs"])] if kind == "one" and self.server.back else []),
                item(1, "Alive", known, SEAT),
                *([item(2, "Counts", False, self.at["count"])] if kind == "typed" else [])]}).encode()
            if kind == "late" and time.monotonic() < self.server.until:
                status, said = 503, b"{}"
        else:
            status, said = self.passed_on("http://127.0.0.1:7462", body)
        self.send_response(status)
        self.send_header("content-type", "application/json")
        self.send_header("content-length", str(len(said)))
        self.end_headers()
        self.wfile.write(said)

    def passed_on(self, to, body):
        headers = {k: v for k, v in self.headers.items() if k.lower() not in ("host", "content-length", "connection")}
        q = urllib.request.Request(to + self.path, body, headers, method=self.command)
        try:
            with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(q, timeout=40) as r:
                return r.status, r.read()
        except urllib.error.HTTPError as e:
            return e.code, e.read()


def ask(url, body=None, bearer=None, method=None):
    """The status and the JSON of an answer."""
    headers = {"content-type": "application/json", **({"authorization": f"Bearer {bearer}"} if bearer else {})}
    q = urllib.request.Request(url, None if body is None else json.dumps(body).encode(), headers, method=method)
    try:
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(q, timeout=20) as r:
            return r.status, json.loads(r.read() or b"{}")
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read() or b"{}")


def passes():
    """What the server takes, as players of 0.2.2 and of other games send it."""
    who = {"name": "Dan", "pin": "246810"}
    status, me = ask("http://127.0.0.1:7461/identity/v1/presence", who)
    assert status == 200, (status, me)

    def seat(body):
        status, v = ask(SEAT + "/seat/v1/sessions", body)
        if status // 100 == 2:
            assert ask(f"{SEAT}/seat/v1/sessions/{v['sessionId']}", None, v["sessionKey"], "DELETE")[0] == 204
        return status, v.get("error", {}).get("code")

    def token(**game):
        status, v = ask("http://127.0.0.1:7461/identity/v1/tokens", {"aud": SEAT, **game}, me["token"])
        assert status == 200, (status, v)
        return {"identityToken": v["token"]}

    assert seat(who) == (201, None), "0.2.2 sends name and key"
    assert seat(token()) == (201, None), "0.2.2's own token names no game"
    assert seat(token(game=GAME)) == (201, None)
    assert seat(token(game="another-game")) == (401, "TOKEN_INVALID"), "a pass for another game"
    print("passes: this game's and 0.2.2's are taken, another game's is not")


def run(player_exe, library, server_exe, dev_exe):
    """Raises when something isn't as it should be."""
    try:
        socket.gethostbyname(NAME[7:])
    except OSError:
        raise RuntimeError(f"this system doesn't know names under .localhost: add \"127.0.0.1 {NAME[7:]}\" to its hosts file") from None
    other = {n for f in pathlib.Path(__file__).parent.glob("*.*") for n in re.findall(r"[\w-]+\.localhost", f.read_text(encoding="utf-8"))} - {NAME[7:]}
    assert not other, f"some computers don't know {other}: another port of {NAME} does it"
    started = []
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        tmp = pathlib.Path(tmp)
        env = dict(os.environ, NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", TEMP=str(tmp), TMP=str(tmp), TMPDIR=str(tmp))
        for name in [n for n in env if n.startswith(("RAIDERSMP_", "INFINITY_"))]:
            del env[name]
        logs = tmp / "logs"
        logs.mkdir()

        def start(name, cmd, cwd=tmp, **more):
            log = open(logs / f"{name}.log", "wb")
            p = subprocess.Popen([str(c) for c in cmd], cwd=cwd, stdout=log, stderr=subprocess.STDOUT, **{"env": env, **more})
            started.append(p)
            return p

        lists = {}
        for kind in ("", "late", "community", "typed", "one", *OTHERS):
            lists[kind] = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Lists)
            lists[kind].kind, lists[kind].until, lists[kind].asked, lists[kind].back = kind, 0, 0, False
            Lists.at[kind], lists[kind].sent = f"{NAME}:{lists[kind].server_port}", []
            threading.Thread(target=lists[kind].serve_forever, daemon=True).start()
        try:
            network = start("network", [dev_exe, "servers", GAME, "Ann", "Bob", "Cid", "Dan", "Moe", "Eve", "Fay", "Gus", "Hal"], stdin=subprocess.PIPE)
            answers("http://127.0.0.1:7461/", network)

            def tell(line):
                network.stdin.write(line.encode() + b"\n")
                network.stdin.flush()

            tell("friends Ann Bob")
            tell("ban Cid")
            data = tmp / "server"
            subprocess.run([str(server_exe), "host", "--public-ip", "127.0.0.1", "--name", "test", "--seat-bind", "127.0.0.1:7470",
                            "--identity", "http://127.0.0.1:7461", "--endpoint", SEAT, "--data", str(data), "--init-only"],
                           check=True, env=env, cwd=tmp, stdout=subprocess.DEVNULL)
            toml = (data / "server.toml").read_text(encoding="utf-8").replace('"0.0.0.0', '"127.0.0.1')
            assert "beholder_url" not in toml, "it would announce itself"
            (data / "test.toml").write_text(toml, encoding="utf-8")
            seat = start("seat", [server_exe, "seat", "test.toml"], cwd=data)
            lobby = start("lobby", [server_exe, "lobby", "test.toml"], cwd=data)
            answers(SEAT + "/seat/v1/status", seat)
            passes()

            # a server with accounts of its own: Rafa accepted its policy once, and it has another one now
            here = pathlib.Path(__file__).resolve().parent
            port = tmp / "port-own"
            own = start("own", [sys.executable, "-I", here / "seat_with_ca.py", here.parents[1] / "npln" / "mod-core" / "tests" / "fake_seat.py", port])
            while not (port.exists() and port.read_text().strip()):
                if own.poll() is not None:
                    raise RuntimeError("the fake server ended")
                time.sleep(0.1)
            own_at = "http://127.0.0.1:" + port.read_text().strip()
            answers(own_at + "/seat/v1/status", own)
            lists["theirs"].to, lists["alias"].to = own_at, SEAT
            for other in OTHERS:   # each of them can be asked by its name, or a test below would prove nothing
                answers(Lists.at[other] + "/seat/v1/status", own)
                assert lists[other].asked, other
                lists[other].asked = 0
            assert ask(own_at + "/test/v1/config", {"enforce": True})[0] == 204

            def play(player, role):
                folder = tmp / f"player-{role}"
                folder.mkdir()
                shutil.copy2(library, folder / library.name)
                me = [player_exe, "online", folder, role, own_at if role in ("policy", "wrong") else SEAT]
                if role not in ("guest", "fresh", "stale", "late", "community", "alone", "again", "lost", "typed", "back", "home", *ONE):
                    return start(role, [dev_exe, "play", player, *me])
                more = {"INFINITY_PLAY": NAME + ":5"} if role in ("fresh", "stale") else {}
                if role == "late":
                    more = {"INFINITY_PLAY": SEAT}
                    lists["late"].until = time.monotonic() + 5
                if role in ("older", "there"):   # an address that the official server had, for a mod built for tests
                    more = {"INFINITY_PLAY": NAME + ":3"}
                if role in ("away", "returns", "back"):
                    more = {"RAIDERSMP_TEST_AT": Lists.at["alias" if role == "back" else "theirs"]}
                if role in ("away", "returns"):
                    assert not lists["theirs"].sent
                    lists["one"].back = lists["theirs"].back = role == "returns"
                kind = lists["one" if role in ONE else role if role in lists else ""]
                return start(role, me, env=dict(env, **more, INFINITY_IDENTITY="http://127.0.0.1:7461", INFINITY_RECORDS="http://127.0.0.1:7464",
                             INFINITY_BEHOLDER="http://127.0.0.1:9" if role in ("alone", "again") else f"http://127.0.0.1:{kind.server_port}",
                             INFINITY_ACCOUNTS_DIR=str(tmp / "infinity-dev" / player.lower())))

            wrong = []
            for together in ([("Ann", "host"), ("Bob", "guest"), ("Moe", "stale"), ("Eve", "late")],
                             [("Cid", "banned"), ("new", "nobody"), ("Dan", "fresh"), ("Eve", "lost"), ("Moe", "typed"), ("Fay", "community"), ("Gus", "alone"), ("Hal", "home")],
                             [("Eve", "again"), ("Moe", "back"), ("Dan", "leaves"), ("new", "policy"), ("new", "wrong")],
                             [("Eve", "away"), ("Moe", "moves"), ("Fay", "older"), ("Gus", "there")], [("Eve", "returns")], [("Bob", "refused")]):
                if ("Bob", "refused") in together:   # this server's own ban
                    key = (data / "keys" / "lobby-tokens.txt").read_text(encoding="utf-8").split()[0]
                    assert ask(SEAT + "/seat/v1/lobby/bans", {"bans": [{"name": "Bob", "reason": "test"}]}, key)[0] // 100 == 2
                playing = [(role, play(player, role)) for player, role in together]
                for role, p in playing:
                    try:
                        if p.wait(timeout=120):
                            wrong.append(role)
                    except subprocess.TimeoutExpired:
                        wrong.append(role)
            for name, p in (("network", network), ("seat", seat), ("lobby", lobby)):
                if p.poll() is not None:
                    wrong.append(name)
            said = {f.stem: f.read_text(encoding="utf-8", errors="replace") for f in logs.glob("*.log")}
            for role in ("host", "guest", "banned", "nobody", "fresh", "leaves", "policy", "wrong", "refused", "stale", "late", "lost", "typed", "again", "back", "home", "community", "alone", *ONE):
                print("".join(line + "\n" for line in said[role].splitlines() if line.startswith(role + ": ")), end="")
            ids = [re.search(r"id ([0-9a-f]{16})", said[r]) for r in ("host", "guest")]
            if not all(ids) or [i[1] for i in ids] != ["2632ad8ada9a535d", "7092f30653755c18"]:   # Ann's and Bob's since 0.1.0
                wrong.append("the players' ids")
            if set(lists["theirs"].sent) != {("Rafa", "222222")}:
                wrong.append(f"the community server that came back was sent {lists['theirs'].sent}")
            if not lists["slow"].asked:
                wrong.append("the far server wasn't measured")
            if lists["count"].asked:   # the server in use is gone, and no page shows the list
                wrong.append("a community server was asked, and not by a page")
            if wrong:
                raise RuntimeError("wrong: " + ", ".join(wrong))
        except Exception:
            for f in [*sorted(logs.glob("*.log")), *sorted(tmp.glob("player-*/raidersmp.log"))]:
                print(f"---- {f.parent.name}/{f.name}\n{f.read_text(encoding='utf-8', errors='replace')[-6000:]}")
            raise
        finally:
            for one in lists.values():
                one.shutdown()
                one.server_close()
            for p in reversed(started):
                if p.poll() is None:
                    p.kill()
                p.wait()
    print("raidersmp online tests: ok")
