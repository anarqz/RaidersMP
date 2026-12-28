# RaidersMP

Online multiplayer for SPR-Recomp-Project, through the game's own menus: Infinity accounts, friends, and
community servers listed by Beholder. Part of [InfinityMP](https://github.com/InfinityMP).

Not released yet: two copies of the game meet in a room on one computer, and the work to a first release goes on in
the open.

## Play

1. Install [anarqz's SPR-Recomp-Project](https://github.com/anarqz/SPR-Recomp-Project) from its `plugin-abi` branch, the
   one that loads mods, and set it up with your own copy of the game.
2. Download `raidersmp-mod-<version>.zip` from [Releases](https://github.com/anarqz/RaidersMP/releases) and extract it into
   SPR-Recomp-Project's `mods` folder. Enable RaidersMP in the mods menu.
3. Started from the Infinity Launcher you are signed in already. Without it, sign in once with Discord on the mod's Account page.
   A server with gamertags of its own asks for yours and its PIN there.
4. Go online from the game's own menu.

The mod updates itself (Stable or Alpha channel).

## Host a server

    cp .env.example .env      # set RAIDERSMP_PUBLIC_IP
    docker compose up -d --build

Or take `server` (Linux x86-64, static) or `server.exe` (Windows) from the release's `raidersmp-server-<version>.zip`, or
build `rust/`, and run `server host --public-ip <your IP>`. Use `--beholder`, `--region`, and `--privacy` for a public listing and policy; persistent custom settings (such as `[registry] reserved_names`, `[lobby] ban_enforce`, or `[lobby.policy] join_at_start_secs`) go into `server.local.toml` inside the data directory so `server host` merges them into `server.toml` on every start. `server host --help` lists every option.

## Build

    git submodule update --init
    rustup target add x86_64-unknown-linux-gnu
    cargo install cargo-zigbuild
    python native/build_plugin.py --test
    python native/build_plugin.py --target all --package
    cargo build --release --manifest-path rust/Cargo.toml

Zig 0.15 builds the mod for Windows and Linux from one Windows PC, and Rust builds Infinity's library
([infinity-sdk](https://github.com/InfinityMP/infinity-sdk)) for it. `--test` also has made-up players meet on this mod's
server, with a whole Infinity on your computer. The server is Rust on the shared
[NobodyPlaysLonelyNow](https://github.com/InfinityMP/NobodyPlaysLonelyNow) engine.

## Rules

- No game data in this repository: code only.
- Nothing here contacts the official servers of a platform or a game studio.
- Not affiliated with, endorsed by or connected to the game's platform holder, publisher or developer.

## License

GNU AGPL-3.0-or-later (`LICENSE`). `NOTICE.md` says where the code comes from.

Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow. Its terms are the GNU
AGPL-3.0-or-later plus its `ADDITIONAL-TERMS.md` (in `npln/`). A server you run from this code is under the AGPL: players who
use it over the network must be offered its source.
