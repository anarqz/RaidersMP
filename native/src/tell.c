// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// What friends read in their launcher about what the player does, and the calls to them, from the room each seat poll
// names (seat.c). The words are this release's own, activity.* and notice.* in infinity-texts.json:
// - activity.crew "In a crew room ({members}/{of})" while the player is in a room and no raid is on, activity.raid while
//   one is, nothing outside a room. The SDK keeps the last one until it is told otherwise, so leaving says so too.
// - notice.rescue when the player calls for help, notice.crew when they open a crew room: once each time, and only on
//   what they did on purpose. Joining somebody's room or answering a call calls nobody.
// The room's kind, state and capacity and the caller's role come from NobodyPlaysLonelyNow 4552983 and later; a room from
// an older server has none of them, and friends then read only that the player plays.
#include "net.h"
#include "seatapi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct TellRoom {
    char lobby[72], kind[16], state[16], role[16];
    uint32_t members, capacity;
} TellRoom;

// The poll's room ("" or no lobby: none). 1: there is one.
static int parse(const char *json, TellRoom *r) {
    memset(r, 0, sizeof *r);
    if (!json || !json[0] || !seatapi_json_str(json, "lobby", r->lobby, sizeof r->lobby) || !r->lobby[0]) return 0;
    seatapi_json_str(json, "kind", r->kind, sizeof r->kind);
    seatapi_json_str(json, "state", r->state, sizeof r->state);
    seatapi_json_str(json, "role", r->role, sizeof r->role);
    long long n = 0;
    if (seatapi_json_int(json, "capacity", &n) && n > 0 && n <= 9999) r->capacity = (uint32_t)n;
    const char *at, *end;
    if (seatapi_json_span(json, "ussids", &at, &end)) {
        for (const char *p = at + 1; p < end;) {   // [1, 2, 3]
            char *next;
            strtoll(p, &next, 10);
            if (next == p) p++;
            else r->members++, p = next;
        }
    }
    return 1;
}

// What friends read for the room (NULL: none) into key, "" for nothing, and numbers; how many numbers.
static uint32_t detail(const TellRoom *r, char *key, size_t cap, NetNumber *n) {
    key[0] = 0;
    if (!r || !r->kind[0]) return 0;
    if (!strcmp(r->state, "playing")) {
        snprintf(key, cap, "raid");
        return 0;
    }
    if (!r->members || !r->capacity) return 0;
    snprintf(key, cap, "crew");
    n[0] = (NetNumber){.value = r->members < 9999 ? r->members : 9999, .name = "members"};
    n[1] = (NetNumber){.value = r->capacity, .name = "of"};
    return 2;
}

// What friends are called for when the player is first seen in this room: their own call for help, or a crew room they
// are alone in, which is one they made (whoever joins a room finds somebody in it). NULL: nothing.
static const char *call_for(const TellRoom *r) {
    if (!strcmp(r->kind, "rescue") && !strcmp(r->role, "caller")) return "rescue";
    if (!strcmp(r->kind, "crew") && r->members == 1) return "crew";
    return NULL;
}

// Only the seat thread comes here.
static char g_lobby[72];                // the room the player was last seen in
static char g_key[16];                  // what friends were last told, "" nothing
static uint32_t g_values[NET_NUMBERS], g_count;
static int g_failed;                    // the last answer that was not taken, for the log once

static void say(const char *key, const NetNumber *n, uint32_t count) {
    int same = !strcmp(key, g_key) && count == g_count;
    for (uint32_t i = 0; same && i < count; i++) same = n[i].value == g_values[i];
    if (same) return;
    int e = net_activity_detail(key[0] ? key : NULL, n, count);
    if (e != INFINITY_OK && e != INFINITY_WAIT) {   // asked again at the next poll
        if (e != g_failed) mod_log("tell: friends weren't told (%d)", e);
        g_failed = e;
        return;
    }
    g_failed = 0;
    snprintf(g_key, sizeof g_key, "%s", key);
    g_count = count;
    for (uint32_t i = 0; i < count; i++) g_values[i] = n[i].value;
}

void tell_room(const char *room) {
    TellRoom r;
    int in = parse(room, &r);
    if (!in) g_lobby[0] = 0;
    else if (strcmp(r.lobby, g_lobby)) {
        snprintf(g_lobby, sizeof g_lobby, "%s", r.lobby);
        const char *call = call_for(&r);
        if (call) mod_log("tell: friends called (%s): %d", call, net_call_friends(call, NULL, 0));
    }
    char key[16];
    NetNumber n[NET_NUMBERS];
    uint32_t count = detail(in ? &r : NULL, key, sizeof key, n);
    say(key, n, count);
}

void tell_nothing(void) {
    g_lobby[0] = 0;
    say("", NULL, 0);
}
