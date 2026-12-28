// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// RaidersMP online client redirect: keeps offline / LDN behaviour untouched while dormant, and answers
// nn::account, nn::time, nn::nsd, nn::ssl, nn::friends, and nn::err when the player chooses online play.
#include "net.h"
#include "plat.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RESULT_ACCOUNT_CANCELLED 0x27cu
#define SEAT_PATIENCE_MS         3000

// ---- Lobby CA (PEM -> DER)
static PlatLock g_ca_lock = PLAT_LOCK_INIT;
static unsigned char *g_ca;
static size_t g_ca_len;

static void use_ca(unsigned char *der, size_t len) {
    plat_lock(&g_ca_lock);
    free(g_ca);
    g_ca = der;
    g_ca_len = len;
    plat_unlock(&g_ca_lock);
}

static unsigned char *pem_der(const char *pem, size_t *len) {
    const char *begin = pem ? strstr(pem, "-----BEGIN CERTIFICATE-----") : NULL;
    const char *end = begin ? strstr(begin += 27, "-----END CERTIFICATE-----") : NULL;
    unsigned char *der = (end && end > begin) ? malloc((size_t)(end - begin)) : NULL;
    if (!der) return NULL;
    uint32_t acc = 0;
    int bits = 0;
    size_t out = 0;
    for (const char *p = begin; p < end; p++) {
        int v;
        if (*p >= 'A' && *p <= 'Z') v = *p - 'A';
        else if (*p >= 'a' && *p <= 'z') v = *p - 'a' + 26;
        else if (*p >= '0' && *p <= '9') v = *p - '0' + 52;
        else if (*p == '+') v = 62;
        else if (*p == '/') v = 63;
        else continue;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            der[out++] = (unsigned char)(acc >> bits);
        }
    }
    if (!out) {
        free(der);
        return NULL;
    }
    *len = out;
    return der;
}

int online_set_ca(const char *pem) {
    size_t len = 0;
    unsigned char *der = pem_der(pem, &len);
    if (!der) return 0;
    use_ca(der, len);
    mod_log("online: trusted lobby CA updated (%u bytes)", (unsigned)len);
    return 1;
}

static int load_ca_file(const char *path) {
    FILE *f = (path && *path) ? fopen(path, "rb") : NULL;
    if (!f) return 0;
    unsigned char *buf = malloc(16385);
    if (!buf) {
        fclose(f);
        return 0;
    }
    size_t n = fread(buf, 1, 16384, f);
    fclose(f);
    buf[n] = 0;
    size_t len = n;
    unsigned char *der = NULL;
    if (strstr((const char *)buf, "-----BEGIN CERTIFICATE-----")) {
        der = pem_der((const char *)buf, &len);
    } else if (n > 0) {
        der = malloc(n);
        if (der) memcpy(der, buf, n);
    }
    free(buf);
    if (!der || !len) {
        free(der);
        return 0;
    }
    use_ca(der, len);
    return 1;
}

// ---- Deterministic user account ID (matches npln/rust/lobby/src/users.rs uuid5 URL "raidersmp-user/<name>")
static void sha1(const uint8_t *msg, size_t len, uint8_t out[20]) {
    uint32_t h[5] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u};
    uint8_t blk[64];
    size_t total = ((len + 8) / 64 + 1) * 64;
    for (size_t off = 0; off < total; off += 64) {
        for (size_t i = 0; i < 64; i++) {
            size_t at = off + i;
            blk[i] = at < len ? msg[at]
                   : at == len ? 0x80
                   : at >= total - 8 ? (uint8_t)((uint64_t)len * 8 >> (8 * (total - 1 - at)))
                   : 0;
        }
        uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 16; i++)
            w[i] = ((uint32_t)blk[4 * i] << 24) | ((uint32_t)blk[4 * i + 1] << 16) |
                   ((uint32_t)blk[4 * i + 2] << 8) | blk[4 * i + 3];
        for (int i = 16; i < 80; i++) {
            uint32_t x = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16];
            w[i] = (x << 1) | (x >> 31);
        }
        for (int i = 0; i < 80; i++) {
            uint32_t f = i < 20 ? (b & c) | (~b & d)
                       : i < 40 ? b ^ c ^ d
                       : i < 60 ? (b & c) | (b & d) | (c & d)
                       : b ^ c ^ d;
            uint32_t k = i < 20 ? 0x5a827999u
                       : i < 40 ? 0x6ed9eba1u
                       : i < 60 ? 0x8f1bbcdcu
                       : 0xca62c1d6u;
            uint32_t t = ((a << 5) | (a >> 27)) + f + e + k + w[i];
            e = d;
            d = c;
            c = (b << 30) | (b >> 2);
            b = a;
            a = t;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
    }
    for (int i = 0; i < 20; i++) out[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i % 4)));
}

