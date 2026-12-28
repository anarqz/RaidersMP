// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
// Servers that keep name-and-PIN accounts of their own: signing in, the server's privacy policy, and friends there. Such
// an account is for that one server, and its PIN is never sent to another one.
//
// The settings are those of 0.2.x: what is in use as seat, identity, pin_name, pin and consent18; and what is kept for
// each place that has accounts (a server, or an Identity service) as acct.<key>.server, .name, .pin, .consent and
// .discord, with the keys in acct.list.
#include "net.h"
#include "plat.h"
#include "seatapi.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int own_setting(const char *key, const char *env, char *out, size_t cap) {
    out[0] = 0;
    if (env && plat_getenv(env, out, cap) && out[0]) return 1;
    if (key && g_api && SPR_PLUGIN_HAS(g_api, setting_get) && g_api->setting_get && g_api->setting_get(key, out, cap) && out[0])
        return 1;
    out[0] = 0;
    return 0;
}

int own_setting_set(const char *key, const char *value) {
    if (value && !*value) value = NULL;
    if (g_api && SPR_PLUGIN_HAS(g_api, setting_set) && g_api->setting_set && g_api->setting_set(key, value)) return 1;
    mod_log("settings: %s could not be written", key);
    return 0;
}

// ---- what is kept
static PlatLock g_kept = PLAT_LOCK_INIT;   // one at a time: the pages, the worker and the seat's thread all come here
static int same(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return *a == *b;
}

static uint64_t slot_of(const char *origin) {
    uint64_t h = 1469598103934665603ull;   // FNV-1a, as 0.2.x
    for (const char *p = origin; *p; p++) h = (h ^ (uint64_t)(unsigned char)tolower((unsigned char)*p)) * 1099511628211ull;
    return h;
}
static void slot_get(uint64_t slot, const char *field, char *out, size_t cap) {
    char key[48];
    snprintf(key, sizeof key, "acct.%016" PRIx64 ".%s", slot, field);
    own_setting(key, NULL, out, cap);
}
static void slot_put(uint64_t slot, const char *field, const char *value) {
    char key[48];
    snprintf(key, sizeof key, "acct.%016" PRIx64 ".%s", slot, field);
    own_setting_set(key, value);
}

static int slot_read(uint64_t slot, OwnAccount *a) {
    char consent[8];
    memset(a, 0, sizeof *a);
    slot_get(slot, "name", a->name, sizeof a->name);
    slot_get(slot, "pin", a->pin, sizeof a->pin);
    slot_get(slot, "consent", consent, sizeof consent);
    a->consent = !strcmp(consent, "1");
    if (!seatapi_name_ok(a->name)) memset(a, 0, sizeof *a);
    if (!seatapi_pin_ok(a->pin)) a->pin[0] = 0;
    return a->name[0] != 0;
}

// The account of this place, and its slot: the one of its address. But the official server may have had another address,
// under which its accounts are then: the one that the list had last, those that it had in earlier versions, as finished keys, or
// those that this version saw since (`official_slots`, "key,key,..."); and the other way round, while the player still is
// at an older address. A slot of another server that is in the list too is never looked at.
// An own slot with a server and no name is a mark: the player signed out there, and nothing is looked for. The same for the
// address that the list had last, for as long as the server's next one has no slot.
enum { OLDER_LISTED = 8, OLDER = 3 + OLDER_LISTED };
// The keys (slot_of) of the addresses that this mod's official server had in earlier versions: none so far (0). When it
// moves, its old address goes here, and its players stay signed in.
#ifdef RAIDERSMP_TESTING
static const uint64_t kOlder[] = {0xce5c64ee9b247a1cull, 0x55da767b3da7e096ull,   // made up: tests/test_plugin.c
    0x56932f12d0e61906ull};   // http://raidersmp.localhost:3
