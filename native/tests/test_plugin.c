// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// RaidersMP Phase 4 tests: exercises spr_plugin_init, hostmap, fiber, netsock, online redirect, seat client
// (against fake_seat.py + seat_with_ca.py), and UI registration/build against fakes without needing a game dump.
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "net.h"
#include "infinity_load.h"
#include "plat.h"
#include "plat_http.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Test seams exported under -DRAIDERSMP_TESTING
int spr_plugin_init(const SprPluginApi *api, uint32_t api_version, const char **message);
SprGuestFn netsock_test_lookup(const char *sym);
void netsock_test_reset(void);
extern char netsock_test_node[256];
extern char netsock_test_service[32];
SprGuestFn online_test_lookup(const char *sym);
void online_test_reset(void);

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

// ---- Fake SprPluginApi + SprUiApi
static int g_logs;
static atomic_int g_away_calls;
static atomic_int g_back_calls;
static int g_fiber_calls;
static int g_orig_calls;
static atomic_int g_thaw_calls;
static atomic_int g_alloc_calls;
static int g_free_calls;
static void (*g_loaded_cb)(void *);
static void *g_loaded_user;
static SprModuleLoadedFn g_mod_cb;
static void *g_mod_user;
static void (*g_frame_cb)(SprCpu *, uint64_t, void *);
static void *g_frame_user;
static void (*g_exit_cb)(void *);
static void *g_exit_user;

static struct { char k[64], v[1024]; } g_settings[96];
static int g_nsettings;
static struct { char name[128]; SprGuestFn fn; } g_overrides[512];
static int g_noverrides;

static char g_tmp_dir[512];

static void fake_log(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    g_logs++;
}

static const char *fake_cfg_get(const char *name) {
    if (name && !strcmp(name, "SPR_PROFILE_DIR")) return g_tmp_dir;
    return NULL;
}

static uint64_t fake_guest_symbol(const char *name) { (void)name; return 0; }
static uint64_t fake_module_base(const char *name) {
    if (name && !strcmp(name, "main")) return 0x7000000000ull;
    if (name && !strcmp(name, "sdk")) return 0x7000e00000ull;
    return 0;
}

static int fake_override_symbol(const char *name, SprGuestFn fn) {
    for (int i = 0; i < g_noverrides; i++) {
        if (!strcmp(g_overrides[i].name, name)) {
            g_overrides[i].fn = fn;
            return 1;
        }
    }
    if (g_noverrides < 512) {
        snprintf(g_overrides[g_noverrides].name, sizeof g_overrides[0].name, "%s", name);
        g_overrides[g_noverrides].fn = fn;
        g_noverrides++;
    }
    return 1;
}

static SprGuestFn find_override(const char *name) {
    for (int i = g_noverrides - 1; i >= 0; i--) {
        if (!strcmp(g_overrides[i].name, name)) return g_overrides[i].fn;
    }
    return NULL;
}

static int g_stock_calls;
static void fake_stock_fn(SprCpu *c) {
    g_stock_calls++;
    c->x[0] = 0x2A2u;
}

static SprGuestFn fake_stock(const char *name) {
    (void)name;
    return fake_stock_fn;
}

static int fake_override_address(uint64_t addr, SprGuestFn fn) { (void)addr; (void)fn; return 1; }
static void fake_on_game_loaded(void (*cb)(void *), void *user) { g_loaded_cb = cb; g_loaded_user = user; }
static int fake_on_module_loaded(SprModuleLoadedFn cb, void *user) { g_mod_cb = cb; g_mod_user = user; return 1; }
static uint64_t fake_call(SprCpu *c, uint64_t fn, int n, ...) { (void)c; (void)fn; (void)n; return 0; }
static uint64_t fake_call_original(SprCpu *c) { (void)c; g_orig_calls++; return 0x1234; }

static SprCpu g_cpu;
static SprCpu *fake_current_cpu(void) { return &g_cpu; }
static int fake_core_away(void) { g_away_calls++; return 1; }
static void fake_core_back(int *away) { if (away && *away) { g_back_calls++; *away = 0; } }
static int fake_vreg_get(const SprCpu *c, int n, void *out16) { (void)c; (void)n; (void)out16; return 1; }
static int fake_vreg_set(SprCpu *c, int n, const void *in16) { (void)c; (void)n; (void)in16; return 1; }
static int fake_fiber_to_thread(SprCpu *c) { (void)c; g_fiber_calls++; return 1; }

static uint64_t fake_guest_alloc(size_t size) {
    g_alloc_calls++;
    return (uint64_t)(uintptr_t)calloc(1, size ? size : 1);
}
static void fake_guest_free(uint64_t addr) {
    g_free_calls++;
    free((void *)(uintptr_t)addr);
}
static void fake_mem_thaw(uint64_t addr, size_t size) { (void)addr; (void)size; g_thaw_calls++; }
static char g_notices[8192];
static void fake_notice(const char *utf8, int seconds) {
    (void)seconds;
    size_t n = strlen(g_notices);
    snprintf(g_notices + n, sizeof g_notices - n, "%s\n", utf8);
}
static int noticed(const char *text) {   // how often
    int n = 0;
    for (const char *p = g_notices; (p = strstr(p, text)); p++) n++;
    return n;
}
static void fake_menu_open(int open) { (void)open; }
static int fake_on_guest_frame(void (*cb)(SprCpu *, uint64_t, void *), void *user) {
    g_frame_cb = cb;
    g_frame_user = user;
    return 1;
}
static int fake_on_exit(void (*cb)(void *), void *user) { g_exit_cb = cb; g_exit_user = user; return 1; }

static int fake_setting_get(const char *k, char *out, size_t cap) {
    for (int i = 0; i < g_nsettings; i++) {
        if (!strcmp(g_settings[i].k, k)) {
            snprintf(out, cap, "%s", g_settings[i].v);
            return out[0] != 0;
        }
    }
    out[0] = 0;
    return 0;
}

static int fake_setting_set(const char *k, const char *v) {
    for (int i = 0; i < g_nsettings; i++) {
        if (!strcmp(g_settings[i].k, k)) {
            snprintf(g_settings[i].v, sizeof g_settings[0].v, "%s", v ? v : "");
            return 1;
        }
    }
    if (g_nsettings < 96) {
        snprintf(g_settings[g_nsettings].k, sizeof g_settings[0].k, "%s", k);
        snprintf(g_settings[g_nsettings].v, sizeof g_settings[0].v, "%s", v ? v : "");
        g_nsettings++;
        return 1;
    }
    return 0;
}

// ---- Fake SprUiApi & SprUiBuilder
static int g_ui_pages, g_ui_navs, g_ui_tabs, g_ui_headings;
static SprUiBuildFn g_account_build_fn, g_friends_build_fn, g_bug_build_fn;
static void *g_account_build_user;
static void (*g_ui_close_cb)(void *);
static void *g_ui_close_user;

static int ui_setting_get(void *ctx, const char *k, char *o, size_t c) { (void)ctx; return fake_setting_get(k, o, c); }
static int ui_setting_set(void *ctx, const char *k, const char *v) { (void)ctx; return fake_setting_set(k, v); }
static int ui_page(void *ctx, const SprUiPage *p) { (void)ctx; (void)p; g_ui_pages++; return 1; }
static int ui_nav_item(void *ctx, const SprUiNavItem *item) {
    (void)ctx;
    g_ui_navs++;
    if (item && item->id && !strcmp(item->id, "account") && item->build) {
        g_account_build_fn = item->build;
        g_account_build_user = item->user;
    }
    if (item && item->id && !strcmp(item->id, "friends") && item->build) g_friends_build_fn = item->build;
    if (item && item->id && !strcmp(item->id, "bug") && item->build) g_bug_build_fn = item->build;
    return 1;
}
static int ui_tab(void *ctx, const SprUiTab *t) { (void)ctx; (void)t; g_ui_tabs++; return 1; }
static void fake_ui_invalidate(void *ctx) { (void)ctx; }
static int ui_open(void *ctx, const char *id) { (void)ctx; (void)id; return 1; }
static int ui_open_entry(void *ctx, const char *p, const char *e) { (void)ctx; (void)p; (void)e; return 1; }
static void ui_on_close(void *ctx, void (*cb)(void *), void *user) { (void)ctx; g_ui_close_cb = cb; g_ui_close_user = user; }
static int ui_data_dir(void *ctx, char *out, size_t cap) {
    (void)ctx;
    snprintf(out, cap, "%s/data", g_tmp_dir);
    plat_mkdirs(out);
    return 1;
}
static int ui_doc_set(void *ctx, const char *id, const char *utf8, size_t len) { (void)ctx; (void)id; (void)utf8; (void)len; return 1; }
static const char *ui_text(void *ctx, const char *k, const char *en) { (void)ctx; (void)k; return en; }
static size_t ui_format(void *ctx, const char *k, const char *en, const char *const *n, const char *const *v,
                        int cnt, char *out, size_t cap) {
    (void)ctx; (void)k;
    size_t at = 0;
    for (const char *p = en ? en : ""; *p && at + 1 < cap;) {   // with the {names} filled in
        const char *value = NULL;
        size_t len = strcspn(p, "}");
        for (int i = 0; *p == '{' && i < cnt && !value; i++)
            if (len == strlen(n[i]) + 1 && !strncmp(p + 1, n[i], len - 1)) value = v[i];
        if (!value) out[at++] = *p++;
        else at += (size_t)snprintf(out + at, cap - at, "%s", value), p += len + 1;
        if (at >= cap) at = cap - 1;
    }
    out[at] = 0;
    return at;
}
static int ui_clipboard(void *ctx, const char *utf8) { (void)ctx; (void)utf8; return 1; }

static SprUiApi g_fake_ui = {
    .size = sizeof g_fake_ui,
    .version = SPR_UI_VERSION,
    .host = SPR_UI_HOST_GAME,
    .setting_get = ui_setting_get,
    .setting_set = ui_setting_set,
    .page = ui_page,
    .nav_item = ui_nav_item,
    .tab = ui_tab,
    .invalidate = fake_ui_invalidate,
    .open = ui_open,
    .on_close = ui_on_close,
    .data_dir = ui_data_dir,
    .clipboard_set = ui_clipboard,
    .document_set = ui_doc_set,
    .text = ui_text,
    .format = ui_format,
    .open_entry = ui_open_entry,
};