// The console account id of a gamertag. The lobby server computes the same one (lobby::ticket_account_id).
static uint64_t account_id_of(const char *name) {
    static const uint8_t kUrlNs[16] = {0x6b, 0xa7, 0xb8, 0x11, 0x9d, 0xad, 0x11, 0xd1,
                                       0x80, 0xb4, 0x00, 0xc0, 0x4f, 0xd4, 0x30, 0xc8};
    static const char kPrefix[] = "raidersmp-user/";
    uint8_t msg[16 + sizeof kPrefix - 1 + 128], digest[20];
    memcpy(msg, kUrlNs, 16);
    size_t n = 16;
    memcpy(msg + n, kPrefix, sizeof kPrefix - 1);
    n += sizeof kPrefix - 1;
    for (const char *p = name; *p && n < sizeof msg; p++)
        msg[n++] = (uint8_t)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p);
    sha1(msg, n, digest);
    digest[6] = (uint8_t)((digest[6] & 0x0fu) | 0x50u);
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | digest[i];
    v &= 0x7fffffffffffffffull;
    return v ? v : 1;
}

static uint64_t account_id(void) {
    char tag[64];
    return account_id_of(seat_gamertag(tag, sizeof tag) ? tag : (g_cfg.name[0] ? g_cfg.name : "player"));
}

static const char kDevToken1[] = "eyJhbGciOiJub25lIn0.eyJzdWIiOiJyYWlkZXJzbXAtbG9jYWwiLCJpc3MiOiJyYWlkZXJzbXAifQ.";
static const char kDevToken2[] = "eyJhbGciOiJub25lIn0.eyJzdWIiOiJyYWlkZXJzbXAtbG9jYWwtMiIsImlzcyI6InJhaWRlcnNtcCJ9.";

static void dev_token(char *out, size_t cap) {
    snprintf(out, cap, "%s", g_cfg.slot == 2 ? kDevToken2 : kDevToken1);
}

// ---- Engagement state (dormant until online flow activates or direct dev server configured)
static atomic_int g_online_engaged;
static atomic_int g_sign_in_held;
static atomic_ullong g_sign_in_refused;
static atomic_uint g_frames;

int online_engaged(void) { return atomic_load(&g_online_engaged) != 0; }
int online_sign_in_held(void) { return atomic_load(&g_sign_in_held) != 0; }
void online_on_frame(void) { atomic_fetch_add(&g_frames, 1); }

static int is_active_now(void) {
    return atomic_load(&g_online_engaged) || g_cfg.server_set || g_cfg.ticket[0] ||
           seat_status(NULL, 0, NULL, 0, NULL, 0) == SEAT_SEATED;
}

// What runs with no plugin loaded: the runtime's own answer when it has one, else the game's code.
static int delegate_stock(SprCpu *c, const char *sym) {
    SprGuestFn fn = (SPR_PLUGIN_HAS(g_api, stock) && g_api->stock) ? g_api->stock(sym) : NULL;
    if (fn) fn(c);
    else ret_x(c, g_api->call_original(c));
    return 1;
}

static int may_sign_in(int *state) {
    *state = seat_status(NULL, 0, NULL, 0, NULL, 0);
    return g_cfg.server_set || (*state == SEAT_NONE && g_cfg.ticket[0]) || *state == SEAT_SEATED;
}

static int hold_sign_in(int *state) {
    uint64_t from = plat_ms(), seen = 0;
    unsigned frames = atomic_load(&g_frames);
    while (ui_api()) {
        if (may_sign_in(state)) return 1;
        plat_sleep_ms(50);
        uint64_t now = plat_ms(), at = ui_seen();
        if (at != seen) {
            seen = at;
            frames = atomic_load(&g_frames);
        }
        int shown = at >= from;
        if (now - (shown ? at : from) < (shown ? 1000u : 5000u)) continue;
        if (atomic_load(&g_frames) - frames < 30 && (now - from) < 10000u) continue;
        if (shown && *state == SEAT_WAITING && (now - at) < 30000u) continue;
        return 0;
    }
    return 0;
}