#else
static const uint64_t kOlder[2] = {0};
#endif
int own_older_official(const char *base) {
    const uint64_t key = slot_of(base);
    for (size_t i = 0; i < sizeof kOlder / sizeof kOlder[0]; i++)
        if (key == kOlder[i]) return 1;
    return 0;
}
static int signed_out(uint64_t slot) {
    char server[300], name[64];
    slot_get(slot, "server", server, sizeof server);
    slot_get(slot, "name", name, sizeof name);
    return server[0] && !name[0];
}
static uint64_t official_slot(int i) {   // i below OLDER; 0: none
    char v[300];
    if (i && i < 3) return kOlder[i - 1];
    if (!own_setting(i ? "official_slots" : "official", NULL, v, sizeof v)) return 0;
    if (!i) return slot_of(v);
    return strlen(v) >= (size_t)(i - 3) * 17 + 16 ? strtoull(v + (i - 3) * 17, NULL, 16) : 0;
}
static int official_place(const char *origin, int listed) {   // now, or at an older address that isn't in the list
    int official = listed > 0;
    for (int k = 0; k < OLDER && listed < 0 && !official; k++) official = official_slot(k) == slot_of(origin);
    return official;
}
static int slot_older(const char *origin, int i, uint64_t *slot, OwnAccount *a) {   // 1: an account is there
    char v[300];
    const int listed = net_listed(origin);
    memset(a, 0, sizeof *a);
    *slot = official_slot(i);
    if (!*slot || *slot == slot_of(origin) || !official_place(origin, listed)) return 0;
    slot_get(*slot, "server", v, sizeof v);
    if (!v[0] || seatapi_is_identity(v)) return 0;
    const int theirs = net_listed(v);
    return (theirs < 0 || (theirs > 0 && listed < 0)) && slot_read(*slot, a);
}
static uint64_t slot_find(const char *origin, OwnAccount *a) {
    const uint64_t mine = slot_of(origin);
    uint64_t slot;
    if (slot_read(mine, a)) return mine;
    const int none = signed_out(mine) || signed_out(official_slot(0));
    for (int i = 0; i < OLDER && !none; i++)
        if (slot_older(origin, i, &slot, a)) return slot;
    memset(a, 0, sizeof *a);
    return mine;
}

// acct.list = "key,key,...": the settings can't be listed.
static void list_set(uint64_t slot, int on) {
    enum { MOST = 16 };
    char mine[20], list[MOST * 17 + 1], next[sizeof list] = "";
    snprintf(mine, sizeof mine, "%016" PRIx64, slot);
    size_t n = 0;
    int count = 0;
    own_setting("acct.list", NULL, list, sizeof list);
    for (char *t = list, *end; t && *t; t = end) {
        end = strchr(t, ',');
        if (end) *end++ = 0;
        if (strlen(t) != 16 || !strcmp(t, mine) || count == MOST) continue;
        n += (size_t)snprintf(next + n, sizeof next - n, "%s%s", n ? "," : "", t);
        count++;
    }
    if (on && count < MOST) snprintf(next + n, sizeof next - n, "%s%s", n ? "," : "", mine);
    own_setting_set("acct.list", next);
}
static void slot_write(uint64_t slot, const char *origin, int identity, const OwnAccount *a) {
    char server[300];
    list_set(slot, a->name[0] != 0);
    snprintf(server, sizeof server, "%s%s", origin, identity ? SEATAPI_IDENTITY_TAG : "");
    slot_put(slot, "server", a->name[0] ? server : NULL);
    slot_put(slot, "name", a->name);
    slot_put(slot, "pin", a->pin);
    slot_put(slot, "consent", a->name[0] ? (a->consent ? "1" : "0") : NULL);
    if (a->name[0]) return;
    static const char *const more[] = {"discord", "privacy"};   // 0.2.x's
    for (int i = 0; i < 2; i++) {
        char v[80];
        slot_get(slot, more[i], v, sizeof v);
        if (v[0]) slot_put(slot, more[i], NULL);
    }
}

// Where the account in use belongs to: 1, and its address. identity: it is no server's own.
static int in_use(char *origin, size_t cap, int *identity) {
    char v[256];
    *identity = own_setting("identity", NULL, v, sizeof v);
    if (!*identity && !own_setting("seat", NULL, v, sizeof v)) return 0;
    return seatapi_base(v, origin, cap);
}
static void in_use_read(OwnAccount *a) {
    char v[8];
    memset(a, 0, sizeof *a);
    own_setting("pin_name", NULL, a->name, sizeof a->name);
    own_setting("pin", NULL, a->pin, sizeof a->pin);
    a->consent = own_setting("consent18", NULL, v, sizeof v) && !strcmp(v, "1");
}
static void in_use_write(const OwnAccount *a, const char *server) {   // server: whose it is, NULL for an Identity's
    own_setting_set("pin_server", a->name[0] ? server : NULL);
    own_setting_set("pin_name", a->name);
    own_setting_set("pin", a->pin);
    own_setting_set("consent18", a->consent ? "1" : "0");
}