// What a page says goes to g_said; a button named g_press ("inv.*": the first of those) is pressed once; a field named
// in g_fill gets its text.
static char g_said[65536];
static const char *g_press;
static struct { const char *id, *text; } g_fill[4];
static void say(const char *t) {
    size_t n = strlen(g_said);
    if (t) snprintf(g_said + n, sizeof g_said - n, "%s\n", t);
}
static int pressed(const char *id) {
    size_t n = g_press ? strlen(g_press) : 0;
    if (!n || (g_press[n - 1] == '*' ? strncmp(id, g_press, n - 1) : strcmp(id, g_press))) return 0;
    g_press = NULL;
    return 1;
}
static int filled(const char *id, char *buf, int cap) {
    for (int i = 0; i < 4; i++)
        if (g_fill[i].id && !strcmp(g_fill[i].id, id)) {
            snprintf(buf, (size_t)cap, "%s", g_fill[i].text);
            return 1;
        }
    return 0;
}
static void b_section(const SprUiBuilder *b, const char *t) { (void)b; say(t); }
static void b_text(const SprUiBuilder *b, uint32_t tone, const char *t) { (void)b; (void)tone; say(t); }
static void b_busy(const SprUiBuilder *b, const char *t) { (void)b; say(t); }
static void b_spacer(const SprUiBuilder *b, float h) { (void)b; (void)h; }
static void b_disabled(const SprUiBuilder *b, int on) { (void)b; (void)on; }
static int b_toggle(const SprUiBuilder *b, const char *id, const char *l, const char *d, int *on) { (void)b; (void)id; (void)l; (void)d; (void)on; return 0; }
static int b_choice(const SprUiBuilder *b, const char *id, const char *l, const char *d, const char *const *n, int cnt, int *cur) { (void)b; (void)id; (void)l; (void)d; (void)n; (void)cnt; (void)cur; return 0; }
static int b_text2(const SprUiBuilder *b, const char *id, const char *l, const char *h, char *buf, int cap, const SprUiTextRule *r) { (void)b; (void)h; (void)r; say(l); return filled(id, buf, cap); }
static int b_text1(const SprUiBuilder *b, const char *id, const char *l, const char *h, char *buf, int cap, uint32_t f) { (void)b; (void)h; (void)f; say(l); return filled(id, buf, cap); }
static int b_action(const SprUiBuilder *b, const char *id, const char *l, const char *v, const char *d) { (void)b; (void)id; (void)l; (void)v; (void)d; return 0; }
static int b_button(const SprUiBuilder *b, const char *id, const char *l, uint32_t s) { (void)b; (void)s; say(l); return pressed(id); }
static int b_card(const SprUiBuilder *b, const char *id, const char *t, const char *txt, const SprUiIcon *ic, uint32_t tone) { (void)b; (void)id; (void)t; (void)txt; (void)ic; (void)tone; return 0; }
static void b_lbegin(const SprUiBuilder *b, const char *id, const char *e) { (void)b; (void)id; (void)e; }
static int b_litem(const SprUiBuilder *b, const char *id, const char *t, const char *det, const SprUiIcon *ic, int32_t bg, const char *const *a, int n) { (void)b; (void)ic; (void)bg; (void)a; say(t); say(det); return n > 0 && pressed(id); }
static int b_litem2(const SprUiBuilder *b, const SprUiListItem *it) { (void)b; say(it->title); say(it->detail); if (it->n_actions > 0) say(it->actions[0]); return it->n_actions > 0 && pressed(it->id); }
static void b_lend(const SprUiBuilder *b) { (void)b; }
static void b_progress(const SprUiBuilder *b, const char *l, float f, const char *t, uint32_t tone) { (void)b; (void)l; (void)f; (void)t; (void)tone; }
static int b_ask(const SprUiBuilder *b, const char *id, const char *t, const char *txt, const char *const *a, int n, uint32_t s) { (void)b; (void)txt; (void)a; (void)n; (void)s; say(t); return pressed(id); }
static void b_doc(const SprUiBuilder *b, const char *id) { (void)b; (void)id; }
static const char *b_tr(const SprUiBuilder *b, const char *k, const char *en) { (void)b; (void)k; return en; }
static const char *b_trf(const SprUiBuilder *b, const char *k, const char *en, const char *const *n, const char *const *v, int cnt) { (void)b; (void)k; (void)n; (void)v; (void)cnt; return en; }
static void b_col(const SprUiBuilder *b, const SprUiColumn *c) { (void)b; (void)c; }
static void b_cols_end(const SprUiBuilder *b) { (void)b; }
static void b_heading(const SprUiBuilder *b, const char *t) { (void)b; say(t); g_ui_headings++; }

static SprUiBuilder g_fake_builder = {
    .size = sizeof g_fake_builder,
    .host = SPR_UI_HOST_GAME,
    .scale = 1.0f,
    .opened = 1,
    .language = "en",
    .profile_name = "TestProfile",
    .section = b_section,
    .text = b_text,
    .busy = b_busy,
    .spacer = b_spacer,
    .disabled = b_disabled,
    .row_toggle = b_toggle,
    .row_choice = b_choice,
    .row_text = b_text1,
    .row_action = b_action,
    .button = b_button,
    .card = b_card,
    .list_begin = b_lbegin,
    .list_item = b_litem,
    .list_end = b_lend,
    .list_item2 = b_litem2,
    .row_text2 = b_text2,
    .progress = b_progress,
    .ask = b_ask,
    .document = b_doc,
    .tr = b_tr,
    .trf = b_trf,
    .column = b_col,
    .columns_end = b_cols_end,
    .heading = b_heading,
};

static const void *fake_extension(const char *name, uint32_t version) {
    if (name && !strcmp(name, SPR_UI_EXT_NAME) && version == SPR_UI_VERSION) return &g_fake_ui;
    return NULL;
}

static SprPluginApi make_fake_api(const char *game_version) {
    SprPluginApi api;
    memset(&api, 0, sizeof api);
    api.size = sizeof api;
    api.version = SPR_PLUGIN_API_VERSION;
    api.port_version = "0.1.0-test";
    api.game_version = game_version;
    api.game_id = "test";
    api.mod_dir = g_tmp_dir;
    api.mod_name = "raidersmp";
    api.language = "en";
    api.cfg_get = fake_cfg_get;
    api.log = fake_log;
    api.guest_symbol = fake_guest_symbol;
    api.module_base = fake_module_base;
    api.override_symbol = fake_override_symbol;
    api.stock = fake_stock;
    api.override_address = fake_override_address;
    api.on_game_loaded = fake_on_game_loaded;
    api.on_module_loaded = fake_on_module_loaded;
    api.call = fake_call;
    api.call_original = fake_call_original;
    api.current_cpu = fake_current_cpu;
    api.core_away = fake_core_away;
    api.core_back = fake_core_back;
    api.vreg_get = fake_vreg_get;
    api.vreg_set = fake_vreg_set;
    api.fiber_to_thread = fake_fiber_to_thread;
    api.guest_alloc = fake_guest_alloc;
    api.guest_free = fake_guest_free;
    api.mem_thaw = fake_mem_thaw;
    api.menu_open = fake_menu_open;
    api.notice = fake_notice;
    api.on_guest_frame = fake_on_guest_frame;
    api.on_exit = fake_on_exit;
    api.setting_get = fake_setting_get;
    api.setting_set = fake_setting_set;
    api.extension = fake_extension;
    return api;
}

// Builds the page until it says this: 1.
static int says(SprUiBuildFn build, const char *text, int ms) {
    for (int t = 0; t < ms; t += 50) {
        g_said[0] = 0;
        build(&g_fake_builder, g_account_build_user);
        g_fake_builder.opened = 0;
        if (strstr(g_said, text)) return 1;
        plat_sleep_ms(50);
    }
    fprintf(stderr, "the page never says \"%s\", but:\n%s\n", text, g_said);
    return 0;
}

static int page_says(const char *text, int ms) { return says(g_account_build_fn, text, ms); }

static int is(const char *key, const char *value) {
    char v[1024];
    fake_setting_get(key, v, sizeof v);
    if (strcmp(v, value)) fprintf(stderr, "%s is \"%s\", not \"%s\"\n", key, v, value);
    return !strcmp(v, value);
}

static void clean_text(void) {
    static const char *const both[][2] = {
        {"a=candidate:1 1 UDP 2122317823 192.168.0.12 50312 typ host", "a=candidate:1 1 UDP 2122317823 <address> 50312 typ host"},
        {"1.2.3.4:5000 <-> (10.0.0.1), 8.8.8.8.", "<address>:5000 <-> (<address>), <address>."},
        {"peer=2001:db8::12:5 fe80::1%3 [::1]:80 ::ffff:1.2.3.4", "peer=<address> <address>%3 [<address>]:80 <address>"},
        {"remote:2001:db8:0:1:2:3:4:5: refused", "remote:<address>: refused"},
        {"GET https://play.example.net:7000/seat/v1/status failed", "GET https://<address>/seat/v1/status failed"},
        {"http://1.2.3.4:7002, http://[2001:db8::1]:80/x", "http://<address>, http://<address>/x"},
        {"https://github.com@evil.example.net/ https://notgithub.com/", "https://<address>/ https://<address>/"},
        {"https://id.infinitymp.dev/a https://api.github.com/b", NULL},
        {"[12:30:11.250] 2026-12-26 12:30:11 Windows 10.0.26300, driver 32.0.15.7270, v1.1.1, 1.2.3.4.5", NULL},
        {"std::string Foo::bar 1:2 ::", NULL}, {"", NULL},
    };
    char got[300];
    for (size_t i = 0; i < sizeof both / sizeof both[0]; i++) {
        mod_clean(both[i][0], got, sizeof got);
        const char *want = both[i][1] ? both[i][1] : both[i][0];
        if (strcmp(got, want)) fprintf(stderr, "FAIL mod_clean: %s\n  is     %s\n  not    %s\n", both[i][0], got, want), failures++;
    }
    mod_clean("::1 ::1", got, 6);   // no room: cut, never past the end
    CHECK(!strcmp(got, "<addr"));

    // a log: only this version's, line by line, and without what is too long for one
    static const char from[] = "raidersmp-test-from.log", to[] = "raidersmp-test-to.log";
    FILE *f = fopen(from, "wb");
    CHECK(f != NULL);
    if (!f) return;
    fputs("RaidersMP 9.9.9 on SPR-Recomp-Project\r\nfrom 1.2.3.4\r\n", f);
    for (int i = 0; i < 5000; i++) fputs("5.6.7.8 ", f);
    fputs("\nthe end", f);
    fclose(f);
    static char all[100000];
    CHECK(!mod_clean_copy(from, to, "RaidersMP 9.9.8 on") && (f = fopen(to, "rb")) == NULL);
    CHECK(mod_clean_copy(from, to, "RaidersMP 9.9.9 on") && (f = fopen(to, "rb")) != NULL);
    if (f) {
        all[fread(all, 1, sizeof all - 1, f)] = 0;
        fclose(f);
        CHECK(!strncmp(all, "RaidersMP 9.9.9 on SPR-Recomp-Project\r\nfrom <address>\r\n<address> ", 57));
        CHECK(!strstr(all, "5.6.7") && strstr(all, " (cut)\nthe end"));
    }
    remove(from), remove(to);
    CHECK(!mod_clean_copy(from, to, NULL));   // there is none
}

