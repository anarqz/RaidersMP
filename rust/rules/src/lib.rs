// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
//! The game on the shared NPLN engine: RaidersMP's identity ([`PRODUCT`]) and the game's rules ([`Rules`]).
//!
//! Every `GameRules` method has the answer of a game with no rules of its own. Add a method only when the game's
//! traffic shows it needs one, with a `lobby::testkit` test in tests/.

use lobby::value::{Fields, Value};
use lobby::GameRules;

/// RaidersMP's names: seat tickets start with `rdr1.`, the server reads `RAIDERSMP_*` and keeps its files in
/// `raidersmp-data`. Beholder and the Identity Provider know the game as `raidersmp`.
pub const PRODUCT: product::Product = product::Product {
    name: "RaidersMP",
    id: "raidersmp",
    game: "raidersmp",
    ticket_prefix: "rdr1",
    env_prefix: "RAIDERSMP",
    version: env!("CARGO_PKG_VERSION"),
};

/// The game's matchmaking configs, as its program names them (1.1.0): a crew's room, the search for rooms, and the call
/// for help that strangers answer.
pub const ROOM: &str = "spiral_match_config";
pub const SEARCH: &str = "spiral_search_config";
pub const RESCUE: &str = "rescue_match_config";

/// Players of a crew.
const CREW: usize = 4;

/// A mode's config, without the collection it is in.
fn config(mode: &str) -> &str {
    mode.rsplit('/').next().unwrap_or(mode)
}

/// Whether a searched value is the empty one, which takes any.
fn is_any(value: &Value) -> bool {
    matches!(value, Value::Raw(raw) if raw.is_empty())
}

/// The game's rules.
#[derive(Clone, Copy, Debug, Default)]
pub struct Rules;

impl GameRules for Rules {
    fn capacity(&self, mode: &str) -> Option<usize> {
        [ROOM, SEARCH, RESCUE].contains(&config(mode)).then_some(CREW)
    }

    /// A room is found by what the search and the room both say, when they say the same.
    fn search_finds(&self, _config: &str, wanted: &Fields, room: &Fields, players: usize) -> bool {
        players < CREW && wanted.0.iter().all(|(name, value)| is_any(value) || room.get(name).is_none_or(|has| has == value))
    }

    /// A call for help (`is_rescued_player` 1) meets players who answer one, never another call: two callers put
    /// together have nobody helping (2026-12-28, both copies calling were matched).
    fn search_meets(&self, mode: &str, seated: &[Fields], search: &Fields) -> bool {
        let calls = |player: &Fields| player.get("is_rescued_player") == Some(&Value::Int(1));
        config(mode) != RESCUE || !calls(search) || !seated.iter().any(calls)
    }

    /// `cp`: whether it can be joined.
    fn room_open(&self, _mode: &str, meta: &Fields) -> bool {
        meta.get("cp") != Some(&Value::Bool(false))
    }

    /// The crew's room goes on under the member who stays when its host leaves, and that one opens it to recruits again
    /// ("Start accepting recruits again"): the room then takes players by its `cp`, as before.
    fn room_outlives_host(&self, _mode: &str) -> bool {
        true
    }

    fn lobby_kind(&self, mode: &str) -> &'static str {
        if config(mode) == RESCUE { "rescue" } else { "crew" }
    }

    fn room_kind(&self, mode: &str, _attributes: &Fields) -> &'static str {
        self.lobby_kind(mode)
    }

    /// Who called for help (`is_rescued_player` 1 in a call's search) is its `caller`: their own mod tells friends of the
    /// call, the helpers' does not.
    fn member_role(&self, mode: &str, player: &Fields) -> Option<&'static str> {
        (config(mode) == RESCUE && player.get("is_rescued_player") == Some(&Value::Int(1))).then_some("caller")
    }

    /// The public status counts a crew's room by whether it takes recruits now (its `cp`), so that a site tells players
    /// only of rooms they can join: `crew` or `crew-closed`. A call for help, which anybody may answer, is `rescue`.
    fn counted_as(&self, mode: &str, room: Option<(&Fields, bool)>) -> String {
        match (self.lobby_kind(mode), room) {
            ("crew", Some((_, false))) => "crew-closed",
            (kind, _) => kind,
        }
        .to_string()
    }

    // The game's flow is still being learned.
    fn traces_documents(&self, _mode: &str) -> bool {
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_are_consistent() {
        assert_eq!(PRODUCT.version, include_str!("../../../VERSION").trim());
        assert!(PRODUCT.game.len() <= 24 && PRODUCT.game.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit()));
    }

    #[test]
    fn a_crew_is_four() {
        let of = |mode: &str| Rules.capacity(&format!("tenants/current/matchmakingConfigs/{mode}"));
        assert_eq!((of(ROOM), of(RESCUE), of("something_config")), (Some(4), Some(4), None));
    }
}