// ---- Lobby host/port tracking
static char g_port_str[8] = "8905";
static atomic_int g_lobby_fixed;

int online_set_lobby(const char *host, uint16_t port) {
    if (!host || !*host || strlen(host) >= sizeof g_cfg.server || atomic_load(&g_lobby_fixed)) return 0;
    snprintf(g_cfg.server, sizeof g_cfg.server, "%s", host);
    if (port) {
        g_cfg.port = port;
        snprintf(g_port_str, sizeof g_port_str, "%u", (unsigned)port);
    }
    return 1;
}

int online_lobby_fixed(void) { return atomic_load(&g_lobby_fixed) != 0; }

// The game is signing in, and the seat may start over meanwhile (another account or server): the id, the lobby and its
// certificate are then those of the new one, as the ticket is.
static void settle(int hold) {
    if (!g_cfg.server_set && !atomic_load(&g_lobby_fixed)) seat_settle(hold);
}

int online_lobby(char *host, size_t host_cap, char *port, size_t port_cap) {
    settle(0);
    if (!g_cfg.server[0]) return 0;
    atomic_store(&g_lobby_fixed, 1);
    snprintf(host, host_cap, "%s", g_cfg.server);
    snprintf(port, port_cap, "%s", g_port_str);
    return 1;
}

// ---- Overrides
static void ov_ok(SprCpu *c) { ret_x(c, 0); }

static void ov_nsa_available(SprCpu *c) {
    uint8_t *out = arg_p(c, 0);
    if (is_active_now() || ui_api()) {
        if (out) {
            raidersmp_mem_thaw(arg_x(c, 0), 1);
            *out = 1;
        }
        ret_x(c, 0);
        return;
    }
    if (delegate_stock(c, "_ZN2nn7account32IsNetworkServiceAccountAvailableEPbRKNS0_10UserHandleE")) return;
    if (out) {
        raidersmp_mem_thaw(arg_x(c, 0), 1);
        *out = 0;
    }
    ret_x(c, 0);
}

static void ov_account_available(SprCpu *c) {
    int state = SEAT_NONE;
    int ready = may_sign_in(&state);
    int away = raidersmp_core_away();
    for (int t = 0; !ready && state == SEAT_WAITING && t < SEAT_PATIENCE_MS; t += 50) {
        plat_sleep_ms(50);
        ready = may_sign_in(&state);
    }
    int shown = 0;
    if (!ready && ui_api()) {
        mod_log("online: sign-in paused for account/server setup (seat state %d)", state);
        atomic_store(&g_sign_in_held, 1);
        shown = ui_open_online();
        if (shown) ready = hold_sign_in(&state);
        atomic_store(&g_sign_in_held, 0);
        if (ready) ui_close();
    }
    raidersmp_core_back(&away);

    if (ready) {
        seat_sign_in();   // the first thing that a sign-in asks: the rest follows
        atomic_store(&g_online_engaged, 1);
        ret_x(c, 0);
        return;
    }
    atomic_store(&g_sign_in_refused, plat_ms());
    if (!shown) {
        raidersmp_notice(10, K("raidersmp.online.not_configured",
                           "RaidersMP: open F1 -> Mods to choose a server and gamertag first."), NULL);
    }
    ret_x(c, RESULT_ACCOUNT_CANCELLED);
}

static void ov_nsa_get_id(SprCpu *c) {
    if (!is_active_now() &&
        delegate_stock(c, "_ZN2nn7account26GetNetworkServiceAccountIdEPNS0_23NetworkServiceAccountIdERKNS0_10UserHandleE"))
        return;
    uint64_t *o = arg_p(c, 0);
    settle(1);
    if (o) {
        raidersmp_mem_thaw(arg_x(c, 0), sizeof *o);
        *o = account_id();
    }
    ret_x(c, 0);
}

