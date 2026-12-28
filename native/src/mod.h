// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// RaidersMP: shared declarations across native/src.
#ifndef RAIDERSMP_MOD_H
#define RAIDERSMP_MOD_H

#include "spr_plugin.h"
#include "spr_ui.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

// Supported Splatoon Raiders build (update 1.1.0, v65536).
#define RAIDERSMP_GAME_VERSION "1.1.0"
#define RAIDERSMP_GAME_BUILD "update 65536"   // what SPR Recomp calls 1.1.0, the build that it is tested with

#ifndef RAIDERSMP_VERSION
#define RAIDERSMP_VERSION "dev"
#endif

typedef enum {
    RAIDERSMP_OFF = 0,
    RAIDERSMP_TRACE = 1,
    RAIDERSMP_ONLINE = 2,
} RaidersmpMode;

typedef struct RaidersmpConfig {
    RaidersmpMode mode;
    int net;                // trace mode: also enable host sockets (online mode always enables them)
    int verbose;            // log high-volume traced calls without rate limiting
    char server[256];       // lobby host / IP override
    int server_set;         // 1 when RAIDERSMP_SERVER env var forced a direct dev lobby
    uint16_t port;          // lobby TLS port (default 8905)
    uint16_t nat_port;      // lobby UDP port for NAT checks, from the seat server's status (0: the stock 10025)
    char name[33];          // nn::account::Nickname override (char[33])
    int slot;               // 1 or 2: local dev player slot (from RAIDERSMP_PLAYER / slot / SPR_INSTANCE)
    char ticket[1024];      // lobby seat ticket handed to nn::account::LoadNetworkServiceAccountIdTokenCache
    char ca_file[512];      // optional CA file override (default <mod_dir>/lobby-ca.pem)
} RaidersmpConfig;

extern const SprPluginApi *g_api;
extern RaidersmpConfig g_cfg;

// Runtime feature checks (size-based for forward compatibility).
static inline int raidersmp_api_has_guest(void) {
    return g_api &&
           SPR_PLUGIN_HAS(g_api, current_cpu) && g_api->current_cpu &&
           SPR_PLUGIN_HAS(g_api, core_away) && g_api->core_away &&
           SPR_PLUGIN_HAS(g_api, core_back) && g_api->core_back &&
           SPR_PLUGIN_HAS(g_api, vreg_get) && g_api->vreg_get &&
           SPR_PLUGIN_HAS(g_api, vreg_set) && g_api->vreg_set &&
           SPR_PLUGIN_HAS(g_api, fiber_to_thread) && g_api->fiber_to_thread &&
           SPR_PLUGIN_HAS(g_api, guest_alloc) && g_api->guest_alloc &&
           SPR_PLUGIN_HAS(g_api, guest_free) && g_api->guest_free &&
           SPR_PLUGIN_HAS(g_api, mem_thaw) && g_api->mem_thaw;
}

static inline int raidersmp_core_away(void) {
    if (g_api && SPR_PLUGIN_HAS(g_api, current_cpu) && g_api->current_cpu &&
        SPR_PLUGIN_HAS(g_api, core_away) && g_api->core_away && g_api->current_cpu())
        return g_api->core_away();
    return 0;
}

static inline void raidersmp_core_back(int *away) {
    if (away && *away && g_api && SPR_PLUGIN_HAS(g_api, core_back) && g_api->core_back)
        g_api->core_back(away);
}

static inline void raidersmp_mem_thaw(uint64_t addr, size_t size) {
    if (addr && size && g_api && SPR_PLUGIN_HAS(g_api, mem_thaw) && g_api->mem_thaw)
        g_api->mem_thaw(addr, size);
}

// AAPCS64 argument & return helpers.
static inline uint64_t arg_x(const SprCpu *c, int i) { return c->x[i]; }
static inline void *arg_p(const SprCpu *c, int i) { return c->x[i] ? spr_guest_ptr(c->x[i]) : NULL; }
static inline void ret_x(SprCpu *c, uint64_t v) { c->x[0] = v; }

