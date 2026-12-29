// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
// The players' side of online play: Infinity (net.c, over infinity-sdk/include/infinity.h) and the servers that keep
// name-and-PIN accounts of their own (own.c, over the seat server's API). The seat itself is seat.c's.
#ifndef RAIDERSMP_NET_H
#define RAIDERSMP_NET_H

#include "mod.h"
#include "infinity.h"

#include <stdatomic.h>

// ---- net.c: Infinity
void net_start(void);
void net_stop(void);                    // the game ends
// Infinity's library is loaded while the game runs, and is not there when the player deleted it. Between the two calls
// it stays open. NULL: online play with Infinity isn't possible; then don't release.
Infinity *net_hold(void);
void net_release(void);
void *net_library(void);                // for infinity_load, in each source file that calls it
int net_missing(void);                  // 1: the library is not there
// The player's gamertag, when they are signed in and may play. 0: they are not.
int net_player(char *name, size_t cap);
// A pass for this server, waited for until *stop. INFINITY_OK, or an INFINITY_E_* with why, for the player.
int net_pass(const char *server, char *out, size_t cap, const atomic_int *stop, char *why, size_t why_cap);
void net_playing_on(const char *server);   // friends see it and can follow; NULL: nowhere
void net_friends_wanted(const char *names);   // asks each of these to be friends: "Ann, Bob"
// What friends read the player does (activity.<key> of infinity-texts.json, key NULL: nothing), and a call to all friends
// to where the player is (notice.<key>), as infinity_activity_detail and infinity_call_friends take them. tell.c's.
typedef struct NetNumber {
    uint32_t value;                     // 0 to 9999
    const char *name;                   // "members" for {members}
} NetNumber;
enum { NET_NUMBERS = 4 };
int net_activity_detail(const char *key, const NetNumber *numbers, uint32_t count);
int net_call_friends(const char *key, const NetNumber *numbers, uint32_t count);

// ---- tell.c: the room each seat poll names (its JSON, "" for none) into what friends read and the calls to them. Only
// for a seat on a server that takes Infinity's accounts.
void tell_room(const char *room);
void tell_nothing(void);                // the seat ended: friends read nothing more of it

// One worker for what waits on the network. arg is freed after the job (malloc's, or NULL). 0: not taken.
int net_post(void (*job)(void *arg), void *arg);
int net_post_text(void (*job)(void *arg), const char *text);

// The servers of this game that Beholder lists.
typedef struct NetServer {
    char name[64], region[20], address[256];
    uint32_t players, max_players, official;
    int ms;                             // how far: -1 not known
} NetServer;
enum { NET_SERVERS = 60 };
void net_browse(void);                  // the list, for the mod itself: of its servers only the official ones are asked
uint32_t net_later(uint32_t ms);        // when to try again: that, and up to a quarter more, so that not all do it at once
void net_look(void);                    // a page shows the list: read it again now and then
int net_servers(NetServer *out, int cap, int *failed);   // official ones first, then the nearest
void net_choose(const char *address, int typed);   // the player wants to play there: looks at the server, then takes it
int net_listed(const char *base);       // -1: not in the list; 1: its official server, as the list says; else 0
enum { NET_LIST_NONE /* yet */, NET_LIST_FAILED, NET_LIST_READ };
int net_list(int *officials);           // how the list is, and how many official servers it has
// The server in use didn't answer, more than once. When it is no longer in the list, and the player didn't type it, the
// official one of the list stands in for it.
void net_silent(const char *base);
void net_answered(const char *base);    // it does
void net_apply(void);                   // seat_apply, on the worker

// What the last question to the network or a server came to, for the page that asked. 0: nothing to say.
int net_note(char *text, size_t cap);
void net_note_set(const char *text);    // NULL: gone
// The same about a server that the player was to go to and wasn't taken to. It has the address, for typing it on the
// Account page, so it stays until that page was opened again after it was seen there.
int net_unfollowed(char *text, size_t cap, int seen);
void net_unfollowed_old(void);          // the Account page opens

// ---- own.c: a server's own accounts. They stay in the settings where 0.2.x kept them (acct.<key>.*, and pin_name, pin
// and consent18 for the server in use), so an older version finds them again.
typedef struct OwnAccount {
    char name[17], pin[48];
    int consent;                        // to the server's privacy policy, 18 or older
} OwnAccount;
int own_setting(const char *key, const char *env, char *out, size_t cap);   // the environment, else the mod's settings
int own_setting_set(const char *key, const char *value);
// The player's account on this server, never another server's or Infinity's. 1 with a name.
int own_read(const char *server, OwnAccount *out);
// The server in use into base, "" when there is none yet. Nobody chose one: it is the official one that the list had last;
// this mod took it from the list, or a version before 0.3.2 did or the player typed it there; or it is to stay, as the
// player typed it or a launcher wrote it.
enum { OWN_NOT_CHOSEN, OWN_FIRST /* the mod took it, for want of one */, OWN_BY_LIST, OWN_KEPT };
int own_seat(char *base, size_t cap);
int own_official(const char *base);     // 1: the list calls it official, or did when it was last in it
int own_remember(const char *official);    // 1: it was another one; the list's official server, for a start without the list
// server is the one in use from now on; identity: whose accounts it takes ("" its own).
// how: whose choice it was.
enum { OWN_SAID_LIST, OWN_SAID_TYPED, OWN_SAID_NOBODY /* the mod's own */ };
void own_select(const char *server, const char *identity, int how);
// The same for this session alone, "" ends it: the settings keep the player's server, which is asked first at the next start.
void own_stand_in(const char *server, const char *identity);
int own_standing_in(void);
int own_older_official(const char *base);   // 1: an address that the official server had in an earlier version
void own_follow(const char *server, const char *identity);   // the same, if server still is the one in use
void own_policy_changed(const char *server);   // what the player accepted is out of date: they are asked again
void own_keep(const char *server, const OwnAccount *account);
void own_forget(const char *server);

// For the pages: each starts a job, and own_view says how it goes.
void own_sign_in(const char *server, const char *name, const char *pin, int create);
void own_accept(const char *server);    // the privacy policy that own_view shows
typedef struct OwnView {
    int busy;
    char new_pin[8];                    // of an account that was made now: to be written down
    const char *policy;                 // the server's privacy policy, "" when it has none; NULL: not read yet. Good
                                        // until the next own_view, which only the pages' thread calls
    uint32_t policy_rev;
} OwnView;
void own_view(const char *server, OwnView *out);

typedef struct ModFriend {
    char name[32], game[48], join[64];
    uint32_t state, joinable;           // INFINITY_FRIEND_*
} ModFriend;
int own_friends(const char *server, ModFriend *out, int cap);
enum { MOD_FRIENDS = 200 };
int net_friends(ModFriend *out, int cap);   // net.c: of the account in use, Infinity's or the server's own; with requests
void own_friend(const char *server, const char *name, int add);   // add also accepts; 0 also declines and takes back

// ---- ui_online.c
void ui_online_pages(const SprUiBuilder *b, int friends);
void ui_friends_badge(void);

#endif