static void ov_nsa_ensure_token_async(SprCpu *c) {
    if (!is_active_now() &&
        delegate_stock(c, "_ZN2nn7account44EnsureNetworkServiceAccountIdTokenCacheAsyncEPNS0_12AsyncContextERKNS0_10UserHandleE"))
        return;
    atomic_store(&g_online_engaged, 1);
    ret_x(c, 0);
}

static void ov_async_get_result(SprCpu *c) {
    if (!is_active_now() && delegate_stock(c, "_ZN2nn7account12AsyncContext9GetResultEv")) return;
    ret_x(c, 0);
}

static void ov_nsa_load_token(SprCpu *c) {
    if (!is_active_now() &&
        delegate_stock(c, "_ZN2nn7account37LoadNetworkServiceAccountIdTokenCacheEPmPcmRKNS0_10UserHandleE"))
        return;
    uint64_t *out_len = arg_p(c, 0);
    char *buf = arg_p(c, 1);
    uint64_t cap = arg_x(c, 2);
    char dev[128];
    seat_ticket();
    const char *token = g_cfg.ticket;
    if (!token[0]) {
        dev_token(dev, sizeof dev);
        token = dev;
    }
    size_t len = strlen(token);
    if (out_len) raidersmp_mem_thaw(arg_x(c, 0), sizeof *out_len);
    if (buf && cap >= len) {
        raidersmp_mem_thaw(arg_x(c, 1), len);
        memcpy(buf, token, len);
        if (out_len) *out_len = len;
    } else if (out_len) {
        *out_len = 0;
    }
    mod_log("online: loaded %s (%u bytes)", g_cfg.ticket[0] ? "seat ticket" : "dev token", (unsigned)len);
    ret_x(c, 0);
}

static void ov_nickname(SprCpu *c) {
    char tag[64];
    const char *name = seat_gamertag(tag, sizeof tag) ? tag : g_cfg.name;
    if (!name[0]) {
        if (delegate_stock(c, "_ZN2nn7account11GetNicknameEPNS0_8NicknameERKNS0_3UidE")) return;
        ret_x(c, g_api->call_original(c));
        return;
    }
    char *out = arg_p(c, 0);
    if (out) {
        raidersmp_mem_thaw(arg_x(c, 0), 33);
        memset(out, 0, 33);
        snprintf(out, 33, "%s", name);
    }
    ret_x(c, 0);
}

static void ov_clock_sufficient(SprCpu *c) {
    if (!is_active_now() &&
        delegate_stock(c, "_ZN2nn4time26StandardNetworkSystemClock20IsAccuracySufficientEv"))
        return;
    ret_x(c, 1);
}

static void ov_clock_result(SprCpu *c) {
    if (!is_active_now() &&
        delegate_stock(c, "_ZN2nn4time39AsyncEnsureNetworkClockAvailabilityTask9GetResultEv"))
        return;
    ret_x(c, 0);
}

static void ov_nsd_env_id(SprCpu *c) {
    char *out = arg_p(c, 0);
    if (out) {
        raidersmp_mem_thaw(arg_x(c, 0), 8);
        memset(out, 0, 8);
        memcpy(out, "lp1", 3);
    }
    ret_x(c, 0);
}

static void ov_nsd_resolve(SprCpu *c) {
    if (!is_active_now() && delegate_stock(c, "_ZN2nn3nsd9ResolveExEPNS0_4FqdnERKS1_")) return;
    char *dst = arg_p(c, 0);
    const char *src = arg_p(c, 1);
    if (dst && src) {
        raidersmp_mem_thaw(arg_x(c, 0), 128);
        char tmp[128];
        size_t out = 0;
        for (size_t i = 0; i < 127 && src[i] && out < 127; i++) {
            if (src[i] == '%') {
                const char *env = "lp1";
                for (size_t k = 0; env[k] && out < 127; k++) tmp[out++] = env[k];
            } else {
                tmp[out++] = src[i];
            }
        }
        memset(dst, 0, 128);
        memcpy(dst, tmp, out);
    }
    ret_x(c, 0);
}

typedef struct {
    uint32_t id, status, size, pad;
    uint64_t data;
} CertInfo;
_Static_assert(sizeof(CertInfo) == 24, "Horizon BuiltInCertificateInfo ABI");