// 9. A PIN stays with the place it is for, in the settings of 0.2.x
static void test_accounts(void) {
    const char *infinity = "https://id.example", *one = "https://one.example", *two = "https://two.example";
    OwnAccount a;
    plat_setenv("RAIDERSMP_PIN_NAME", "");
    plat_setenv("RAIDERSMP_PIN", "");
    plat_setenv("RAIDERSMP_CONSENT18", "");
    plat_setenv("RAIDERSMP_SEAT", "");
    g_nsettings = 0;
    // as 0.2.2 leaves it for a player who signed in with Discord on Infinity's server
    const char *key = "d.01234567.0123456789abcdef0123456789abcdef";
    fake_setting_set("seat", one);
    fake_setting_set("identity", infinity);
    fake_setting_set("pin_name", "Ann");
    fake_setting_set("pin", key);
    fake_setting_set("consent18", "1");
    fake_setting_set("pin_discord", "1");
    CHECK(!own_read(one, &a) && !a.pin[0]);          // Infinity's: not for the server to see
    own_select(one, infinity, 0);                       // nothing changed: nothing is touched
    CHECK(is("pin_name", "Ann") && is("pin", key) && is("pin_discord", "1") && is("acct.list", ""));

    own_select(two, "", 0);                             // a server with accounts of its own
    CHECK(is("seat", two) && is("identity", "") && is("pin_name", "") && is("pin", "") && is("pin_discord", ""));
    CHECK(!own_read(two, &a) && !a.pin[0]);
    snprintf(a.name, sizeof a.name, "Bob"), snprintf(a.pin, sizeof a.pin, "246810"), a.consent = 1;
    own_keep(two, &a);
    CHECK(is("pin_name", "Bob") && is("pin", "246810") && is("consent18", "1"));
    CHECK(own_read(two, &a) && !strcmp(a.pin, "246810") && a.consent);
    CHECK(!own_read(one, &a) && !a.pin[0]);          // nor for another server

    own_select(one, infinity, 0);                       // back: as 0.2.2 left it
    CHECK(is("seat", one) && is("identity", infinity) && is("pin_name", "Ann") && is("pin", key) && is("consent18", "1") && is("pin_discord", "1"));
    CHECK(own_read(two, &a) && !strcmp(a.name, "Bob") && !strcmp(a.pin, "246810"));

    // the server in use moves from Infinity's accounts to its own, under the same address
    own_select(one, "", 0);
    CHECK(is("identity", "") && is("pin", "") && !own_read(one, &a));

    own_select(two, "", 0);
    own_forget(two);
    CHECK(is("pin_name", "") && is("pin", "") && !own_read(two, &a));

    own_follow(one, infinity);                       // about a server that isn't in use any more
    CHECK(is("seat", two) && is("identity", ""));
    snprintf(a.name, sizeof a.name, "Bob"), snprintf(a.pin, sizeof a.pin, "246810"), a.consent = 1;
    own_keep(two, &a);
    own_policy_changed(two);
    CHECK(own_read(two, &a) && !a.consent && !strcmp(a.pin, "246810") && is("consent18", "0"));
    own_forget(two);
    char list[400];
    fake_setting_get("acct.list", list, sizeof list);
    CHECK(strlen(list) == 16);                       // only Infinity's is still kept
}

// 10. Whose choice the server in use was, and the accounts of the official one, whatever its address is
#define AT(port) "http://raidersmp.localhost:" port   // online.py says why it is this name alone
int net_test_silent(void);   // net.c: a server in use didn't answer
void net_test_list(const char *const *servers);   // net.c: address, "1" for an official one, ...
#define LIST(...) net_test_list((const char *const[]){__VA_ARGS__, NULL})
static void keeps(const char *slot, const char *server, const char *name, const char *pin) {   // as 0.3.1 does
    const char *const all[][2] = {{"server", server}, {"name", name}, {"pin", pin}, {"consent", "1"}};
    for (int i = 0; i < 4; i++) {
        char key[48];
        snprintf(key, sizeof key, "acct.%s.%s", slot, all[i][0]);
        fake_setting_set(key, all[i][1]);
    }
    fake_setting_set("acct.list", slot);
}
static void test_official(void) {
    const char *old = "https://old.example", *now = "https://new.example", *other = "https://other.example", *infinity = "https://id.example";
    const char *first = "ce5c64ee9b247a1c";   // the slot of the official server up to 0.3.1
    char base[256];
    OwnAccount a;
    g_nsettings = 0;
    LIST(now, "1", other, "0");
    CHECK(own_seat(base, sizeof base) == OWN_NOT_CHOSEN && !base[0]);
    own_remember(now);
    CHECK(own_seat(base, sizeof base) == OWN_NOT_CHOSEN && !strcmp(base, now));
    own_follow(now, infinity);                       // the server said whose accounts it takes
    CHECK(own_seat(base, sizeof base) == OWN_FIRST && is("seat", now));
    g_nsettings = 0;
    fake_setting_set("seat", other);                 // 0.3.1 left it
    CHECK(own_seat(base, sizeof base) == OWN_BY_LIST && !strcmp(base, other));
    own_select(other, "", 1);
    CHECK(own_seat(base, sizeof base) == OWN_KEPT);
    own_select(other, "", 0);                        // again, after a friend
    CHECK(own_seat(base, sizeof base) == OWN_KEPT);
    own_select(now, "", 0);
    CHECK(own_seat(base, sizeof base) == OWN_BY_LIST);
    fake_setting_set("seat", other);                 // a launcher
    own_follow(other, "");
    CHECK(own_seat(base, sizeof base) == OWN_KEPT);
    CHECK(own_official(now) && !own_official(other));
    LIST(now, "0", other, "1");
    CHECK(!own_official(now) && own_official(other));

    // the account from before 0.3.2, under another address of the official server
    g_nsettings = 0;
    fake_setting_set("seat", old);
    fake_setting_set("pin_name", "Rafa");
    fake_setting_set("pin", "222222");
    fake_setting_set("consent18", "1");
    keeps(first, old, "Rafa", "222222");
    LIST(now, "0", other, "0");
    CHECK(own_read(old, &a) && !own_read(now, &a) && !own_read(other, &a));   // not official: never
    LIST(now, "1", other, "0");
    CHECK(own_read(now, &a) && !strcmp(a.pin, "222222") && !own_read(other, &a));
    own_select(now, "", 0);
    CHECK(is("seat", now) && is("pin_name", "Rafa") && is("pin", "222222") && is("consent18", "1"));   // 0.3.1 reads these
    own_remember(now);
    own_select(other, "", 0);
    CHECK(is("pin", "") && own_read(now, &a) && !strcmp(a.pin, "222222"));
    CHECK(is("acct.ce5c64ee9b247a1c.pin", "222222"));  // and where it was
    // it moves once more: found by the address that the list had last
    LIST("https://third.example", "1");
    CHECK(own_read("https://third.example", &a) && !strcmp(a.name, "Rafa"));
    // two official servers at once are two servers
    LIST("https://third.example", "1", now, "1", old, "1");
    CHECK(!own_read("https://third.example", &a) && own_read(now, &a));
    // signed out: under no address any more
    LIST(now, "1");
    own_forget(now);
    CHECK(!own_read(now, &a) && is("acct.ce5c64ee9b247a1c.pin", "") && is("pin", ""));
    // after two moves, with the same gamertag and PIN on a server that isn't the official one: that one stays, and the
    // account is under none of the official server's addresses, for this version or for 0.3.1
    const char *third = "https://third.example";
    g_nsettings = 0;
    fake_setting_set("seat", old);
    keeps(first, old, "Rafa", "222222");
    keeps("55da767b3da7e096", "https://older.example", "rafa", "222222");
    LIST(now, "1", other, "0");
    own_select(other, "", 0);
    CHECK(own_read(now, &a));
    own_keep(other, &a);
    own_select(now, "", 0);
    own_remember(now);
    LIST(third, "1", other, "0");
    own_select(third, "", 0);
    own_remember(third);
    CHECK(own_read(third, &a) && is("pin", "222222"));
    own_forget(third);
    CHECK(!own_read(third, &a) && is("pin", "") && is("pin_name", ""));
    CHECK(is("acct.ce5c64ee9b247a1c.pin", "") && is("acct.55da767b3da7e096.pin", ""));
    CHECK(own_read(other, &a) && !strcmp(a.pin, "222222"));
    LIST(now, "1", other, "0");
    CHECK(!own_read(now, &a));
    int pins = 0;
    for (int i = 0; i < g_nsettings; i++) pins += !strcmp(g_settings[i].v, "222222");
    CHECK(pins == 1);
    // another player's account in the older slot stays, and isn't signed in by itself
    g_nsettings = 0;
    fake_setting_set("seat", now);
    keeps(first, old, "Luz", "333333");
    snprintf(a.name, sizeof a.name, "Rafa"), snprintf(a.pin, sizeof a.pin, "222222"), a.consent = 1;
    own_keep(now, &a);
    own_forget(now);
    CHECK(!own_read(now, &a) && is("pin", "") && is("acct.ce5c64ee9b247a1c.name", "Luz") && is("acct.ce5c64ee9b247a1c.pin", "333333"));
    snprintf(a.name, sizeof a.name, "Rafa"), snprintf(a.pin, sizeof a.pin, "222222"), a.consent = 1;
    own_keep(now, &a);
    CHECK(own_read(now, &a) && !strcmp(a.name, "Rafa"));

    own_remember(now);
    net_test_list((const char *const[]){NULL});
    CHECK(own_official(now) && !own_official(other));  // what the list said last
    g_nsettings = 0;
}

