// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
//! RaidersMP's rules on the shared NPLN lobby engine (`lobby::testkit`).

use std::sync::Arc;

use lobby::testkit::*;
use lobby::value::{Fields, Value};
use lobby::{CoreConfig, Policy};
use raidersmp_rules::{Rules, PRODUCT, RESCUE, ROOM, SEARCH};

fn world(policy: Policy) -> World {
    product::install(PRODUCT);
    World::with_rules(CoreConfig::default(), policy, Arc::new(Rules))
}

fn of_version(hash: i64) -> Fields {
    Fields::new().with("match_hash", Value::Int(hash))
}

#[test]
fn two_players_meet_and_see_each_other_s_documents() {
    let w = world(Policy { min_start: 2, gather_secs: 0.0, ..Policy::default() });
    let mut ann = sign_in(&w, &dev_ticket("Ann"));
    let mut bea = sign_in(&w, &dev_ticket("Bea"));
    search(&w, &mut ann, RESCUE);
    search(&w, &mut bea, RESCUE);
    w.advance(1.0);
    let (hers, members) = assignment(&mut ann).expect("ann's match");
    let (other, _) = assignment(&mut bea).expect("bea's match");
    assert_eq!(hers, other);
    assert!(members.contains(&ann.user) && members.contains(&bea.user));

    assert_ne!(ussid_of(&join_session(&w, &mut ann)), ussid_of(&join_session(&w, &mut bea)));
    write(&w, &ann, "docs/state", Fields::new().with("phase", Value::Int(2)), None);
    assert_eq!(get(&w, &bea, "docs/state").expect("seen by the other").get("phase"), Some(&Value::Int(2)));
}

#[test]
fn a_search_finds_open_rooms_of_the_same_version() {
    let w = world(Policy::default());
    let mut ann = sign_in(&w, &dev_ticket("Ann"));
    let bea = sign_in(&w, &dev_ticket("Bea"));
    let (room, _) = create_room_with(&w, &ann, ROOM, &of_version(1));
    join_session(&w, &mut ann);
    assert_eq!(find_rooms(&w, &bea, SEARCH, &of_version(1)), [room.clone()]);
    assert!(find_rooms(&w, &bea, SEARCH, &of_version(2)).is_empty(), "another version of the game");
    join_room(&w, &bea, &room).unwrap();
}

#[test]
fn a_crew_takes_no_fifth() {
    let w = world(Policy::default());
    let mut ann = sign_in(&w, &dev_ticket("Ann"));
    let (room, _) = create_room_with(&w, &ann, ROOM, &of_version(1));
    join_session(&w, &mut ann);
    for name in ["Bea", "Cleo", "Dina"] {
        join_room(&w, &sign_in(&w, &dev_ticket(name)), &room).unwrap();
    }
    let eve = sign_in(&w, &dev_ticket("Eve"));
    assert!(join_room(&w, &eve, &room).is_err());
    assert!(find_rooms(&w, &eve, SEARCH, &of_version(1)).is_empty());
}