static int in_slot_of_another(uint64_t slot, const char *base, const OwnAccount *a) {
    OwnAccount kept;
    char v[300];
    slot_get(slot, "server", v, sizeof v);
    const int r = !same(v, base) && slot_read(slot, &kept) && same(kept.name, a->name) && !strcmp(kept.pin, a->pin);
    memset(&kept, 0, sizeof kept);
    return r;
}
// A launcher may have written another server as `seat`, and nothing else: the account in use is still the one of the server
// before, and its PIN is for that one alone. It is known by its slot, and by `pin_server`, which 0.3.2 notes beside it.
static void in_use_check(void) {
    char base[256], v[300], list[16 * 17 + 1];
    int identity, others = 0;
    OwnAccount a, mine;
    if (!in_use(base, sizeof base, &identity) || identity) return;
    in_use_read(&a);
    slot_find(base, &mine);
    if (a.pin[0] && (!same(mine.name, a.name) || strcmp(mine.pin, a.pin))) {
        if (own_setting("pin_server", NULL, v, sizeof v) && !same(v, base)) others = in_slot_of_another(slot_of(v), base, &a);
        own_setting("acct.list", NULL, list, sizeof list);
        for (size_t i = 0, n = strlen(list); i + 16 <= n && !others; i += 17) others = in_slot_of_another(strtoull(list + i, NULL, 16), base, &a);
        if (others) {
            mod_log("own account: the one in use is another server's");
            in_use_write(&mine, base);
        }
    }
    memset(&a, 0, sizeof a), memset(&mine, 0, sizeof mine);
}

static int kept_read(const char *server, OwnAccount *a) {
    char base[256], origin[256], v[8];
    int identity;
    memset(a, 0, sizeof *a);
    if (!seatapi_base(server, base, sizeof base)) return 0;
    in_use_check();
    if (in_use(origin, sizeof origin, &identity) && !identity && same(origin, base)) {
        in_use_read(a);
        if (!seatapi_name_ok(a->name)) memset(a, 0, sizeof *a);
        if (!seatapi_pin_ok(a->pin)) a->pin[0] = 0;
    }
    if (!a->name[0]) slot_find(base, a);
    char name[64], pin[SEATAPI_SECRET_MAX + 1];   // a developer's
    if (own_setting(NULL, "RAIDERSMP_PIN_NAME", name, sizeof name) && seatapi_name_ok(name)) {
        if (!same(name, a->name)) memset(a, 0, sizeof *a);
        snprintf(a->name, sizeof a->name, "%s", name);
        if (own_setting(NULL, "RAIDERSMP_PIN", pin, sizeof pin) && seatapi_pin_ok(pin)) snprintf(a->pin, sizeof a->pin, "%s", pin);
    }
    if (plat_getenv("RAIDERSMP_CONSENT18", v, sizeof v) && !strcmp(v, "1")) a->consent = 1;
    return a->name[0] != 0;
}

int own_read(const char *server, OwnAccount *a) {
    plat_lock(&g_kept);
    int r = kept_read(server, a);
    plat_unlock(&g_kept);
    return r;
}

static void kept_write(const char *server, const OwnAccount *a) {
    char base[256], origin[256];
    int identity;
    if (!seatapi_base(server, base, sizeof base)) return;
    slot_write(slot_of(base), base, 0, a);
    if (in_use(origin, sizeof origin, &identity) && !identity && same(origin, base)) in_use_write(a, base);
}

void own_keep(const char *server, const OwnAccount *a) {
    plat_lock(&g_kept);
    kept_write(server, a);
    plat_unlock(&g_kept);
}