// 11. An account's PIN, where the server's address changes under it
static int pins(const char *pin) {   // how many settings have it
    int n = 0;
    for (int i = 0; i < g_nsettings; i++) n += !strcmp(g_settings[i].v, pin);
    return n;
}
static void test_whose_pin(void) {
    const char *old = "https://old.example", *now = "https://new.example", *other = "https://other.example";
    OwnAccount a;
    // the official server moved, and the player still is, or is again, at the old address: signed out there is signed out
    for (int known = 0; known < 2; known++) {
        g_nsettings = 0;
        LIST(old, "1", other, "0");
        own_select(old, "", 0);
        own_remember(old);
        snprintf(a.name, sizeof a.name, "Rafa"), snprintf(a.pin, sizeof a.pin, "222222"), a.consent = 1;
        own_keep(old, &a);
        snprintf(a.name, sizeof a.name, "Luz"), snprintf(a.pin, sizeof a.pin, "333333");
        own_keep(other, &a);
        LIST(now, "1", other, "0");
        own_select(now, "", 0);
        own_remember(now);
        CHECK(own_read(now, &a) && !strcmp(a.pin, "222222"));
        own_select(old, "", 0);
        if (!known) net_test_list((const char *const[]){NULL});   // no list yet
        CHECK(own_read(old, &a) && !strcmp(a.pin, "222222"));
        own_forget(old);
        CHECK(!own_read(old, &a) && !own_read(now, &a) && !pins("222222") && own_read(other, &a) && !strcmp(a.pin, "333333"));
    }
    // a launcher wrote another server, and nothing else. noted: 0.3.2 had been there; else 0.3.1 left the settings
    for (int noted = 0; noted < 2; noted++) {
        g_nsettings = 0;
        LIST(old, "0", other, "0");
        own_select(old, "", 0);
        snprintf(a.name, sizeof a.name, "Rafa"), snprintf(a.pin, sizeof a.pin, "222222"), a.consent = 1;
        own_keep(old, &a);
        CHECK(is("pin_server", old));
        if (!noted) fake_setting_set("pin_server", "");
        fake_setting_set("seat", other);
        CHECK(!own_read(other, &a) && !a.pin[0] && is("pin", "") && is("pin_name", ""));
        CHECK(own_read(old, &a) && !strcmp(a.pin, "222222") && pins("222222") == 1);
        own_follow(other, "");
        CHECK(!own_read(other, &a) && pins("222222") == 1);
        fake_setting_set("seat", old);                 // and back
        CHECK(own_read(old, &a) && !strcmp(a.pin, "222222"));
        own_select(old, "", 0);
        // with an account beside it: that one is for the server it wrote
        fake_setting_set("seat", other);
        fake_setting_set("pin_name", "Luz");
        fake_setting_set("pin", "333333");
        CHECK(own_read(other, &a) && !strcmp(a.name, "Luz") && !strcmp(a.pin, "333333"));
    }
    // the same to the server that the player had been on before that: its own account is taken
    g_nsettings = 0;
    own_select(other, "", 0);
    snprintf(a.name, sizeof a.name, "Luz"), snprintf(a.pin, sizeof a.pin, "333333"), a.consent = 1;
    own_keep(other, &a);
    own_select(old, "", 0);
    snprintf(a.name, sizeof a.name, "Rafa"), snprintf(a.pin, sizeof a.pin, "222222");
    own_keep(old, &a);
    fake_setting_set("seat", other);
    CHECK(own_read(other, &a) && !strcmp(a.pin, "333333") && is("pin", "333333"));

    // an address of the player's own network is never given up by the mod itself
    static const char *const home[] = {"http://127.0.0.1:7002", "http://localhost:7002", "http://10.1.2.3", "http://172.16.0.9:1", "http://172.31.0.9",
        "http://192.168.1.5:7002", "http://169.254.7.7", "http://[fd00::5]:7002", "http://[fe80::1]", "http://Nas.Local:7002", "http://server"};
    static const char *const away[] = {"http://172.32.0.1", "http://192.169.1.1", "http://11.0.0.1:7002", "https://play.example", "http://10.example",
        "http://[2001:db8::1]", "https://notlocal.example"};
    char base[256];
    for (size_t i = 0; i < sizeof home / sizeof *home; i++) {
        g_nsettings = 0;
        fake_setting_set("seat", home[i]);
        CHECK(own_seat(base, sizeof base) == OWN_KEPT);
    }
    for (size_t i = 0; i < sizeof away / sizeof *away; i++) {
        g_nsettings = 0;
        fake_setting_set("seat", away[i]);
        CHECK(own_seat(base, sizeof base) == OWN_BY_LIST);
    }
    g_nsettings = 0;
    uint32_t least = UINT32_MAX, most = 0;
    for (int i = 0; i < 200; i++) {
        const uint32_t ms = net_later(15000);
        if (ms < least) least = ms;
        if (ms > most) most = ms;
    }
    CHECK(least >= 15000 && most <= 18750 && most > least);
    net_test_list((const char *const[]){NULL});
}

// 12. The player's server doesn't answer and another one stands in: no setting changes, and the next start is on the player's
static void test_stands_in(void) {
    const char *now = "https://new.example", *other = "https://other.example", *infinity = "https://id.example";
    static char keys[96][2][1024];
    char base[256];
    OwnAccount a;
    g_nsettings = 0;
    LIST(now, "1");
    own_select(other, "", OWN_SAID_LIST);
    snprintf(a.name, sizeof a.name, "Rafa"), snprintf(a.pin, sizeof a.pin, "222222"), a.consent = 1;
    own_keep(other, &a);
    const int n = g_nsettings;
    CHECK(sizeof g_settings[0].v <= sizeof keys[0][1]);
    for (int i = 0; i < n; i++) snprintf(keys[i][0], sizeof keys[i][0], "%s", g_settings[i].k), snprintf(keys[i][1], sizeof keys[i][1], "%s", g_settings[i].v);
    own_stand_in(now, "");
    CHECK(own_standing_in() && own_seat(base, sizeof base) == OWN_BY_LIST && !strcmp(base, now));
    CHECK(!own_read(now, &a) && !a.pin[0]);              // the PIN is for the server that is gone
    own_follow(now, infinity);
    own_follow(other, infinity);                         // a late answer of that one
    snprintf(a.name, sizeof a.name, "Luz"), snprintf(a.pin, sizeof a.pin, "333333"), a.consent = 1;
    own_keep(now, &a);                                   // the player signs in on the one that stands in
    CHECK(own_read(now, &a) && !strcmp(a.pin, "333333") && own_read(other, &a) && !strcmp(a.pin, "222222"));
    own_forget(now);
    CHECK(!own_read(now, &a) && !pins("333333"));
    for (int i = 0; i < n; i++) CHECK(is(keys[i][0], keys[i][1]));
    own_stand_in("", "");                                // the next start
    CHECK(!own_standing_in() && own_seat(base, sizeof base) == OWN_BY_LIST && !strcmp(base, other));
    CHECK(own_read(other, &a) && !strcmp(a.pin, "222222"));
    own_stand_in(now, "");
    own_select(now, infinity, OWN_SAID_LIST);            // the player makes it theirs
    CHECK(!own_standing_in() && is("seat", now) && is("seat_by", "list https://new.example"));
    CHECK(own_read(other, &a) && !strcmp(a.pin, "222222"));

    CHECK(own_older_official(AT("3")) && !own_older_official(now) && !own_older_official(""));
    net_silent(other);
    net_answered(now);
    CHECK(net_test_silent());
    net_answered(other);
    CHECK(!net_test_silent());

    // signed out while the official server is listed under two addresses: nobody is signed in again when the old one is gone
    const char *old = "https://old.example", *next = "https://next.example";
    for (int both = 0; both < 2; both++) {
        g_nsettings = 0;
        LIST(old, "1");
        own_select(old, "", OWN_SAID_LIST);
        own_remember(old);
        snprintf(a.name, sizeof a.name, "Rafa"), snprintf(a.pin, sizeof a.pin, "222222"), a.consent = 1;
        own_keep(old, &a);
        LIST(now, "1");
        own_select(now, "", OWN_SAID_LIST);
        own_remember(now);
        LIST(now, "1", old, both ? "1" : "0");           // it is there once more
        CHECK(own_read(now, &a));
        own_forget(now);
        CHECK(!own_read(now, &a) && own_read(old, &a));  // the other server's stays
        LIST(now, "1");
        CHECK(!own_read(now, &a) && !a.pin[0]);
        LIST(next, "1");                                 // and the server moves once more
        CHECK(!own_read(next, &a));
        own_remember(next);
        CHECK(!own_read(next, &a));
        LIST(now, "1");
        snprintf(a.name, sizeof a.name, "Luz"), snprintf(a.pin, sizeof a.pin, "333333"), a.consent = 1;
        own_keep(now, &a);
        CHECK(own_read(now, &a) && !strcmp(a.name, "Luz"));
        LIST(next, "1");
        own_remember(now), own_remember(next);
        CHECK(!own_read(next, &a) || !strcmp(a.name, "Luz"));
    }
    g_nsettings = 0;
    net_test_list((const char *const[]){NULL});
}

static int opens(SprUiBuildFn build, const char *text) {   // the page is opened, and says this at once
    g_fake_builder.opened = 1;
    g_said[0] = 0;
    build(&g_fake_builder, g_account_build_user);
    g_fake_builder.opened = 0;
    return strstr(g_said, text) != NULL;
}

