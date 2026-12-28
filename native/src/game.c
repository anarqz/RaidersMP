// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
// The hooks at addresses of the game itself, for game version 1.1.0. Each is checked against the game first.
#include "net.h"
#include "plat.h"

#include <stdio.h>
#include <string.h>

// main+0x281faa0, void(?, Properties *out, const char *): the room's properties, as the lobby server and the other
// players get them. "user_name" is the nickname in the save data. Only reached through a virtual table.
enum { ROOM_PROPERTIES = 0x281faa0, SET_STRING = 0xb2ee0, KEY_USER_NAME = 0x3fe1efd };
static uint64_t g_main, g_tag_text;

// The Infinity gamertag goes in place of the nickname. The save data keeps its own.
static void ov_room_properties(SprCpu *c) {
    uint64_t out = arg_x(c, 1);
    uint64_t r = g_api->call_original(c);
    char tag[64];
    if (out && g_tag_text && g_cfg.mode == RAIDERSMP_ONLINE && seat_gamertag(tag, sizeof tag)) {
        snprintf(spr_guest_ptr(g_tag_text), sizeof tag, "%s", tag);
        g_api->call(c, g_main + SET_STRING, 3, out, g_main + KEY_USER_NAME, g_tag_text);
    }
    ret_x(c, r);
}

// The key's text at its address, read only where memory is mapped: another version's main may end before it.
static int is_this_version(void) {
    static const char key[] = "user_name";
    const char *at = g_main ? spr_guest_ptr(g_main + KEY_USER_NAME) : NULL;
    return at && plat_mem_readable(at) >= sizeof key && !memcmp(at, key, sizeof key);
}

void game_install(void) {
    g_main = g_api->module_base("main");
    if (!is_this_version()) {
        mod_log("game: not the version these hooks are for; the room shows the save data's nickname");
        return;
    }
    if (SPR_PLUGIN_HAS(g_api, guest_alloc) && g_api->guest_alloc) g_tag_text = g_api->guest_alloc(64);
    int ok = g_tag_text && g_api->override_address(g_main + ROOM_PROPERTIES, ov_room_properties);
    mod_log("game: gamertag as the room's player name: %s", ok ? "on" : "refused");
}