static void ov_ssl_cert_bufsize(SprCpu *c) {
    if (!is_active_now() &&
        delegate_stock(c, "_ZN2nn3ssl14BuiltInManager28GetBuiltInCertificateBufSizeEPjPNS0_15CaCertificateIdEj"))
        return;
    uint32_t *out = arg_p(c, 0);
    settle(0);
    plat_lock(&g_ca_lock);
    if (out) {
        raidersmp_mem_thaw(arg_x(c, 0), sizeof *out);
        *out = (uint32_t)(sizeof(CertInfo) + g_ca_len);
    }
    plat_unlock(&g_ca_lock);
    ret_x(c, 0);
}

static void ov_ssl_certificates(SprCpu *c) {
    if (!is_active_now() &&
        delegate_stock(c, "_ZN2nn3ssl14BuiltInManager22GetBuiltInCertificatesEPPNS0_26BuiltInCertificateInfoBaseEPhjPNS0_15CaCertificateIdEj"))
        return;
    uint64_t *out = arg_p(c, 0);
    CertInfo *info = arg_p(c, 1);
    const uint32_t *ids = arg_p(c, 3);
    settle(0);
    plat_lock(&g_ca_lock);
    if (!g_ca || !out || !info || arg_x(c, 2) < sizeof *info + g_ca_len) {
        if (!g_ca) mod_log("online: game requested lobby CA but none is loaded");
        plat_unlock(&g_ca_lock);
        ret_x(c, (uint64_t)-1);
        return;
    }
    raidersmp_mem_thaw(arg_x(c, 0), sizeof *out);
    raidersmp_mem_thaw(arg_x(c, 1), sizeof *info + g_ca_len);
    memset(info, 0, sizeof *info);
    info->id = ids ? ids[0] : 0;
    info->size = (uint32_t)g_ca_len;
    info->data = (uint64_t)(uintptr_t)(info + 1);
    memcpy(info + 1, g_ca, g_ca_len);
    plat_unlock(&g_ca_lock);
    *out = (uint64_t)(uintptr_t)info;
    ret_x(c, 0);
}

// ---- nn::friends + nn::err
// The console's friend list is that of the player's account. The game lists the rooms of those in it, and the lobby server
// knows the same friends by the same account ids.
static ModFriend g_friends[MOD_FRIENDS];   // without the requests; this and the next under g_friends_lock
static int g_nfriends;
static PlatLock g_friends_lock = PLAT_LOCK_INIT;

static void friends_read(void) {
    int n = net_friends(g_friends, MOD_FRIENDS);
    g_nfriends = 0;
    for (int i = 0; i < n; i++)
        if (g_friends[i].state <= INFINITY_FRIEND_PLAYING && g_friends[i].name[0]) g_friends[g_nfriends++] = g_friends[i];
}

// The gamertag with this account id: the player's own or a friend's. 0: nobody's. *state: INFINITY_FRIEND_*.
static int friend_named(uint64_t id, char *name, size_t cap, uint32_t *state) {
    int found = 0;
    *state = INFINITY_FRIEND_ONLINE;
    if (id == account_id() && seat_gamertag(name, cap)) return 1;
    plat_lock(&g_friends_lock);
    if (!g_nfriends) friends_read();
    for (int i = 0; i < g_nfriends && !found; i++) {
        if (account_id_of(g_friends[i].name) != id) continue;
        snprintf(name, cap, "%s", g_friends[i].name);
        *state = g_friends[i].state;
        found = 1;
    }
    plat_unlock(&g_friends_lock);
    return found;
}

// nn::friends::Friend and Profile, as the SDK's own accessors read them (GetAccountId, GetNickname, GetPresence, IsValid).
enum { FRIEND_SIZE = 0x200, FRIEND_ID = 0x10, FRIEND_NAME = 0x18, FRIEND_STATUS = 0x40 + 0x18, FRIEND_VALID = 0x128,
       PROFILE_SIZE = 0x100, PROFILE_ID = 0, PROFILE_NAME = 8, PROFILE_VALID = 0xd0, NICKNAME_SIZE = 33 };