// One player of tests/online.py, with Infinity's library in dir.
//   host     is on the server, and invites Bob until Bob plays there
//   guest    has a server that is gone: takes the invitation, to one that Infinity lists
//   stale    is started to play on a server that Infinity doesn't list: told so, and stays where they were
//   late     is started to play on a server, and the list can't be read at first: taken there once it can
//   fresh    has no server yet, and Infinity lists some: gets the official one that answers. Is started as stale is
//   community, alone   have no server yet, and the list has no official one, or can't be read: told so
//   again    has none either, but knows the official one from before
//   lost     has a server that is gone, and isn't in the list any more: the official one stands in for it
//   away, returns   the same with a server that has accounts of its own, and the next start, when it is back: on it again
//   moves    has an older address of the official server: gets the one that it has now
//   older, there   are started to play at such an address: taken to where it is now, or there already
//   typed    the same, but typed it: stays
//   home     has one of its own network, which is off, and no version noted who chose it: stays
//   back     has one that isn't in the list, and was gone for a while: stays there
//   banned, nobody   can't play with Infinity, and is told why
//   refused  is signed in, and this server doesn't let them in
//   wrong    has a wrong PIN on a server with accounts of its own
//   leaves   signs out while the game is online, for longer than the server takes to ask Infinity about its players
//   policy   plays on a server with accounts of its own, whose privacy policy changed
static int online(const char *dir, const char *role, const char *server) {
    int host = !strcmp(role, "host"), guest = !strcmp(role, "guest"), fresh = !strcmp(role, "fresh");
    const char *gone = AT("9"), *elsewhere = AT("5") " isn't in the server list, so nothing changed.";
    const char *msg = NULL;
    char data[600], base[256], name[32], why[256];
    snprintf(g_tmp_dir, sizeof g_tmp_dir, "%s", dir);
    snprintf(data, sizeof data, "%s/data", dir);
    plat_setenv("RAIDERSMP_DATA_DIR", data);
    plat_setenv("RAIDERSMP_UPDATE_API", "http://127.0.0.1:9");
    const int home = !strcmp(role, "home");
    const char *nowhere = home ? "http://127.0.0.1:9" : AT("2");   // not in the list
    const int away = !strcmp(role, "away"), returns = !strcmp(role, "returns"), moves = !strcmp(role, "moves"), older = !strcmp(role, "older");
    const int late = !strcmp(role, "late"), typed = !strcmp(role, "typed"), lost = !strcmp(role, "lost"), again = !strcmp(role, "again");
    const int back = !strcmp(role, "back");
    char alias[256] = "";   // the same server, at an address that isn't in the list
    if (back) CHECK(plat_getenv("RAIDERSMP_TEST_AT", alias, sizeof alias));
    const int none = fresh || again || !strcmp(role, "community") || !strcmp(role, "alone");
    if (!none) fake_setting_set("seat", guest ? gone : moves ? AT("3") : late || typed || lost || home || older ? nowhere : back ? alias : server);
    if (late || typed) fake_setting_set("seat_by", "typed " AT("2"));
    if (again) fake_setting_set("official", server);
    if (!strcmp(role, "policy")) {
        fake_setting_set("pin_name", "Rafa");
        fake_setting_set("pin", "222222");
        fake_setting_set("consent18", "1");
    } else if (!strcmp(role, "wrong")) {
        fake_setting_set("pin_name", "Luz");
        fake_setting_set("pin", "999999");
        fake_setting_set("consent18", "1");
    } else {   // what 0.2.2 left: it must go nowhere
        fake_setting_set("identity", "https://id.example");
        fake_setting_set("pin_name", "Old");
        fake_setting_set("pin", "135790");
    }

    char at[256] = "", between[600], line[1200];   // away and returns: the player's server, and their settings from one start to the next
    if (away || returns) CHECK(plat_getenv("RAIDERSMP_TEST_AT", at, sizeof at));
    snprintf(between, sizeof between, "%s/../settings-of-two-starts", dir);
    if (away) {
        uint64_t h = 1469598103934665603ull;
        for (const char *p = at; *p; p++) h = (h ^ (uint64_t)(unsigned char)*p) * 1099511628211ull;
        char slot[20], by[300];
        snprintf(slot, sizeof slot, "%016llx", (unsigned long long)h);
        snprintf(by, sizeof by, "list %s", at);
        g_nsettings = 0;
        const char *const all[][2] = {{"seat", at}, {"seat_by", by}, {"pin_server", at}, {"pin_name", "Rafa"}, {"pin", "222222"}, {"consent18", "1"}};
        for (int i = 0; i < 6; i++) fake_setting_set(all[i][0], all[i][1]);
        keeps(slot, at, "Rafa", "222222");
    } else if (returns) {
        g_nsettings = 0;
        FILE *f = fopen(between, "rb");
        CHECK(f != NULL);
        while (f && fgets(line, sizeof line, f)) {
            char *eq = strchr(line, '=');
            line[strcspn(line, "\n")] = 0;
            if (eq) *eq = 0, fake_setting_set(line, eq + 1);
        }
        if (f) fclose(f);
    }

    SprPluginApi api = make_fake_api("1.1.0");
    CHECK(spr_plugin_init(&api, SPR_PLUGIN_API_VERSION, &msg) == 0);
    g_loaded_cb(g_loaded_user);
    g_mod_cb("nro", 0x7001e00000ull, 0x1800000ull, g_mod_user);
    g_frame_cb(&g_cpu, 1, g_frame_user);
    CHECK(!net_missing() && g_account_build_fn && g_friends_build_fn);

    if (host) {
        uint64_t from = plat_ms();
        CHECK(seat_ticket_wait(20000) == 1 && g_cfg.ticket[0] && plat_ms() - from < 4000);
        CHECK(page_says("Seated and ready", 5000));
        CHECK(says(g_friends_build_fn, "Bob\nraidersmp\nInvite", 20000));   // has the game open, and is on no server
        // the game's own friend list has Bob, by the account id that the lobby server computes for the name
        SprCpu c = {0};
        static uint64_t ids[300];
        static uint8_t records[2 * 0x200];
        int count = -1;
        c.x[0] = (uint64_t)(uintptr_t)&count, c.x[1] = (uint64_t)(uintptr_t)ids, c.x[3] = 300;
        online_test_lookup("_ZN2nn7friends13GetFriendListEPiPNS_7account23NetworkServiceAccountIdEiiRKNS0_12FriendFilterE")(&c);
        CHECK(c.x[0] == 0 && count == 1 && ids[0] && !(ids[0] >> 63));
        ids[1] = 12345;   // nobody's
        memset(records, 0xff, sizeof records);
        c.x[0] = (uint64_t)(uintptr_t)records, c.x[1] = (uint64_t)(uintptr_t)ids, c.x[2] = 2;
        online_test_lookup("_ZN2nn7friends16UpdateFriendInfoEPNS0_6FriendEPKNS_7account23NetworkServiceAccountIdEi")(&c);
        CHECK(c.x[0] == 0 && !memcmp(records + 0x10, ids, 8) && !strcmp((char *)records + 0x18, "Bob") && records[0x128] == 1);
        CHECK(!records[0x200 + 0x18] && !records[0x200 + 0x128]);
        g_press = "fr.Bob";
        CHECK(says(g_friends_build_fn, "Bob\nraidersmp\nJoin", 40000));     // is on one
        CHECK(!g_press);
    } else if (guest) {
        CHECK(page_says("Bob", 10000));
        CHECK(seat_status(base, sizeof base, NULL, 0, NULL, 0) != SEAT_SEATED && is("seat", gone));
        CHECK(says(g_friends_build_fn, "Invitations", 30000));
        g_press = "inv.*";    // Join
        CHECK(says(g_friends_build_fn, "Your friends", 100) && !g_press);
        CHECK(page_says("Seated and ready", 20000));
        CHECK(is("seat", server) && is("pin_name", "") && is("pin", ""));
        CHECK(noticed("you play on test now") == 1 && !noticed("isn't in the server list"));
        plat_sleep_ms(5000);  // Ann sees it
    } else if (!strcmp(role, "stale")) {
        for (int t = 0; t < 20000 && !noticed(elsewhere); t += 100) plat_sleep_ms(100);
        CHECK(noticed(elsewhere) == 1);
        // the address is there until the Account page, where it can be typed, was open with it
        CHECK(opens(g_friends_build_fn, elsewhere) && opens(g_friends_build_fn, elsewhere));
        CHECK(opens(g_account_build_fn, elsewhere) && page_says(elsewhere, 100));
        CHECK(!opens(g_account_build_fn, elsewhere) && !opens(g_friends_build_fn, elsewhere));
        CHECK(page_says("Seated and ready", 20000) && is("seat", server) && !noticed("you play on"));
    } else if (lost || away) {
        CHECK(page_says("Seated and ready", 40000) && is("seat", lost ? nowhere : at));
        CHECK(noticed("your server doesn't answer. You play on test for now.") == 1 && !noticed("you play on") && !noticed("server list"));
        CHECK(seat_status(base, sizeof base, name, sizeof name, NULL, 0) == SEAT_SEATED && !strcmp(base, server) && !strcmp(name, "Eve"));
        for (int t = 0; t < 5000 && !is("official", server); t += 100) plat_sleep_ms(100);
        CHECK(is("official", server));
        if (lost) CHECK(is("seat_by", ""));
        if (away) {
            CHECK(is("pin_name", "Rafa") && is("pin", "222222") && is("pin_server", at) && is("identity", "") && pins("222222") == 2);
            FILE *f = fopen(between, "wb");
            CHECK(f != NULL);
            for (int i = 0; f && i < g_nsettings; i++) fprintf(f, "%s=%s\n", g_settings[i].k, g_settings[i].v);
            if (f) fclose(f);
        }
    } else if (returns) {
        CHECK(page_says("Seated and ready", 40000) && is("seat", at) && is("pin", "222222"));
        CHECK(seat_status(base, sizeof base, name, sizeof name, NULL, 0) == SEAT_SEATED && !strcmp(base, at) && !strcmp(name, "Rafa"));
        CHECK(!noticed("for now") && !noticed("you play on"));
    } else if (moves || older) {
        CHECK(page_says("Seated and ready", 40000) && is("seat", server));
        CHECK(noticed("you play on test now") == 1 && !noticed("for now") && !noticed("server list"));
    } else if (!strcmp(role, "there")) {
        CHECK(page_says("Seated and ready", 20000));
        plat_sleep_ms(4000);
        CHECK(is("seat", server) && !noticed("you play on") && !noticed("server list") && !noticed("No server answers"));
    } else if (late) {
        CHECK(page_says("Seated and ready", 40000) && is("seat", server));
        CHECK(noticed("you play on test now") == 1 && !noticed("server list"));
        for (int t = 0; t < 5000 && !is("official", server); t += 100) plat_sleep_ms(100);
        CHECK(is("official", server));
    } else if (typed || home) {
        plat_sleep_ms(15000);   // asked for three times
        CHECK(seat_status(base, sizeof base, NULL, 0, NULL, 0) == SEAT_WAITING && is("seat", nowhere) && is("official", server));
    } else if (back) {
        // (no seat there: the ticket is for the name that is in the list)
        CHECK(page_says("identity token for another server", 20000) && is("seat", alias));
        net_silent(alias);
        plat_sleep_ms(6000);
        CHECK(is("seat", alias) && is("official", server) && !noticed("you play on"));
    } else if (again) {
        CHECK(page_says("Seated and ready", 20000) && is("seat", server));
    } else if (!strcmp(role, "alone")) {
        CHECK(page_says("The server list can't be read. Trying again...", 20000) && seat_ticket_wait(1000) == 0 && is("seat", ""));
    } else if (!strcmp(role, "community")) {
        CHECK(page_says("There is no official server right now. Choose a server below.", 20000) && page_says("Alive", 100));
        plat_sleep_ms(3000);
        CHECK(is("seat", "") && is("official", ""));
    } else if (fresh) {
        CHECK(page_says("Seated and ready", 30000));
        CHECK(is("seat", server) && is("pin", ""));
        CHECK(page_says("Down, and official", 100) && page_says("test, 1/50, ", 100));
        CHECK(noticed(elsewhere) == 1 && page_says(elsewhere, 100));   // the first server didn't wipe it
    } else if (!strcmp(role, "banned")) {
        CHECK(seat_ticket_wait(20000) == 0);
        CHECK(page_says("banned", 10000));   // Infinity itself says it: no server is asked
        CHECK(page_says("Signing out and in again may help.", 100));
        CHECK(seat_status(base, sizeof base, NULL, 0, NULL, 0) == SEAT_NO_PLAYER);
    } else if (!strcmp(role, "refused")) {
        CHECK(seat_ticket_wait(20000) == 0);
        CHECK(page_says("Bob", 5000) && net_player(NULL, 0));
        for (int i = 0; i < 10; i++) net_apply(), plat_sleep_ms(500);   // as Infinity's news about the account do
        CHECK(noticed("server refused") == 1 && seat_status(base, sizeof base, NULL, 0, why, sizeof why) == SEAT_REFUSED && why[0] && !strstr(why, "://"));
    } else if (!strcmp(role, "wrong")) {
        CHECK(seat_ticket_wait(20000) == 0);
        for (int i = 0; i < 70; i++) {   // the server is asked again meanwhile
            CHECK(seat_status(base, sizeof base, NULL, 0, NULL, 0) == SEAT_REFUSED);
            plat_sleep_ms(100);
        }
        CHECK(noticed("server refused") == 1);
    } else if (!strcmp(role, "leaves")) {
        CHECK(seat_ticket_wait(20000) == 1 && g_cfg.ticket[0]);
        char ticket[sizeof g_cfg.ticket];
        memcpy(ticket, g_cfg.ticket, sizeof ticket);
        Infinity *inf = net_hold();
        CHECK(inf && infinity_load(net_library(), plat_dl_sym));
        if (inf) infinity_sign_out(inf), net_release();
        for (int t = 0; t < 10000 && !noticed("next start"); t += 100) plat_sleep_ms(100);
        for (int i = 0; i < 4; i++) net_apply(), plat_sleep_ms(500);
        CHECK(!net_player(NULL, 0) && noticed("next start") == 1);
        plat_sleep_ms(70000);   // two of the server's rounds, and the mod's own polls
        CHECK(seat_status(base, sizeof base, name, sizeof name, NULL, 0) == SEAT_SEATED && !strcmp(name, "Dan") && !strcmp(ticket, g_cfg.ticket));
    } else if (!strcmp(role, "policy")) {
        CHECK(seat_ticket_wait(20000) == 0);
        CHECK(page_says("Accept the privacy policy", 10000));
        CHECK(is("consent18", "0") && is("pin_name", "Rafa") && is("pin", "222222") && noticed("privacy policy first") == 1);
        g_press = "own.accept";
        CHECK(page_says("Seated and ready", 10000) && !g_press && is("consent18", "1"));
    } else {
        uint64_t from = plat_ms();
        CHECK(seat_ticket_wait(20000) == 0 && plat_ms() - from < 8000);   // the game asks the player instead of waiting
        CHECK(page_says("Sign in to play online.", 5000));
        CHECK(seat_status(base, sizeof base, NULL, 0, NULL, 0) == SEAT_NO_PLAYER);
    }
    int state = seat_status(base, sizeof base, name, sizeof name, why, sizeof why);
    uint64_t id = 0;
    SprCpu c;
    memset(&c, 0, sizeof c);
    if (state == SEAT_SEATED) {
        online_test_lookup("_ZN2nn7account36EnsureNetworkServiceAccountAvailableERKNS0_10UserHandleE")(&c);
        c.x[0] = (uint64_t)(uintptr_t)&id;
        online_test_lookup("_ZN2nn7account26GetNetworkServiceAccountIdEPNS0_23NetworkServiceAccountIdERKNS0_10UserHandleE")(&c);
    }
    printf("%s: state %d, name \"%s\", id %016llx, why \"%s\"\n", role, state, name, (unsigned long long)id, why);
    if (g_ui_close_cb) g_ui_close_cb(g_ui_close_user);
    uint64_t from = plat_ms();
    g_exit_cb(g_exit_user);
    CHECK(plat_ms() - from < 5000);
    return failures != 0;
}