// Signed out: this account goes from every slot where it would be found again, by this version or by one before. What stays
// in the official server's older slots is another player's, or that of a server which is in the list too: a mark (above)
// keeps it from being signed in by itself, also when that one leaves the list. Signing in ends that.
void own_forget(const char *server) {
    const OwnAccount none = {0};
    OwnAccount a, was;
    char base[256];
    if (!seatapi_base(server, base, sizeof base)) return;
    plat_lock(&g_kept);
    kept_read(server, &was);
    if (was.name[0]) {
        int left = 0;
        uint64_t slot;
        kept_write(server, &none);
        for (int i = 0; i < OLDER; i++) {
            if (slot_older(base, i, &slot, &a) && same(a.name, was.name)) slot_write(slot, base, 0, &none);
            left |= slot && slot != slot_of(base) && slot_read(slot, &a);
        }
        if (left && official_place(base, net_listed(base))) slot_put(slot_of(base), "server", base);
    }
    plat_unlock(&g_kept);
    memset(&a, 0, sizeof a), memset(&was, 0, sizeof was);
}

// An address of the player's own network, or of this PC. Infinity's list never has one, so nothing takes its place by
// itself, not even when an earlier version didn't note who chose it.
static int own_network(const char *base) {
    char host[256];
    const char *p = strstr(base, "://");
    p = p ? p + 3 : base;
    if (*p == '[') {
        unsigned first = 0;
        return !strncmp(p, "[::1]", 5) || (sscanf(p + 1, "%4x", &first) == 1 && ((first & 0xfe00) == 0xfc00 || (first & 0xffc0) == 0xfe80));
    }
    size_t n = 0;
    for (; p[n] && !strchr(":/", p[n]) && n + 1 < sizeof host; n++) host[n] = (char)tolower((unsigned char)p[n]);
    host[n] = 0;
    if (!strchr(host, '.') || (n > 6 && !strcmp(host + n - 6, ".local"))) return 1;   // localhost too
    unsigned a, b, c, d;
    char more;
    if (sscanf(host, "%3u.%3u.%3u.%3u%c", &a, &b, &c, &d, &more) != 4) return 0;
    return a == 10 || a == 127 || (a == 172 && b / 16 == 1) || (a == 192 && b == 168) || (a == 169 && b == 254);
}

// ---- the server in use: `seat`, else the official one that the list had last, `official`. Beside them, new in 0.3.2,
// `seat_by` is "list <address>", "typed <address>" or, when nobody chose it, "first <address>" for what this mod wrote as seat
// (another address there is a launcher's). While that server is gone another one may stand in, which no setting tells.
static char g_stand_in[256];
int own_standing_in(void) {
    plat_lock(&g_kept);
    const int r = g_stand_in[0] != 0;
    plat_unlock(&g_kept);
    return r;
}
void own_stand_in(const char *server, const char *identity) {
    (void)identity;   // seat.c asks the server itself
    plat_lock(&g_kept);
    if (!seatapi_base(server, g_stand_in, sizeof g_stand_in)) g_stand_in[0] = 0;
    plat_unlock(&g_kept);
}
static int current(char *base, size_t cap) {
    char v[256], by[300];
    if (own_setting(NULL, "RAIDERSMP_SEAT", v, sizeof v)) {   // a developer's
        if (!seatapi_base(v, base, cap)) base[0] = 0;
        return OWN_KEPT;
    }
    if (g_stand_in[0]) {
        snprintf(base, cap, "%s", g_stand_in);
        return OWN_BY_LIST;
    }
    if (own_setting("seat", NULL, v, sizeof v) && seatapi_base(v, base, cap)) {
        if (own_network(base)) return OWN_KEPT;
        if (!own_setting("seat_by", NULL, by, sizeof by)) return OWN_BY_LIST;
        const char *at = strchr(by, ' ');
        return !at || !same(at + 1, base) || !strncmp(by, "typed ", 6) ? OWN_KEPT : strncmp(by, "first ", 6) ? OWN_BY_LIST : OWN_FIRST;
    }
    if (!own_setting("official", NULL, v, sizeof v) || !seatapi_base(v, base, cap)) base[0] = 0;
    return OWN_NOT_CHOSEN;
}

int own_seat(char *base, size_t cap) {
    plat_lock(&g_kept);
    const int r = current(base, cap);
    plat_unlock(&g_kept);
    return r;
}