// Fills n records for the n account ids. One whose id is nobody's stays empty: the game takes it off its list.
static void fill_friends(SprCpu *c, int to, int from, int count, int profile) {
    uint8_t *out = arg_p(c, to);
    const uint64_t *ids = arg_p(c, from);
    int n = (int)arg_x(c, count);
    size_t size = profile ? PROFILE_SIZE : FRIEND_SIZE;
    if (!out || !ids || n <= 0) return;
    raidersmp_mem_thaw(arg_x(c, to), (size_t)n * size);
    for (int i = 0; i < n; i++, out += size) {
        char name[64];
        uint32_t state;
        memset(out, 0, size);
        if (!friend_named(ids[i], name, sizeof name, &state)) continue;
        memcpy(out + (profile ? PROFILE_ID : FRIEND_ID), &ids[i], sizeof ids[i]);
        snprintf((char *)out + (profile ? PROFILE_NAME : FRIEND_NAME), NICKNAME_SIZE, "%.32s", name);
        out[profile ? PROFILE_VALID : FRIEND_VALID] = 1;
        if (!profile) memcpy(out + FRIEND_STATUS, &state, sizeof state);   // PresenceStatus: offline, online, playing online
    }
}

static void ov_friend_list(SprCpu *c) {
    if (!is_active_now() &&
        delegate_stock(c, "_ZN2nn7friends13GetFriendListEPiPNS_7account23NetworkServiceAccountIdEiiRKNS0_12FriendFilterE"))
        return;
    int *count = arg_p(c, 0), from = (int)arg_x(c, 2), cap = (int)arg_x(c, 3), n = 0;
    uint64_t *ids = arg_p(c, 1);
    plat_lock(&g_friends_lock);
    friends_read();
    if (ids && cap > 0) {
        raidersmp_mem_thaw(arg_x(c, 1), (size_t)cap * sizeof *ids);
        for (int i = from < 0 ? 0 : from; i < g_nfriends && n < cap; i++) ids[n++] = account_id_of(g_friends[i].name);
    }
    plat_unlock(&g_friends_lock);
    if (count) {
        raidersmp_mem_thaw(arg_x(c, 0), sizeof *count);
        *count = n;
    }
    mod_log("online: %d friends for the game", n);
    ret_x(c, 0);
}

static void friends_ok(SprCpu *c, const char *sym) {
    if (!is_active_now() && delegate_stock(c, sym)) return;
    ret_x(c, 0);
}
static void ov_friends_ensure(SprCpu *c) {
    friends_ok(c, "_ZN2nn7friends25EnsureFriendListAvailableEPNS0_12AsyncContextE");
}
static void ov_friends_update(SprCpu *c) {
    if (is_active_now()) fill_friends(c, 0, 1, 2, 0);
    friends_ok(c, "_ZN2nn7friends16UpdateFriendInfoEPNS0_6FriendEPKNS_7account23NetworkServiceAccountIdEi");
}
static void ov_friends_profiles(SprCpu *c) {
    if (is_active_now()) fill_friends(c, 1, 2, 3, 1);
    friends_ok(c, "_ZN2nn7friends14GetProfileListEPNS0_12AsyncContextEPNS0_7ProfileEPKNS_7account23NetworkServiceAccountIdEi");
}
static void ov_friends_result(SprCpu *c) { friends_ok(c, "_ZNK2nn7friends12AsyncContext9GetResultEv"); }

static void ov_play_history_key(SprCpu *c) {
    if (!is_active_now() &&
        delegate_stock(c, "_ZN2nn7friends29GetPlayHistoryRegistrationKeyEPNS0_26PlayHistoryRegistrationKeyEb"))
        return;
    void *key = arg_p(c, 0);
    if (key) {
        raidersmp_mem_thaw(arg_x(c, 0), 0x40);
        memset(key, 0, 0x40);
    }
    ret_x(c, 0);
}

static int refused_just_now(void) {
    unsigned long long at = atomic_load(&g_sign_in_refused);
    return at && (plat_ms() - at) < 5000;
}

static void ov_show_error_variant(SprCpu *c) {
    const uint32_t *w = arg_p(c, 0);
    if (w) {
        uint32_t w0 = w[0], w1 = w[1], w2 = w[2], w3 = w[3];
        mod_log("online: nn::err::ShowError(ErrorResultVariant: [%#x, %#x, %#x, %#x] r0=%04u-%04u r1=%04u-%04u) from %#llx",
                w0, w1, w2, w3,
                2000u + (w0 & 0x1ffu), (w0 >> 9) & 0x1fffu,
                2000u + (w1 & 0x1ffu), (w1 >> 9) & 0x1fffu,
                (unsigned long long)c->x[30]);
    } else {
        mod_log("online: nn::err::ShowError(ErrorResultVariant: null) from %#llx", (unsigned long long)c->x[30]);
    }
    if (!refused_just_now()) {
        raidersmp_notice(6, K("raidersmp.online.error", "RaidersMP: online error (check mods/raidersmp/raidersmp.log)"), NULL);
    }
}