// ---- what the game asks as it signs in
enum { SIGN_IN, ID, TOKEN, CA_SIZE, LOBBY, CALLS, CERTS = CALLS };
static struct {
    uint64_t id, len, found, cert;
    uint32_t ca, cert_id;
    char ticket[512];
    uint8_t certs[64];
} g_got;
typedef struct {
    SprGuestFn fn;
    SprCpu c;
    atomic_int done;
} GameCall;
#define NSA(name) "_ZN2nn7account" name "ERKNS0_10UserHandleE"
#define AT_X(p) (uint64_t)(uintptr_t)(p)
static void call_of(GameCall *g, int what) {
    static const char *const fn[] = {NSA("36EnsureNetworkServiceAccountAvailable"), NSA("26GetNetworkServiceAccountIdEPNS0_23NetworkServiceAccountId"),
        "_ZN2nn7account37LoadNetworkServiceAccountIdTokenCacheEPmPcmRKNS0_10UserHandleE",
        "_ZN2nn3ssl14BuiltInManager28GetBuiltInCertificateBufSizeEPjPNS0_15CaCertificateIdEj", "_ZN2nn6socket11GetAddrInfoEPKcS2_PK8addrinfoPPS3_",
        "_ZN2nn3ssl14BuiltInManager22GetBuiltInCertificatesEPPNS0_26BuiltInCertificateInfoBaseEPhjPNS0_15CaCertificateIdEj"};
    const uint64_t x[][5] = {{0}, {AT_X(&g_got.id)}, {AT_X(&g_got.len), AT_X(g_got.ticket), sizeof g_got.ticket}, {AT_X(&g_got.ca)},
        {AT_X("t-abc.lp1.t.npln.srv.nintendo.net"), AT_X("443"), 0, AT_X(&g_got.found)},
        {AT_X(&g_got.cert), AT_X(g_got.certs), sizeof g_got.certs, AT_X(&g_got.cert_id), 1}};
    memset(g, 0, sizeof *g);
    memcpy(g->c.x, x[what], sizeof x[what]);
    g->fn = what == LOBBY ? netsock_test_lookup(fn[what]) : online_test_lookup(fn[what]);
}
static void game_call(void *arg) {
    GameCall *g = arg;
    g->fn(&g->c);
    atomic_store(&g->done, 1);
}
static uint64_t ask(int what) {
    GameCall g;
    call_of(&g, what);
    game_call(&g);
    const uint64_t r = g.c.x[0];
    if (what == LOBBY && !r) g.c.x[0] = g_got.found, netsock_test_lookup("_ZN2nn6socket12FreeAddrInfoEP8addrinfo")(&g.c);
    return r;
}
static int seat_is(int state, const char *player) {   // within 20 s
    char name[32] = "";
    int now = -1;
    for (int t = 0; t < 20000; t += 50) {
        now = seat_status(NULL, 0, name, sizeof name, NULL, 0);
        if (now == state && (!player || !strcmp(name, player))) return 1;
        plat_sleep_ms(50);
    }
    fprintf(stderr, "the seat is %d, for \"%s\"\n", now, name);
    return 0;
}
static int change_to(const char *player) {
    plat_setenv("RAIDERSMP_PIN_NAME", player);
    return seat_apply();
}
// While on, the server answers nobody who gives a seat back. 1: somebody waits for that.
static int hold(const char *seat_url, int on) {
    char url[300], waiting[64] = "";
    snprintf(url, sizeof url, "%s/test/v1/hold", seat_url);
    plat_http("POST", url, NULL, on ? "{\"on\": true}" : "{\"on\": false}", waiting, sizeof waiting, 20000);
    return strstr(waiting, ": 1") != NULL;
}
static int change_held(const char *seat_url, const char *player) {   // the seat of before is being given back when this returns
    int waits = 0;
    plat_setenv("RAIDERSMP_PIN_NAME", player);
    hold(seat_url, 1);
    net_apply();
    for (int t = 0; t < 20000 && !(waits = hold(seat_url, 1)); t += 50) plat_sleep_ms(50);
    return waits;
}
static int all_wait(int away, int n) {   // and none keeps one of the game's cores
    for (int t = 0; t < 2000 && g_away_calls - g_back_calls != away + n; t += 50) plat_sleep_ms(50);
    return g_away_calls - g_back_calls == away + n;
}