int own_official(const char *base) {
    char was[256];
    const int listed = net_listed(base);
    return listed < 0 ? own_setting("official", NULL, was, sizeof was) && same(base, was) : listed;
}

int own_remember(const char *official) {
    char was[256];
    int news = 0;
    OwnAccount a;
    plat_lock(&g_kept);
    if (!own_setting("official", NULL, was, sizeof was) || !same(was, official)) {
        // it has another address now: its account goes with it, and stays where it was too; or that nobody is signed in
        const uint64_t mine = slot_of(official);
        if (slot_find(official, &a) != mine) slot_write(mine, official, 0, &a);
        else if (!a.name[0] && was[0] && signed_out(slot_of(was))) slot_put(mine, "server", official);
        char origin[256];
        OwnAccount used;
        int identity;
        in_use_read(&used);   // what an older version reads
        if (a.name[0] && !used.name[0] && in_use(origin, sizeof origin, &identity) && !identity && same(origin, official)) in_use_write(&a, official);
        memset(&a, 0, sizeof a), memset(&used, 0, sizeof used);
        char key[20], list[OLDER_LISTED * 17 + 1], next[sizeof list + 20];
        snprintf(key, sizeof key, "%016" PRIx64, slot_of(was));
        own_setting("official_slots", NULL, list, sizeof list);
        if (was[0] && !strstr(list, key)) {   // the newest first
            snprintf(next, sizeof next, "%s%s%s", key, list[0] ? "," : "", list);
            next[OLDER_LISTED * 17 - 1] = 0;
            own_setting_set("official_slots", next);
        }
        own_setting_set("official", official);
        news = 1;
    }
    plat_unlock(&g_kept);
    return news;
}

static void chosen_by(const char *base, int how) {
    char by[300];
    snprintf(by, sizeof by, "%s %s", how == OWN_SAID_TYPED ? "typed" : how == OWN_SAID_LIST ? "list" : "first", base);
    own_setting_set("seat_by", by);
}

static void kept_select(const char *server, const char *identity) {
    char was[256] = "", now[256], base[256];
    int was_identity = 0;
    OwnAccount a;
    if (!seatapi_base(server, base, sizeof base) || !seatapi_base(identity[0] ? identity : server, now, sizeof now)) return;
    in_use_check();
    int had = in_use(was, sizeof was, &was_identity);
    if (!had || !same(was, now) || was_identity != (identity[0] != 0)) {
        OwnAccount kept;
        in_use_read(&a);
        char discord[8];
        if (had && a.name[0] && !slot_read(slot_of(was), &kept)) {
            slot_write(slot_of(was), was, was_identity, &a);
            own_setting("pin_discord", NULL, discord, sizeof discord);
            slot_put(slot_of(was), "discord", discord);
        }
        // what an older version reads of the account in use is this place's from here on, or nobody's
        const uint64_t slot = slot_find(now, &a);
        in_use_write(&a, identity[0] ? NULL : base);
        own_setting_set("identity", identity[0] ? now : NULL);
        own_setting_set("identity_name", NULL);
        slot_get(slot, "discord", discord, sizeof discord);
        own_setting_set("pin_discord", discord);
        memset(&kept, 0, sizeof kept);
    }
    memset(&a, 0, sizeof a);
    if (!own_setting("seat", NULL, was, sizeof was)) chosen_by(base, OWN_SAID_NOBODY);
    own_setting_set("seat", base);
}

void own_select(const char *server, const char *identity, int how) {
    char base[256], was[256];
    if (!seatapi_base(server, base, sizeof base)) return;
    plat_lock(&g_kept);
    g_stand_in[0] = 0;
    const int new = current(was, sizeof was) == OWN_NOT_CHOSEN || !same(was, base);
    kept_select(server, identity);
    if (new || how == OWN_SAID_TYPED) chosen_by(base, how);   // else it stays whose choice it was
    plat_unlock(&g_kept);
}

void own_follow(const char *server, const char *identity) {
    char v[8], base[256];
    plat_lock(&g_kept);
    current(base, sizeof base);
    if (!own_setting(NULL, "RAIDERSMP_SEAT", v, sizeof v) && !g_stand_in[0] && !strcmp(base, server)) kept_select(server, identity);
    plat_unlock(&g_kept);
}

