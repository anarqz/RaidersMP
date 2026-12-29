// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
//! RaidersMP's rules on the shared NPLN lobby engine (`lobby::testkit`).

use std::sync::Arc;

use lobby::testkit::*;
use lobby::value::{Fields, Value};
use lobby::wire::Msg;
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

/// The crew's room goes on under the member who stays: once the new host opens it to recruits again, as the game
/// writes it, a player joins (2026-12-28: the Steam Deck's reopened room refused everyone, "not taking players now").
#[test]
fn a_room_takes_recruits_again_after_its_host_left() {
    let w = world(Policy::default());
    let mut ann = sign_in(&w, &dev_ticket("Ann"));
    let (room, _) = create_room_with(&w, &ann, ROOM, &of_version(1));
    join_session(&w, &mut ann);
    let mut bea = sign_in(&w, &dev_ticket("Bea"));
    join_room(&w, &bea, &room).unwrap();
    join_session(&w, &mut bea);
    // Ann, who made the room and hosts it, leaves.
    w.core.connection_closed(ann.gs_conn);
    w.core.connection_closed(ann.conn);
    w.advance(6.0);
    let reopened = Fields::new().with("ebf", Value::Bool(false)).with("ip", Value::Bool(true)).with("cp", Value::Bool(true));
    write(&w, &bea, "docs/__gs/m", reopened, None);
    join_room(&w, &sign_in(&w, &dev_ticket("Cleo")), &room).expect("a recruit joins the reopened room");
}

fn counted(w: &World) -> Vec<(String, usize)> {
    w.core.counted().into_iter().collect()
}

/// The public status counts a crew's room under `crew` while it takes recruits and `crew-closed` while it does not, as
/// the game writes its `cp`, and a call for help under `rescue`: a site tells players only of the ones they can join.
#[test]
fn the_status_counts_rooms_by_whether_anybody_can_join() {
    let w = world(Policy { min_start: 2, gather_secs: 0.0, ..Policy::default() });
    let mut ann = sign_in(&w, &dev_ticket("Ann"));
    create_room_with(&w, &ann, ROOM, &of_version(1));
    join_session(&w, &mut ann);
    assert_eq!(counted(&w), [("crew".to_string(), 1)]);
    let cp = |open: bool| Fields::new().with("ebf", Value::Bool(false)).with("ip", Value::Bool(true)).with("cp", Value::Bool(open));
    write(&w, &ann, "docs/__gs/m", cp(false), None);
    assert_eq!(counted(&w), [("crew-closed".to_string(), 1)], "a raid began, or the host stopped taking recruits");
    write(&w, &ann, "docs/__gs/m", cp(true), None);
    assert_eq!(counted(&w), [("crew".to_string(), 1)]);

    let (mut bea, mut cleo) = (sign_in(&w, &dev_ticket("Bea")), sign_in(&w, &dev_ticket("Cleo")));
    call_for_help(&w, &mut bea, true);
    call_for_help(&w, &mut cleo, false);
    w.advance(1.0);
    assert_eq!(counted(&w), [("crew".to_string(), 1), ("rescue".to_string(), 1)]);
}

/// Each seat's own room says what kind of lobby it is, its state and capacity, and who in a call for help is the one
/// calling, so that player's mod (and only theirs) tells friends of the call.
#[test]
fn a_seat_s_room_says_its_kind_and_who_called_for_help() {
    let w = world(Policy { min_start: 2, gather_secs: 0.0, ..Policy::default() });
    let mut ann = sign_in(&w, &seat_ticket("Ann", "s-ann"));
    let mut bea = sign_in(&w, &seat_ticket("Bea", "s-bea"));
    call_for_help(&w, &mut ann, true);
    call_for_help(&w, &mut bea, false);
    w.advance(1.0);
    let rooms = w.core.seat_rooms();
    let (caller, helper) = (&rooms["s-ann"], &rooms["s-bea"]);
    assert_eq!((caller.kind, caller.capacity, caller.role, caller.ussids.len()), ("rescue", 4, Some("caller"), 2));
    assert_eq!((helper.kind, helper.role, &helper.lobby), ("rescue", None, &caller.lobby));

    let mut cleo = sign_in(&w, &seat_ticket("Cleo", "s-cleo"));
    create_room_with(&w, &cleo, ROOM, &of_version(1));
    join_session(&w, &mut cleo);
    let crew = &w.core.seat_rooms()["s-cleo"];
    assert_eq!((crew.kind, crew.capacity, crew.role, crew.ussids.len()), ("crew", 4, None, 1));
}

fn call_for_help(w: &World, p: &mut Player, calls: bool) {
    let attributes = of_version(1).with("is_rescued_player", Value::Int(calls as i64));
    let player = Msg::new().bytes(1, "tenants/current/users/current").msg(2, &attributes.encode());
    search_with(w, p, RESCUE, &player).unwrap();
}

/// Two calls for help never meet; one who answers joins a caller (2026-12-28: both copies called and were matched).
#[test]
fn a_call_for_help_meets_a_helper_and_never_another_call() {
    let w = world(Policy { min_start: 2, gather_secs: 0.0, ..Policy::default() });
    let (mut ann, mut bea, mut cleo) = (sign_in(&w, &dev_ticket("Ann")), sign_in(&w, &dev_ticket("Bea")), sign_in(&w, &dev_ticket("Cleo")));
    call_for_help(&w, &mut ann, true);
    call_for_help(&w, &mut bea, true);
    w.advance(1.0);
    assert!(assignment(&mut ann).is_none() && assignment(&mut bea).is_none(), "two callers wait for helpers");
    call_for_help(&w, &mut cleo, false);
    w.advance(1.0);
    let (_, members) = assignment(&mut cleo).expect("the helper joins a caller");
    assert_eq!(members.len(), 2);
    assert!(members.contains(&ann.user) != members.contains(&bea.user), "{members:?}");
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