// The seat, from one question of a sign-in to the next. The server's accounts are made as they are asked for.
extern int seat_test_sign_in_ms;   // seat.c: a sign-in's time
void seat_test_reset(void);
static void test_sign_ins(const char *seat_url) {
    char ticket[sizeof g_cfg.ticket];
    CHECK(seat_is(SEAT_SEATED, "LuigiTest"));
    // the id, asked for outside a sign-in: the player is free to change
    CHECK(ask(ID) == 0 && change_to("PeachTest") == 1 && seat_is(SEAT_SEATED, "PeachTest"));

    // a change between the id and the ticket: they stay one player's, and the change is for the next start
    CHECK(ask(SIGN_IN) == 0 && ask(ID) == 0);
    const uint64_t id = g_got.id;
    memcpy(ticket, g_cfg.ticket, sizeof ticket);
    plat_setenv("RAIDERSMP_PIN_NAME", "DaisyTest");
    net_apply();
    for (int t = 0; t < 5000 && !noticed("next start"); t += 50) plat_sleep_ms(50);
    CHECK(noticed("next start") == 1 && seat_apply() == -1);
    CHECK(ask(TOKEN) == 0 && g_got.len == strlen(ticket) && !memcmp(g_got.ticket, ticket, g_got.len));
    CHECK(ask(ID) == 0 && g_got.id == id && seat_is(SEAT_SEATED, "PeachTest"));
    seat_test_reset();

    // a sign-in that was given up after the id, and the id again long after: the player is free to change
    seat_test_sign_in_ms = 1500;
    CHECK(ask(SIGN_IN) == 0 && ask(ID) == 0);
    plat_sleep_ms(1600);
    CHECK(ask(ID) == 0 && change_to("DaisyTest") == 1 && seat_is(SEAT_SEATED, "DaisyTest"));
    seat_test_sign_in_ms = 30000;

    // the new seat is refused while the game waits for it: it waits no longer, and the player is free to change
    static GameCall g[2];
    PlatThread *thread[2];
    CHECK(ask(SIGN_IN) == 0 && change_held(seat_url, "t_banned"));
    const int away = g_away_calls - g_back_calls;
    for (int i = 0; i < 2; i++) call_of(&g[i], i ? TOKEN : ID), thread[i] = plat_thread_new(game_call, &g[i]);
    CHECK(all_wait(away, 2));
    uint64_t from = plat_ms();
    hold(seat_url, 0);
    for (int i = 0; i < 2; i++) plat_thread_join(thread[i]);
    CHECK(plat_ms() - from < 20000 && seat_is(SEAT_REFUSED, "t_banned") && !g_cfg.ticket[0]);
    CHECK(change_to("RosaTest") == 1 && seat_is(SEAT_SEATED, "RosaTest"));

    // the new server never answers: 30 s for all that the game asks, and not for each
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(0x7f000001)};
    socklen_t alen = sizeof a;
    const int silent = (int)socket(AF_INET, SOCK_STREAM, 0);
    CHECK(!bind(silent, (struct sockaddr *)&a, sizeof a) && !listen(silent, 16) && !getsockname(silent, (struct sockaddr *)&a, &alen));
    char url[64];
    snprintf(url, sizeof url, "http://127.0.0.1:%d", ntohs(a.sin_port));
    CHECK(ask(SIGN_IN) == 0);
    plat_setenv("RAIDERSMP_SEAT", url);
    CHECK(seat_apply() == 1);
    from = plat_ms();
    ask(ID), ask(TOKEN), ask(CA_SIZE), ask(CERTS), ask(LOBBY);
    uint64_t took = plat_ms() - from;
    if (took < 29000 || took > 40000) fprintf(stderr, "FAIL a server that never answers: the game waits %u ms\n", (unsigned)took), failures++;
    CHECK(seat_is(SEAT_WAITING, NULL));
#ifdef _WIN32
    closesocket((SOCKET)silent);
#else
    close(silent);
#endif

    // the next sign-in may wait again; and so may a ticket that is asked for alone, long after
    online_test_reset();
    plat_setenv("RAIDERSMP_SEAT", seat_url);
    CHECK(seat_apply() == 1 && seat_is(SEAT_SEATED, "RosaTest"));
    seat_test_sign_in_ms = 1500;
    CHECK(ask(SIGN_IN) == 0);
    plat_setenv("RAIDERSMP_SEAT", "http://127.0.0.1:9");
    CHECK(seat_apply() == 1);
    from = plat_ms();
    ask(ID), ask(TOKEN);
    CHECK((took = plat_ms() - from) >= 1450 && took < 2900);
    plat_sleep_ms(1600);
    from = plat_ms();
    ask(TOKEN);
    CHECK(plat_ms() - from >= 1450);
    seat_test_sign_in_ms = 30000;
    seat_test_reset();
    plat_setenv("RAIDERSMP_SEAT", seat_url);
    CHECK(seat_apply() == 1);
}

// The game signs in, and the player is another one from then on, while the seat of before is still being given back: what the
// game asks for meanwhile waits for the new seat, and is of that one.
static void test_seat_starts_over(const char *seat_url, const char *next) {
    static const char *const what[CALLS] = {"the sign-in", "the id", "the token", "the certificate", "the lobby"};
    static GameCall g[CALLS];
    PlatThread *thread[CALLS];
    CHECK(seat_is(SEAT_SEATED, NULL) && ask(SIGN_IN) == 0 && online_engaged());
    CHECK(change_held(seat_url, next) && seat_status(NULL, 0, NULL, 0, NULL, 0) == SEAT_WAITING);
    const int away = g_away_calls - g_back_calls;
    memset(&g_got, 0, sizeof g_got);
    for (int i = 0; i < CALLS; i++) call_of(&g[i], i), thread[i] = plat_thread_new(game_call, &g[i]);
    CHECK(all_wait(away, CALLS));
    for (int i = 0; i < CALLS; i++)
        if (atomic_load(&g[i].done)) fprintf(stderr, "FAIL %s doesn't wait for the new seat\n", what[i]), failures++;
    hold(seat_url, 0);
    for (int i = 0; i < CALLS; i++) plat_thread_join(thread[i]);
    CHECK(seat_is(SEAT_SEATED, next));
    CHECK(g[SIGN_IN].c.x[0] == 0 && g_got.id == 0x066b6b047eab5ae2ull && g_got.ca == 24u + 12u);
    CHECK(g_cfg.ticket[0] && g_got.len == strlen(g_cfg.ticket) && !memcmp(g_got.ticket, g_cfg.ticket, g_got.len));   // and no dev token
    CHECK(g[LOBBY].c.x[0] == 0 && g_got.found);
    g[LOBBY].c.x[0] = g_got.found;
    netsock_test_lookup("_ZN2nn6socket12FreeAddrInfoEP8addrinfo")(&g[LOBBY].c);
    CHECK(g_away_calls - g_back_calls == away);
}