// ---- signing in, on the worker
static PlatLock g_lock = PLAT_LOCK_INIT;
static atomic_int g_busy;
static char g_new_pin[8], g_new_pin_of[256];
static char g_policy[SEATAPI_PRIVACY_VERSION_MAX + 1], g_policy_of[256], *g_policy_text;   // what the page shows, of g_policy_of
static char g_new_policy[sizeof g_policy], g_new_policy_of[256], *g_new_policy_text;       // read since: own_view takes it
static uint32_t g_policy_rev;
static uint64_t g_policy_at;           // when it was last asked for
static ModFriend g_friends[128];
static int g_nfriends;
static char g_friends_of[256];
static uint64_t g_friends_at;

typedef struct Ask { char server[256], name[17], pin[48]; int act; } Ask;
enum { ASK_SIGN_IN, ASK_CREATE, ASK_ACCEPT, ASK_POLICY, ASK_FRIENDS, ASK_ADD, ASK_REMOVE };

static void say_refused(const SeatApiResult *r) {
    const char *text = r->message[0] ? r->message : r->code;
    if (!r->status) text = mod_tr(K("raidersmp.own.offline", "The server doesn't answer. Check your connection."));
    else if (!strcmp(r->code, "PIN_WRONG")) text = mod_tr(K("raidersmp.own.pin_wrong", "Wrong PIN."));
    else if (!strcmp(r->code, "PROFILE_NOT_FOUND")) text = mod_tr(K("raidersmp.own.no_such", "No such gamertag here."));
    else if (!strcmp(r->code, "NAME_REGISTERED") || !strcmp(r->code, "NAME_RESERVED"))
        text = mod_tr(K("raidersmp.own.taken", "That gamertag is taken. Pick another."));
    net_note_set(text);
    mod_log("own account: refused (%d %s)", r->status, r->code);
}

static void read_policy(const char *server) {
    enum { MOST = 128 * 1024 };
    char *text = calloc(1, MOST);
    SeatApiPrivacy p;
    memset(&p, 0, sizeof p);
    SeatApiResult r = {0};
    if (text) r = seatapi_privacy_get(server, text, MOST, &p);
    if (!text || (r.status != 200 && r.status != 404)) {   // asked again when the page is built again
        free(text);
        return;
    }
    if (r.status == 404) text[0] = 0;
    plat_lock(&g_lock);
    free(g_new_policy_text);
    g_new_policy_text = text;
    snprintf(g_new_policy, sizeof g_new_policy, "%s", p.version);
    snprintf(g_new_policy_of, sizeof g_new_policy_of, "%s", server);
    plat_unlock(&g_lock);
}

void own_policy_changed(const char *server) {
    OwnAccount a;
    plat_lock(&g_kept);
    if (kept_read(server, &a)) {
        a.consent = 0;
        kept_write(server, &a);
    }
    plat_unlock(&g_kept);
    memset(&a, 0, sizeof a);
    plat_lock(&g_lock);
    if (!strcmp(g_policy_of, server)) g_policy_of[0] = 0;   // read again; its text stays until own_view has another
    plat_unlock(&g_lock);
}