// plugin.c
uint64_t raidersmp_sym(const char *name);

// config.c
void raidersmp_config_load(void);
const char *raidersmp_mode_name(RaidersmpMode m);

// log.c
void raidersmp_log_open(void);
void raidersmp_log_close(void);
void mod_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void mod_trace(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// clean.c: the text without the addresses of computers: IPv4, IPv6, and the host of a URL unless it is Infinity's, GitHub's
// or Discord's.
void mod_clean(const char *in, char *out, size_t cap);
// A copy of a log, cleaned so. has: only when this is in the log (NULL: always). 1 when the copy is there.
int mod_clean_copy(const char *from, const char *to, const char *has);

// core_host.c
int mod_same_conversions(const char *text, const char *en);
void raidersmp_core_log(void *ctx, const char *line);

// i18n.c
#define K(key, en) key, en
#define K_EN(key, en) en
typedef struct RaidersmpText { const char *key, *en; } RaidersmpText;
void i18n_start(void);
void i18n_closed(void);
const char *mod_tr(const char *key, const char *en);
const char *raidersmp_tr(const SprUiBuilder *b, const char *key, const char *en);
size_t raidersmp_trfv(const SprUiBuilder *b, char *out, size_t cap, const char *key, const char *en, va_list ap);
size_t raidersmp_trf(const SprUiBuilder *b, char *out, size_t cap, const char *key, const char *en, ...)
    __attribute__((sentinel));
void raidersmp_notice(int seconds, const char *key, const char *en, ...) __attribute__((sentinel));
const char *raidersmp_num(char *buf, size_t cap, long long value);

// ui.c
int ui_start(void);
const SprUiApi *ui_api(void);
int ui_open_online(void);
void ui_close(void);
void ui_invalidate(void);
uint64_t ui_seen(void);
void ui_open_url(const char *url);
void ui_friends_waiting(int n);   // requests and invitations: the number on the Friends entry

// hostmap.c
typedef enum {
    HOST_LITERAL,     // IPv4 literal: used directly
    HOST_NPLN,        // NPLN endpoints: redirected to the chosen server's lobby
    HOST_VENDOR,      // Official platform / studio domains: refused
    HOST_OTHER,       // Host DNS (e.g. ICE / TURN candidate hostname)
} HostKind;
HostKind hostmap_classify(const char *node);
const char *hostmap_kind_name(HostKind k);

// fiber.c
int fiber_install(void);

// seat.c
int seat_start(void);
void seat_stop(void);
void seat_exit(void);
int seat_apply(void);           // the settings or the account changed: 1 a new seat is asked for, 0 nothing to do, -1 not now
int seat_ticket_wait(int ms);
int seat_ticket(void);          // the same for the game, within its sign-in's time
void seat_sign_in(void);
void seat_settle(int hold);
int seat_gamertag(char *out, size_t cap);
void game_install(void);         // game.c: from on_game_loaded
enum { SEAT_NONE, SEAT_WAITING, SEAT_SEATED, SEAT_REFUSED, SEAT_NO_PLAYER };   // NO_PLAYER: nobody is signed in
int seat_status(char *base, size_t bcap, char *name, size_t ncap, char *why, size_t wcap);
enum { SEAT_KIND_UNKNOWN, SEAT_KIND_INFINITY, SEAT_KIND_OWN };   // whose accounts the server in use takes
int seat_kind(void);

// netsock.c
int netsock_install(void);
int netsock_claims(const char *name);

// online.c
int online_install(void);
int online_claims(const char *name);
int online_set_lobby(const char *host, uint16_t port);
int online_lobby(char *host, size_t host_cap, char *port, size_t port_cap);
int online_lobby_fixed(void);
int online_set_ca(const char *pem);
int online_sign_in_held(void);
int online_engaged(void);
void online_on_frame(void);

// nettrace.c
int nettrace_install(void);

#endif