int main(int argc, char **argv) {
    if (argc == 5 && !strcmp(argv[1], "online")) return online(argv[2], argv[3], argv[4]);
    if (argc < 3) {
        fprintf(stderr, "usage: %s <tmpdir> <seat_portfile>\n", argv[0]);
        return 2;
    }
    snprintf(g_tmp_dir, sizeof g_tmp_dir, "%s", argv[1]);
    FILE *pf = fopen(argv[2], "r");
    CHECK(pf != NULL);
    int seat_port = 0;
    if (pf) {
        CHECK(fscanf(pf, "%d", &seat_port) == 1 && seat_port > 0);
        fclose(pf);
    }

    // 1. i18n format-specifier guard + hostmap classifier
    CHECK(mod_same_conversions("%d players", "%d joueurs"));
    CHECK(!mod_same_conversions("%s players", "%d players"));
    CHECK(hostmap_classify("127.0.0.1") == HOST_LITERAL);
    CHECK(hostmap_classify("t-abc.lp1.t.npln.srv.nintendo.net") == HOST_NPLN);
    CHECK(hostmap_classify("gamesync.npln.nintendo.net") == HOST_NPLN);
    CHECK(hostmap_classify("api.accounts.nintendo.com") == HOST_VENDOR);
    CHECK(hostmap_classify("turn.example.org") == HOST_OTHER);

    // 2. Clean decline checks
    const char *msg = NULL;
    SprPluginApi bad_api = make_fake_api("update 65536");   // as SPR Recomp names 1.1.0
    CHECK(spr_plugin_init(NULL, 1, &msg) != 0 && msg != NULL);
    msg = NULL;
    CHECK(spr_plugin_init(&bad_api, 0, &msg) != 0 && msg != NULL);
    SprPluginApi wrong_ver = make_fake_api("1.0.0");
    msg = NULL;
    CHECK(spr_plugin_init(&wrong_ver, SPR_PLUGIN_API_VERSION, &msg) != 0 && msg && strstr(msg, "1.1.0"));

    // 3. Configure live fake seat server + gamertag via env and initialize plugin
    char seat_url[64];
    snprintf(seat_url, sizeof seat_url, "http://127.0.0.1:%d", seat_port);
    plat_setenv("RAIDERSMP_SEAT", seat_url);
    plat_setenv("RAIDERSMP_DIRECTORY", seat_url);
    plat_setenv("RAIDERSMP_UPDATE_API", seat_url);
    plat_setenv("RAIDERSMP_DATA_DIR", g_tmp_dir);
    plat_setenv("RAIDERSMP_PIN_NAME", "LuigiTest");
    plat_setenv("RAIDERSMP_CONSENT18", "1");

    SprPluginApi api = make_fake_api("1.1.0");
    CHECK(spr_plugin_init(&api, SPR_PLUGIN_API_VERSION, &msg) == 0);
    CHECK(g_loaded_cb && g_mod_cb && g_frame_cb && g_exit_cb);
    g_loaded_cb(g_loaded_user);
    g_mod_cb("nro", 0x7001e00000ull, 0x1800000ull, g_mod_user);
    g_frame_cb(&g_cpu, 1, g_frame_user);

    // Verify critical symbol hooks were registered
    CHECK(find_override("_ZN2nn4nifm22IsNetworkRequestOnHoldEv") != NULL);
    CHECK(find_override("_ZN2nn7account37LoadNetworkServiceAccountIdTokenCacheEPmPcmRKNS0_10UserHandleE") != NULL);
    CHECK(find_override("_ZN2nn3ssl14BuiltInManager22GetBuiltInCertificatesEPPNS0_26BuiltInCertificateInfoBaseEPhjPNS0_15CaCertificateIdEj") != NULL);
    CHECK(find_override("_ZN2nn2os13SwitchToFiberEPNS0_9FiberTypeE") != NULL);
    CHECK(find_override("_ZN2nn6socket11GetAddrInfoEPKcS2_PK8addrinfoPPS3_") != NULL);

    // 4. Seat registration + lobbyCa + ticket acquisition from fake_seat.py
    test_sign_ins(seat_url);
    test_seat_starts_over(seat_url, "RaiderTest");
    CHECK(seat_ticket_wait(20000) == 1);
    CHECK(g_cfg.ticket[0] != 0);

    // 5. Fiber SwitchToFiber(0) -> fiber_to_thread, non-zero -> call_original
    SprGuestFn fn_fiber = find_override("_ZN2nn2os13SwitchToFiberEPNS0_9FiberTypeE");
    CHECK(fn_fiber != NULL);
    g_cpu.x[0] = 0;
    fn_fiber(&g_cpu);
    CHECK(g_fiber_calls == 1 && g_orig_calls == 0);
    g_cpu.x[0] = 0x7010001000ull;
    fn_fiber(&g_cpu);
    CHECK(g_orig_calls == 1 && g_cpu.x[0] == 0x1234);

    // 6. Online overrides: EnsureAccount, NSA ID, Ticket, BuiltInCertificates, Clock, ResolveEx
    SprCpu c;
    memset(&c, 0, sizeof c);
    online_test_lookup("_ZN2nn7account36EnsureNetworkServiceAccountAvailableERKNS0_10UserHandleE")(&c);
    CHECK(c.x[0] == 0 && online_engaged());

    uint64_t nsa_id = 0;
    c.x[0] = (uint64_t)(uintptr_t)&nsa_id;
    online_test_lookup("_ZN2nn7account26GetNetworkServiceAccountIdEPNS0_23NetworkServiceAccountIdERKNS0_10UserHandleE")(&c);
    CHECK(c.x[0] == 0 && nsa_id == 0x066b6b047eab5ae2ull);   // uuid5(URL, "raidersmp-user/raidertest"), as the server

    uint64_t tok_len = 0;
    char tok_buf[512] = "";
    c.x[0] = (uint64_t)(uintptr_t)&tok_len;
    c.x[1] = (uint64_t)(uintptr_t)tok_buf;
    c.x[2] = sizeof tok_buf;
    online_test_lookup("_ZN2nn7account37LoadNetworkServiceAccountIdTokenCacheEPmPcmRKNS0_10UserHandleE")(&c);
    CHECK(c.x[0] == 0 && tok_len > 0 && !strcmp(tok_buf, g_cfg.ticket));

    uint32_t ca_sz = 0;
    c.x[0] = (uint64_t)(uintptr_t)&ca_sz;
    online_test_lookup("_ZN2nn3ssl14BuiltInManager28GetBuiltInCertificateBufSizeEPjPNS0_15CaCertificateIdEj")(&c);
    CHECK(c.x[0] == 0 && ca_sz == 24u + 12u);

    uint8_t cert_buf[64] = {0};
    uint64_t cert_out = 0;
    uint32_t cert_id = 1001;
    c.x[0] = (uint64_t)(uintptr_t)&cert_out;
    c.x[1] = (uint64_t)(uintptr_t)cert_buf;
    c.x[2] = sizeof cert_buf;
    c.x[3] = (uint64_t)(uintptr_t)&cert_id;
    c.x[4] = 1;
    online_test_lookup("_ZN2nn3ssl14BuiltInManager22GetBuiltInCertificatesEPPNS0_26BuiltInCertificateInfoBaseEPhjPNS0_15CaCertificateIdEj")(&c);
    CHECK(c.x[0] == 0 && cert_out == (uint64_t)(uintptr_t)cert_buf);
    CHECK(cert_buf[24] == 0x30 && cert_buf[28] == 0xCA && cert_buf[29] == 0xFE);

    online_test_lookup("_ZN2nn4time26StandardNetworkSystemClock20IsAccuracySufficientEv")(&c);
    CHECK(c.x[0] == 1);

    char src_fqdn[128] = "test.lp1.t.npln.srv.nintendo.net";
    char dst_fqdn[128] = "";
    c.x[0] = (uint64_t)(uintptr_t)dst_fqdn;
    c.x[1] = (uint64_t)(uintptr_t)src_fqdn;
    online_test_lookup("_ZN2nn3nsd9ResolveExEPNS0_4FqdnERKS1_")(&c);
    CHECK(c.x[0] == 0 && !strcmp(dst_fqdn, src_fqdn));

    // 7. netsock: GetAddrInfo NPLN redirect + vendor block + EventFd + Poll + loopback UDP + mem_thaw
    uint64_t ai_res = 0;
    c.x[0] = (uint64_t)(uintptr_t)"t-abc.lp1.t.npln.srv.nintendo.net";
    c.x[1] = (uint64_t)(uintptr_t)"443";
    c.x[2] = 0;
    c.x[3] = (uint64_t)(uintptr_t)&ai_res;
    netsock_test_lookup("_ZN2nn6socket11GetAddrInfoEPKcS2_PK8addrinfoPPS3_")(&c);
    CHECK(c.x[0] == 0 && ai_res != 0);
    CHECK(!strcmp(netsock_test_node, "127.0.0.1"));
    c.x[0] = ai_res;
    netsock_test_lookup("_ZN2nn6socket12FreeAddrInfoEP8addrinfo")(&c);
    CHECK(g_alloc_calls >= 1 && g_free_calls >= 1);

    ai_res = 0;
    c.x[0] = (uint64_t)(uintptr_t)"api.accounts.nintendo.com";
    c.x[1] = (uint64_t)(uintptr_t)"443";
    c.x[2] = 0;
    c.x[3] = (uint64_t)(uintptr_t)&ai_res;
    netsock_test_lookup("_ZN2nn6socket11GetAddrInfoEPKcS2_PK8addrinfoPPS3_")(&c);
    CHECK(c.x[0] != 0 && ai_res == 0);

    c.x[0] = 0; c.x[1] = 0;
    netsock_test_lookup("_ZN2nn6socket7EventFdEmNS0_12EventFdFlagsE")(&c);
    int efd = (int)c.x[0];
    CHECK(efd >= 256);
    c.x[0] = (uint64_t)efd; c.x[1] = 1;
    netsock_test_lookup("_ZN2nn6socket12EventFdWriteEim")(&c);
    CHECK(c.x[0] == 0);

    typedef struct { int32_t fd; int16_t events, revents; } TestPoll;
    TestPoll pfd = {.fd = efd, .events = 1, .revents = 0};
    c.x[0] = (uint64_t)(uintptr_t)&pfd; c.x[1] = 1; c.x[2] = 100;
    netsock_test_lookup("_ZN2nn6socket4PollEP6pollfdmi")(&c);
    CHECK(c.x[0] == 1 && (pfd.revents & 1));

    uint64_t ev_val = 0;
    c.x[0] = (uint64_t)efd; c.x[1] = (uint64_t)(uintptr_t)&ev_val;
    netsock_test_lookup("_ZN2nn6socket11EventFdReadEiPm")(&c);
    CHECK(c.x[0] == 0 && ev_val == 1);
    c.x[0] = (uint64_t)efd;
    netsock_test_lookup("_ZN2nn6socket5CloseEi")(&c);
    CHECK(c.x[0] == 0);

    // Loopback UDP socket sendto -> poll -> recvfrom
    c.x[0] = 2; c.x[1] = 2; c.x[2] = 17;
    netsock_test_lookup("_ZN2nn6socket6SocketEiii")(&c);
    int usock = (int)c.x[0];
    CHECK(usock >= 256);
    uint8_t sa_bind[16] = {16, 2, 0, 0, 127, 0, 0, 1};
    c.x[0] = (uint64_t)usock; c.x[1] = (uint64_t)(uintptr_t)sa_bind; c.x[2] = 16;
    netsock_test_lookup("_ZN2nn6socket4BindEiPK8sockaddrj")(&c);
    CHECK(c.x[0] == 0);
    uint8_t sa_self[16] = {0};
    uint32_t sa_self_len = sizeof sa_self;
    c.x[0] = (uint64_t)usock; c.x[1] = (uint64_t)(uintptr_t)sa_self; c.x[2] = (uint64_t)(uintptr_t)&sa_self_len;
    netsock_test_lookup("getsockname")(&c);
    CHECK(c.x[0] == 0 && sa_self[4] == 127 && (sa_self[2] || sa_self[3]));

    c.x[0] = (uint64_t)usock; c.x[1] = (uint64_t)(uintptr_t)"ping"; c.x[2] = 4; c.x[3] = 0;
    c.x[4] = (uint64_t)(uintptr_t)sa_self; c.x[5] = 16;
    netsock_test_lookup("_ZN2nn6socket6SendToEiPKvmiPK8sockaddrj")(&c);
    CHECK(c.x[0] == 4);

    pfd = (TestPoll){.fd = usock, .events = 1, .revents = 0};
    c.x[0] = (uint64_t)(uintptr_t)&pfd; c.x[1] = 1; c.x[2] = 500;
    netsock_test_lookup("_ZN2nn6socket4PollEP6pollfdmi")(&c);
    CHECK(c.x[0] == 1 && (pfd.revents & 1));

    char udp_rx[16] = "";
    uint8_t udp_from[16] = {0};
    uint32_t udp_from_len = sizeof udp_from;
    c.x[0] = (uint64_t)usock; c.x[1] = (uint64_t)(uintptr_t)udp_rx; c.x[2] = sizeof udp_rx; c.x[3] = 0;
    c.x[4] = (uint64_t)(uintptr_t)udp_from; c.x[5] = (uint64_t)(uintptr_t)&udp_from_len;
    netsock_test_lookup("_ZN2nn6socket8RecvFromEiPvmiP8sockaddrPj")(&c);
    CHECK(c.x[0] == 4 && !memcmp(udp_rx, "ping", 4) && g_thaw_calls > 0);
    c.x[0] = (uint64_t)usock;
    netsock_test_lookup("_ZN2nn6socket5CloseEi")(&c);

    // 8. UI registration, InfUi build, setting NULL deletion, and clean teardown
    CHECK(g_ui_pages >= 1 && g_ui_navs >= 5 && g_ui_tabs == 0);
    CHECK(g_fake_ui.setting_set(g_fake_ui.ctx, "temp_key", "val") == 1);
    CHECK(g_fake_ui.setting_set(g_fake_ui.ctx, "temp_key", NULL) == 1);
    CHECK(g_account_build_fn != NULL);
    if (g_account_build_fn) {
        g_account_build_fn(&g_fake_builder, g_account_build_user);
        CHECK(g_ui_headings >= 1);
    }
    // RaiderTest was made for its name alone (as a developer does); its PIN is kept
    CHECK(page_says("Your gamertag on this server", 20000) && page_says("Seated and ready", 20000));
    CHECK(!strstr(g_said, "the Infinity library"));   // its accounts aren't Infinity's: nothing to sign in to there
    {
        OwnAccount a;
        CHECK(own_read(seat_url, &a) && !strcmp(a.name, "RaiderTest") && strlen(a.pin) == 6);
    }
    CHECK(net_missing() && !net_player(NULL, 0));   // there is no library beside this test
    // a bug report (build_plugin.py looks into it)
    CHECK(g_bug_build_fn != NULL);
    g_press = "bug.make";
    if (g_bug_build_fn) CHECK(says(g_bug_build_fn, "Saved report archive: ", 20000) && !g_press);
    CHECK(g_ui_close_cb != NULL);
    if (g_ui_close_cb) g_ui_close_cb(g_ui_close_user);

    g_exit_cb(g_exit_user);
    seat_stop();   // the game's end doesn't wait for its thread, which may be in a request: the tests below change what it reads
    netsock_test_reset();
    online_test_reset();

    test_accounts();
    test_official();
    test_whose_pin();
    test_stands_in();
    clean_text();

    if (failures) return 1;
    puts("raidersmp Phase 4 tests: ok");
    return 0;
}