static void sign_in(const Ask *q) {
    char pin[SEATAPI_PIN_LEN + 1] = "";
    OwnAccount a, before;
    memset(&a, 0, sizeof a);
    own_read(q->server, &before);
    snprintf(a.name, sizeof a.name, "%s", q->name);
    snprintf(a.pin, sizeof a.pin, "%s", q->pin);
    if (q->act == ASK_CREATE) {
        SeatApiResult r = seatapi_register_with(q->server, q->name, q->pin[0] ? q->pin : NULL, pin);
        if (r.status / 100 != 2 || !seatapi_pin_ok(pin)) {
            say_refused(&r);
            return;
        }
        snprintf(a.pin, sizeof a.pin, "%s", pin);
        plat_lock(&g_lock);
        snprintf(g_new_pin, sizeof g_new_pin, "%s", pin);
        snprintf(g_new_pin_of, sizeof g_new_pin_of, "%s", q->server);
        plat_unlock(&g_lock);
    }
    SeatApiPresence p;
    SeatApiResult r = seatapi_sign_in(q->server, a.name, a.pin, &p);
    if (r.status == 404 && !strcmp(r.code, "PROFILE_NOT_FOUND") && q->act != ASK_CREATE && same(before.name, a.name) && !strcmp(before.pin, a.pin)) {
        r = seatapi_restore(q->server, a.name, a.pin);   // it lapsed, and it is theirs
        if (r.status / 100 == 2) r = seatapi_sign_in(q->server, a.name, a.pin, &p);
    }
    if (r.status / 100 != 2) {
        if (q->act == ASK_CREATE) own_keep(q->server, &a);   // it is made: never lose its PIN
        say_refused(&r);
        return;
    }
    if (p.name[0]) snprintf(a.name, sizeof a.name, "%s", p.name);
    a.consent = p.privacy_known ? p.privacy_accepted : (same(before.name, a.name) && before.consent);
    seatapi_presence_end(q->server, p.token);
    own_keep(q->server, &a);
    net_note_set(NULL);
    mod_log("own account: %s on %s", a.name, q->server);
    memset(&a, 0, sizeof a), memset(&before, 0, sizeof before), memset(&p, 0, sizeof p);
}

static void accept_policy(const Ask *q) {
    OwnAccount a;
    SeatApiPresence p;
    char version[sizeof g_policy];
    if (!own_read(q->server, &a) || !a.pin[0]) return;
    plat_lock(&g_lock);
    snprintf(version, sizeof version, "%s", !strcmp(g_policy_of, q->server) ? g_policy : "");
    plat_unlock(&g_lock);
    SeatApiResult r = seatapi_sign_in(q->server, a.name, a.pin, &p);
    if (r.status / 100 == 2) {
        if (version[0]) r = seatapi_privacy_put(q->server, p.token, 1, version);
        if (r.status == 404) r.status = 204;   // a server that keeps no consent: it is kept here
        if (r.status == 409) read_policy(q->server);   // it changed: the player reads the new one first
        seatapi_presence_end(q->server, p.token);
    }
    if (r.status / 100 == 2) {
        a.consent = 1;
        own_keep(q->server, &a);
        net_note_set(NULL);
    } else {
        say_refused(&r);
    }
    memset(&a, 0, sizeof a), memset(&p, 0, sizeof p);
}

static uint32_t friend_state(const char *state) {
    return !strcmp(state, "playing") ? INFINITY_FRIEND_PLAYING : !strcmp(state, "online") ? INFINITY_FRIEND_ONLINE : INFINITY_FRIEND_OFFLINE;
}
static int take(ModFriend *to, int n, int cap, const SeatApiFriend *from, int count, int state) {
    for (int i = 0; i < count && n < cap; i++, n++) {
        memset(&to[n], 0, sizeof to[n]);
        snprintf(to[n].name, sizeof to[n].name, "%s", from[i].name);
        snprintf(to[n].game, sizeof to[n].game, "%s", from[i].game_name);
        to[n].state = state < 0 ? friend_state(from[i].state) : (uint32_t)state;
    }
    return n;
}

static void do_friends(const Ask *q) {
    OwnAccount a;
    if (!own_read(q->server, &a) || !a.pin[0]) return;
    SeatApiPresence p;
    SeatApiResult r = seatapi_sign_in(q->server, a.name, a.pin, &p);
    if (r.status / 100 == 2 && q->act != ASK_FRIENDS) {
        r = q->act == ASK_ADD ? seatapi_friend_request(q->server, p.token, q->name) : seatapi_friend_remove(q->server, p.token, q->name);
        if (r.status / 100 == 2) net_note_set(NULL);
    }
    if (r.status / 100 != 2 && q->act != ASK_FRIENDS) say_refused(&r);
    SeatApiFriends *f = p.token[0] ? calloc(1, sizeof *f) : NULL;
    if (f && seatapi_friends(q->server, p.token, f).status == 200) {
        plat_lock(&g_lock);
        int most = (int)(sizeof g_friends / sizeof g_friends[0]);
        g_nfriends = take(g_friends, 0, most, f->incoming, f->nincoming, INFINITY_FRIEND_ASKS_YOU);
        g_nfriends = take(g_friends, g_nfriends, most, f->friends, f->nfriends, -1);
        g_nfriends = take(g_friends, g_nfriends, most, f->outgoing, f->noutgoing, INFINITY_FRIEND_ASKED);
        snprintf(g_friends_of, sizeof g_friends_of, "%s", q->server);
        plat_unlock(&g_lock);
    }
    free(f);
    if (p.token[0]) seatapi_presence_end(q->server, p.token);
    memset(&a, 0, sizeof a), memset(&p, 0, sizeof p);
}