static void ov_show_error_result(SprCpu *c) {
    uint32_t r = (uint32_t)arg_x(c, 0);
    mod_log("online: nn::err::ShowError(%#x -> %04u-%04u) from %#llx",
            r, 2000u + (r & 0x1ffu), (r >> 9) & 0x1fffu, (unsigned long long)c->x[30]);
    if (!refused_just_now()) {
        raidersmp_notice(6, K("raidersmp.online.error", "RaidersMP: online error (check mods/raidersmp/raidersmp.log)"), NULL);
    }
}

static void ov_show_error_code(SprCpu *c) {
    uint64_t v = arg_x(c, 0);
    mod_log("online: nn::err::ShowError(%04u-%04u) from %#llx",
            (unsigned)(v & 0xffffffffu), (unsigned)(v >> 32), (unsigned long long)c->x[30]);
    if (!refused_just_now()) {
        raidersmp_notice(6, K("raidersmp.online.error", "RaidersMP: online error (check mods/raidersmp/raidersmp.log)"), NULL);
    }
}

// ---- Registry + trace wrappers
typedef struct {
    const char *name;
    SprGuestFn fn;
} Reg;

static const Reg kRegs[] = {
    {"_ZN2nn7account32IsNetworkServiceAccountAvailableEPbRKNS0_10UserHandleE", ov_nsa_available},
    {"_ZN2nn7account36EnsureNetworkServiceAccountAvailableERKNS0_10UserHandleE", ov_account_available},
    {"_ZN2nn7account26GetNetworkServiceAccountIdEPNS0_23NetworkServiceAccountIdERKNS0_10UserHandleE", ov_nsa_get_id},
    {"_ZN2nn7account44EnsureNetworkServiceAccountIdTokenCacheAsyncEPNS0_12AsyncContextERKNS0_10UserHandleE",
     ov_nsa_ensure_token_async},
    {"_ZN2nn7account12AsyncContext9GetResultEv", ov_async_get_result},
    {"_ZN2nn7account37LoadNetworkServiceAccountIdTokenCacheEPmPcmRKNS0_10UserHandleE", ov_nsa_load_token},
    {"_ZN2nn7account11GetNicknameEPNS0_8NicknameERKNS0_3UidE", ov_nickname},
    {"_ZN2nn4time26StandardNetworkSystemClock20IsAccuracySufficientEv", ov_clock_sufficient},
    {"_ZN2nn4time39AsyncEnsureNetworkClockAvailabilityTask9GetResultEv", ov_clock_result},
    {"_ZN2nn3nsd24GetEnvironmentIdentifierEPNS0_21EnvironmentIdentifierE", ov_nsd_env_id},
    {"_ZN2nn3nsd9ResolveExEPNS0_4FqdnERKS1_", ov_nsd_resolve},
    {"_ZN2nn3ssl10InitializeEv", ov_ok},
    {"_ZN2nn3ssl8FinalizeEv", ov_ok},
    {"_ZN2nn3ssl14BuiltInManager28GetBuiltInCertificateBufSizeEPjPNS0_15CaCertificateIdEj", ov_ssl_cert_bufsize},
    {"_ZN2nn3ssl14BuiltInManager22GetBuiltInCertificatesEPPNS0_26BuiltInCertificateInfoBaseEPhjPNS0_15CaCertificateIdEj",
     ov_ssl_certificates},
    {"_ZN2nn7friends13GetFriendListEPiPNS_7account23NetworkServiceAccountIdEiiRKNS0_12FriendFilterE", ov_friend_list},
    {"_ZN2nn7friends25EnsureFriendListAvailableEPNS0_12AsyncContextE", ov_friends_ensure},
    {"_ZN2nn7friends16UpdateFriendInfoEPNS0_6FriendEPKNS_7account23NetworkServiceAccountIdEi", ov_friends_update},
    {"_ZN2nn7friends14GetProfileListEPNS0_12AsyncContextEPNS0_7ProfileEPKNS_7account23NetworkServiceAccountIdEi",
     ov_friends_profiles},
    {"_ZNK2nn7friends12AsyncContext9GetResultEv", ov_friends_result},
    {"_ZN2nn7friends29GetPlayHistoryRegistrationKeyEPNS0_26PlayHistoryRegistrationKeyEb", ov_play_history_key},
    {"_ZN2nn7friends14AddPlayHistoryERKNS0_26PlayHistoryRegistrationKeyERKNS0_15InAppScreenNameES6_", ov_ok},
    {"_ZN2nn3err9ShowErrorERKNS0_18ErrorResultVariantE", ov_show_error_variant},
    {"_ZN2nn3err9ShowErrorENS_6ResultE", ov_show_error_result},
    {"_ZN2nn3err9ShowErrorENS0_9ErrorCodeE", ov_show_error_code},
};
enum { N_REGS = (int)(sizeof kRegs / sizeof kRegs[0]) };

