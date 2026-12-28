// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
//! The RaidersMP server, `server` (`server.exe` on Windows): NobodyPlaysLonelyNow's server program (`npln/rust/server`,
//! which says what its commands are) as RaidersMP, with the game's rules.

use npln_server::Game;

#[tokio::main]
async fn main() {
    let rules = std::sync::Arc::new(raidersmp_rules::Rules);
    npln_server::run_game(raidersmp_rules::PRODUCT, Game::Npln(rules), seat::Options::default()).await
}

#[cfg(test)]
mod tests {
    /// The mod works the players' ids out by itself (native/src/online.c).
    #[test]
    fn a_player_s_id_never_changes() {
        product::install(raidersmp_rules::PRODUCT);
        let start = |name| u64::from_str_radix(&lobby::users::ticket_user_id(name).replace('-', "")[..16], 16).unwrap() & (u64::MAX >> 1);
        assert_eq!((start("RaiderTest"), start("ann")), (0x066b_6b04_7eab_5ae2, 0x2632_ad8a_da9a_535d));
    }
}