static void ask_job(void *arg) {
    Ask *q = arg;
    int act = q->act;
    if (act == ASK_POLICY) read_policy(q->server);
    else if (act == ASK_ACCEPT) accept_policy(q);
    else if (act == ASK_SIGN_IN || act == ASK_CREATE) sign_in(q);
    else do_friends(q);
    memset(q, 0, sizeof *q);
    atomic_store(&g_busy, 0);
    if (act == ASK_ACCEPT || act == ASK_SIGN_IN || act == ASK_CREATE) net_apply();
    ui_invalidate();
}

static int ask(int act, const char *server, const char *name, const char *pin) {
    if (atomic_exchange(&g_busy, 1)) return 0;
    Ask *q = calloc(1, sizeof *q);
    if (q) {
        q->act = act;
        snprintf(q->server, sizeof q->server, "%s", server);
        snprintf(q->name, sizeof q->name, "%s", name ? name : "");
        snprintf(q->pin, sizeof q->pin, "%s", pin ? pin : "");
    }
    if (q && net_post(ask_job, q)) return 1;
    atomic_store(&g_busy, 0);
    return 0;
}

void own_sign_in(const char *server, const char *name, const char *pin, int create) {
    if (!seatapi_name_ok(name)) net_note_set(mod_tr(K("raidersmp.own.name_rule", "3 to 16 letters, digits, _ or -.")));
    else if (pin[0] ? !seatapi_pin_ok(pin) : !create) net_note_set(mod_tr(K("raidersmp.own.pin_rule", "A PIN is six digits.")));
    else ask(create ? ASK_CREATE : ASK_SIGN_IN, server, name, pin);
}

void own_accept(const char *server) { ask(ASK_ACCEPT, server, NULL, NULL); }

void own_view(const char *server, OwnView *v) {
    memset(v, 0, sizeof *v);
    plat_lock(&g_lock);
    if (g_new_policy_text) {
        free(g_policy_text);
        g_policy_text = g_new_policy_text, g_new_policy_text = NULL, g_policy_rev++;
        memcpy(g_policy, g_new_policy, sizeof g_policy);
        memcpy(g_policy_of, g_new_policy_of, sizeof g_policy_of);
    }
    if (!strcmp(g_policy_of, server)) v->policy = g_policy_text, v->policy_rev = g_policy_rev;
    if (!strcmp(g_new_pin_of, server)) snprintf(v->new_pin, sizeof v->new_pin, "%s", g_new_pin);
    v->busy = atomic_load(&g_busy);
    uint64_t now = plat_ms();
    int again = !v->policy && !v->busy && (!g_policy_at || now - g_policy_at > 5000);
    if (again) g_policy_at = now;
    plat_unlock(&g_lock);
    if (again) ask(ASK_POLICY, server, NULL, NULL);
}

int own_friends(const char *server, ModFriend *out, int cap) {
    uint64_t now = plat_ms();
    plat_lock(&g_lock);
    int here = !strcmp(g_friends_of, server), n = here ? (g_nfriends < cap ? g_nfriends : cap) : 0;
    memcpy(out, g_friends, (size_t)n * sizeof *out);
    int again = !g_friends_at || now - g_friends_at > 10000;
    if (again) g_friends_at = now;
    plat_unlock(&g_lock);
    if (again) ask(ASK_FRIENDS, server, NULL, NULL);
    return n;
}

void own_friend(const char *server, const char *name, int add) {
    if (!seatapi_name_ok(name)) net_note_set(mod_tr(K("raidersmp.own.name_rule", "3 to 16 letters, digits, _ or -.")));
    else ask(add ? ASK_ADD : ASK_REMOVE, server, name, NULL);
}