static atomic_uint g_calls[N_REGS];
static void seen(int i, SprCpu *c) {
    unsigned n = atomic_fetch_add(&g_calls[i], 1) + 1;
    if (g_cfg.verbose || n <= 8 || !(n & 255u)) {
        mod_trace("online: %s (x0=%#llx x1=%#llx) [lr=%#llx, #%u]",
                  kRegs[i].name, (unsigned long long)c->x[0], (unsigned long long)c->x[1],
                  (unsigned long long)c->x[30], n);
    }
}

#define W(i) static void w##i(SprCpu *c) { seen(i, c); kRegs[i].fn(c); }
W(0)  W(1)  W(2)  W(3)  W(4)  W(5)  W(6)  W(7)  W(8)  W(9)  W(10) W(11) W(12) W(13) W(14) W(15)
W(16) W(17) W(18) W(19) W(20) W(21) W(22) W(23) W(24) W(25) W(26) W(27) W(28) W(29) W(30) W(31)
#undef W
static const SprGuestFn kWrapped[32] = {
    w0,  w1,  w2,  w3,  w4,  w5,  w6,  w7,  w8,  w9,  w10, w11, w12, w13, w14, w15,
    w16, w17, w18, w19, w20, w21, w22, w23, w24, w25, w26, w27, w28, w29, w30, w31,
};
_Static_assert(N_REGS <= 32, "more online overrides than wrapper slots");

int online_claims(const char *name) {
    if (!name) return 0;
    for (int i = 0; i < N_REGS; i++) {
        if (!strcmp(kRegs[i].name, name)) return 1;
    }
    return 0;
}

int online_install(void) {
    use_ca(NULL, 0);
    if (!load_ca_file(g_cfg.ca_file))
        mod_log("online: no local lobby-ca.pem; will fetch lobbyCa from seat server");
    snprintf(g_port_str, sizeof g_port_str, "%u", (unsigned)g_cfg.port);
    atomic_store(&g_lobby_fixed, 0);
    atomic_store(&g_online_engaged, g_cfg.server_set || g_cfg.ticket[0]);

    int n = 0;
    for (int i = 0; i < N_REGS; i++) {
        if (g_api->override_symbol(kRegs[i].name, kWrapped[i])) n++;
        else mod_log("online: override of %s refused", kRegs[i].name);
    }
    mod_log("online: %d/%d overrides registered (lobby=npln://%s:%u, ca=%u bytes, acct=%#llx)",
            n, N_REGS, g_cfg.server, (unsigned)g_cfg.port, (unsigned)g_ca_len,
            (unsigned long long)account_id());
    return n;
}

#ifdef RAIDERSMP_TESTING
SprGuestFn online_test_lookup(const char *sym) {
    for (int i = 0; i < N_REGS; i++) {
        if (!strcmp(kRegs[i].name, sym)) return kRegs[i].fn;
    }
    return NULL;
}

void online_test_reset(void) {
    use_ca(NULL, 0);
    atomic_store(&g_online_engaged, 0);
    atomic_store(&g_lobby_fixed, 0);
    atomic_store(&g_sign_in_held, 0);
    atomic_store(&g_sign_in_refused, 0);
}
#endif
