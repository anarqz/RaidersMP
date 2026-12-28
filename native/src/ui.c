// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// RaidersMP's UI pages inside SPR-Recomp-Project's F1 menu (extension "ui", v1): Account and Friends (ui_online.c), Updates
// and Report a bug (over infinity-sdk/parts), Debug mode and About.
#include "net.h"
#include "ui_text.h"

#include "infinity_report.h"
#include "infinity_update.h"
#include "plat.h"

#include "parts/src/os.h"   // infinity-sdk: files

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAGE_OPTIONS "options"
static _Atomic(const SprUiApi *) g_ui;
static _Atomic int g_friend_reqs = -1;
static _Atomic int g_nav_ready;
static atomic_ullong g_ui_shown_at;

const SprUiApi *ui_api(void) { return atomic_load(&g_ui); }
uint64_t ui_seen(void) { return atomic_load(&g_ui_shown_at); }

void ui_invalidate(void) {
    const SprUiApi *ui = ui_api();
    if (ui && ui->invalidate) ui->invalidate(ui->ctx);
}

static int ui_clipboard_set(const char *text) {
    const SprUiApi *ui = ui_api();
    if (ui && SPR_UI_HAS(ui, SprUiApi, clipboard_set) && ui->clipboard_set && text && ui->clipboard_set(ui->ctx, text))
        return 1;
    return text ? plat_clipboard_set(text) : 0;
}

void ui_open_url(const char *url) {
    const SprUiApi *ui = ui_api();
    if (ui && SPR_UI_HAS(ui, SprUiApi, open_url) && ui->open_url && url) {
        ui->open_url(ui->ctx, url);
        return;
    }
    if (url && plat_open_url(url)) return;
    if (url) mod_log("ui: open %s", url);
}

int ui_open_online(void) {
    const SprUiApi *ui = ui_api();
    if (!ui) return 0;
    if (g_api && SPR_PLUGIN_HAS(g_api, menu_open) && g_api->menu_open) g_api->menu_open(1);
    if (SPR_UI_HAS(ui, SprUiApi, open_entry) && ui->open_entry && ui->open_entry(ui->ctx, PAGE_OPTIONS, "account"))
        return 1;
    if (ui->open) return ui->open(ui->ctx, PAGE_OPTIONS);
    return 0;
}

void ui_close(void) {
    const SprUiApi *ui = ui_api();
    if (ui && SPR_UI_HAS(ui, SprUiApi, popup) && ui->popup) ui->popup(ui->ctx, NULL);
    if (g_api && SPR_PLUGIN_HAS(g_api, menu_open) && g_api->menu_open) g_api->menu_open(0);
}

// ---- Pages -----------------------------------------------------------------------------------------------------------
static void account_build(const SprUiBuilder *b, void *user) {
    (void)user;
    if (!b || b->size < offsetof(SprUiBuilder, list_end) + sizeof b->list_end) return;
    atomic_store(&g_ui_shown_at, plat_ms());
    ui_online_pages(b, 0);
}

static void friends_build(const SprUiBuilder *b, void *user) {
    (void)user;
    if (!b || b->size < offsetof(SprUiBuilder, list_end) + sizeof b->list_end) return;
    ui_online_pages(b, 1);
}

void ui_friends_waiting(int n) {
    const SprUiApi *ui = ui_api();
    if (!ui || !atomic_load(&g_nav_ready) || n == atomic_exchange(&g_friend_reqs, n)) return;
    static const RaidersmpText label = {K("raidersmp.nav.friends", "Friends")};
    SprUiNavItem e = {
        .size = sizeof e, .page = PAGE_OPTIONS, .id = "friends",
        .label = label.en, .badge = n, .order = 1, .label_key = label.key,
    };
    if (ui->nav_item) ui->nav_item(ui->ctx, &e);
}
static void updates_build(const SprUiBuilder *b, void *user) {
    (void)user;
    if (!b || b->size < offsetof(SprUiBuilder, button) + sizeof b->button) return;
    InfinityUpdate v = {.size = sizeof v};
    static int asking;
    if (b->opened) asking = 0;
    infinity_update_state(&v);

    b->section(b, T(K("raidersmp.nav.updates", "Updates")));
    SAY(SPR_UI_TONE_NORMAL, K("raidersmp.update.version", "RaidersMP {version}"),
        "version", v.current[0] ? v.current : RAIDERSMP_VERSION);

    const char *channels[2] = {
        T(K("raidersmp.update.stable", "Stable")),
        T(K("raidersmp.update.alpha", "Alpha (release candidates too)")),
    };
    int channel = v.trials != 0;
    if (b->row_choice(b, "upd.channel", T(K("raidersmp.update.channel", "Channel")),
                      T(K("raidersmp.update.channel_desc", "Alpha also checks pre-release versions.")),
                      channels, 2, &channel))
    {
        own_setting_set("update_channel", channel == 1 ? "alpha" : "stable");
        infinity_update_trials(channel == 1);
    }

    if (b->button(b, "upd.check", T(K("raidersmp.update.check", "Check now")), SPR_UI_BUTTON_NORMAL))
        infinity_update_check();
    if (v.checking) {
        b->busy(b, T(K("raidersmp.update.checking", "Checking releases...")));
        return;
    }

    switch (v.state) {
    case INFINITY_UPDATE_DEVELOPMENT:
        b->text(b, SPR_UI_TONE_DIM, T(K("raidersmp.update.dev", "Development build: update checks do not apply.")));
        break;
    case INFINITY_UPDATE_CURRENT:
        b->text(b, SPR_UI_TONE_OK, T(K("raidersmp.update.current", "Up to date.")));
        break;
    case INFINITY_UPDATE_AVAILABLE:
        SAY(SPR_UI_TONE_INFO, K("raidersmp.update.available", "RaidersMP {version} is available."), "version", v.latest);
        if (v.notes[0]) b->text(b, SPR_UI_TONE_DIM, v.notes);
        if (!v.can_install) {
            b->text(b, SPR_UI_TONE_DIM, T(K("raidersmp.update.manual", "Download the release zip from GitHub and extract it into mods/.")));
        } else if (b->button(b, "upd.install", T(K("raidersmp.update.install", "Install update")), SPR_UI_BUTTON_PRIMARY)) {
            asking = 1;
        }
        break;
    case INFINITY_UPDATE_FAILED:
        SAY(SPR_UI_TONE_WARN, K("raidersmp.update.failed", "Could not check releases: {why}"),
            "why", v.error[0] ? v.error : "network error");
        break;
    case INFINITY_UPDATE_STARTED:
        SAY(SPR_UI_TONE_INFO, K("raidersmp.update.started", "Updater started: {version} installs once the game exits."),
            "version", v.latest);
        break;
    case INFINITY_UPDATE_INSTALLED:
        SAY(SPR_UI_TONE_OK, K("raidersmp.update.installed", "{version} installed for the next launch."), "version", v.latest);
        break;
    default:
        b->text(b, SPR_UI_TONE_DIM, T(K("raidersmp.update.idle", "Not checked yet.")));
        break;
    }

    if (asking && v.state == INFINITY_UPDATE_AVAILABLE) {
        char msg[256];
        raidersmp_trf(b, msg, sizeof msg,
                  K("raidersmp.update.confirm_text", "The game will close, install RaidersMP {version}, and restart."),
                  "version", v.latest, NULL);
        const char *ans[1] = {T(K("raidersmp.update.install_now", "Install and close"))};
        int r = b->ask(b, "upd.ask", T(K("raidersmp.update.confirm", "Install update?")), msg, ans, 1, SPR_UI_BUTTON_PRIMARY);
        if (r) asking = 0;
        if (r == 1) infinity_update_install();
    }
}

enum { BUG_IDLE, BUG_RUNNING, BUG_DONE };
static atomic_int g_bug_state;
static InfinityReport g_bug;

static void bug_job(void *arg) {
    (void)arg;
    const char *mod = g_api && g_api->mod_dir ? g_api->mod_dir : ".";
    enum { FILES = 5 };
    char server[256] = "", shown[400], facts[600], folder[600], from[1000], path[FILES][700];
    seat_status(server, sizeof server, NULL, 0, NULL, 0);
    OwnAccount own;
    own_read(server, &own);
    // From the mod's folder. Players put the report into a public issue: only logs of this version go in, and only copies
    // without addresses, which are in the mod's data folder until the zip is made.
    static const char kOurs[] = "RaidersMP " RAIDERSMP_VERSION " on SPR-Recomp-Project";
    static const struct { const char *file, *in_zip, *has; uint32_t flags; } kFiles[FILES] = {
        {"raidersmp.log", "raidersmp.log", kOurs, 0},
        {"../../logs/spr.log", "SPR-Recomp-Project/spr.log", kOurs, 0},
        {"../../dkb.ini", "SPR-Recomp-Project/dkb.ini", NULL, 0},
        {"../../logs/spr.1.log", "SPR-Recomp-Project/spr.1.log", kOurs, INFINITY_REPORT_IF_ROOM},
        {"../../logs/spr.2.log", "SPR-Recomp-Project/spr.2.log", kOurs, INFINITY_REPORT_IF_ROOM},
    };
    InfinityReportFile files[FILES];
    int n = 0;
    if (!plat_getenv("RAIDERSMP_DATA_DIR", folder, sizeof folder) || !folder[0]) plat_user_data_dir(folder, sizeof folder, "raidersmp");
    plat_mkdirs(folder);
    for (int i = 0; i < FILES; i++) {
        snprintf(from, sizeof from, "%s/%s", mod, kFiles[i].file);
        snprintf(path[n], sizeof path[n], "%s/bug-%d-%d.log", folder, g_cfg.slot, n);
        if (!mod_clean_copy(from, path[n], kFiles[i].has)) continue;
        files[n] = (InfinityReportFile){path[n], kFiles[i].in_zip, kFiles[i].flags};
        n++;
    }
    mod_clean(server, shown, sizeof shown);
    snprintf(facts, sizeof facts, "SPR-Recomp-Project: %s\nServer: %s\nDebug mode: %s",
             g_api && g_api->port_version ? g_api->port_version : "?", shown[0] ? shown : "none", g_cfg.verbose ? "on" : "off");
    const char *secrets[2] = {own.pin, g_cfg.ticket};
    char logs[700];
    snprintf(logs, sizeof logs, "%s/../../logs", mod);
    InfinityReportConfig c = {
        .size = sizeof c, .file_count = (uint32_t)n, .id = "raidersmp", .name = "RaidersMP", .version = RAIDERSMP_VERSION,
        .issues = "https://github.com/anarqz/RaidersMP/issues/new?template=bug_report.yml&labels=bug",
        .facts = facts, .secrets = secrets, .secret_count = 2, .files = files, .folder = logs,
    };
#ifdef RAIDERSMP_TESTING
    c.to_folder = 1, c.folder = folder;   // not on the desktop of whoever runs the tests
#endif
    memset(&g_bug, 0, sizeof g_bug);
    g_bug.size = sizeof g_bug;
    if (!infinity_report_make(&c, &g_bug)) mod_log("bug report: %s", g_bug.error);
    for (int i = 0; i < n; i++) infp_os_remove(path[i]);
    memset(&own, 0, sizeof own);
    atomic_store(&g_bug_state, BUG_DONE);
    ui_invalidate();
}
static void bug_build(const SprUiBuilder *b, void *user) {
    (void)user;
    if (!b || b->size < offsetof(SprUiBuilder, button) + sizeof b->button) return;
    b->section(b, T(K("raidersmp.nav.bug", "Report a bug")));
    b->text(b, SPR_UI_TONE_NORMAL,
            T(K("raidersmp.bug.about", "Creates a redacted zip with runtime and mod logs on your Desktop for a GitHub issue.")));
    int st = atomic_load(&g_bug_state);
    if (st == BUG_RUNNING) {
        b->busy(b, T(K("raidersmp.bug.collecting", "Collecting logs...")));
        return;
    }
    if (b->button(b, "bug.make", T(K("raidersmp.bug.create", "Create bug report")), SPR_UI_BUTTON_PRIMARY)) {
        atomic_store(&g_bug_state, BUG_RUNNING);
        if (!net_post(bug_job, NULL)) atomic_store(&g_bug_state, st);
        return;
    }
    if (st != BUG_DONE) return;
    if (g_bug.zip[0]) {
        SAY(SPR_UI_TONE_OK, K("raidersmp.bug.saved", "Saved report archive: {path}"), "path", g_bug.zip);
        if (b->row_action(b, "bug.copy", T(K("raidersmp.bug.copy", "Copy archive path")), NULL, NULL))
            ui_clipboard_set(g_bug.zip);
    } else if (g_bug.error[0]) {
        b->text(b, SPR_UI_TONE_ERROR, g_bug.error);
    }
    if (g_bug.url[0] &&
        b->row_action(b, "bug.issue", T(K("raidersmp.bug.issue", "Open GitHub issue page")), "GitHub", NULL))
        ui_open_url(g_bug.url);
}

static void debug_build(const SprUiBuilder *b, void *user) {
    (void)user;
    if (!b || b->size < offsetof(SprUiBuilder, row_toggle) + sizeof b->row_toggle) return;
    b->section(b, T(K("raidersmp.nav.debug", "Debug mode")));
    int on = g_cfg.verbose ? 1 : 0;
    if (b->row_toggle(b, "debug.verbose", T(K("raidersmp.debug.toggle", "Verbose network log")),
                      T(K("raidersmp.debug.desc", "Writes every HTTP request and traced SDK/socket call to mods/raidersmp/raidersmp.log.")), &on)) {
        g_cfg.verbose = on ? 1 : 0;
        const char *val = on ? "1" : "0";
        own_setting_set("debug", val);
        own_setting_set("verbose", val);
        mod_log("debug: verbose logging %s", on ? "on" : "off");
    }
}

// ---- About: the version, NobodyPlaysLonelyNow's attribution line (its ADDITIONAL-TERMS.md, sections 1 and 3: verbatim,
// untranslated, with the license and where the source is) and RaidersMP's own source ---------------------------------
#define NPLN_URL "https://github.com/InfinityMP/NobodyPlaysLonelyNow"
#define NPLN_ATTRIBUTION "Built on NobodyPlaysLonelyNow by anarqz, " NPLN_URL
#define LICENSE_LINE "GNU AGPL-3.0-or-later + ADDITIONAL-TERMS.md"
#define RAIDERSMP_SOURCE_URL "https://github.com/anarqz/RaidersMP"

static void about_build(const SprUiBuilder *b, void *user) {
    (void)user;
    if (!b || b->size < offsetof(SprUiBuilder, row_action) + sizeof b->row_action) return;
    b->section(b, T(K("raidersmp.nav.about", "About")));
    b->text(b, SPR_UI_TONE_NORMAL, "RaidersMP " RAIDERSMP_VERSION);
    b->text(b, SPR_UI_TONE_NORMAL, NPLN_ATTRIBUTION);
    if (b->row_action(b, "about.npln", "NobodyPlaysLonelyNow", NPLN_URL, NULL)) ui_open_url(NPLN_URL);
    b->text(b, SPR_UI_TONE_DIM, T(K("raidersmp.about.license", "License (RaidersMP and NobodyPlaysLonelyNow):")));
    b->text(b, SPR_UI_TONE_NORMAL, LICENSE_LINE);
    if (b->row_action(b, "about.source", T(K("raidersmp.about.source", "RaidersMP source code")), RAIDERSMP_SOURCE_URL, NULL))
        ui_open_url(RAIDERSMP_SOURCE_URL);
}

// ---- Lifecycle -------------------------------------------------------------------------------------------------------
static void on_ui_close(void *user) {
    (void)user;
    atomic_store(&g_nav_ready, 0);
    atomic_store(&g_ui, NULL);
    i18n_closed();
    infinity_update_close();
}

static void on_update_changed(void *user) { (void)user, ui_invalidate(); }
static void on_update_quit(void *user) { (void)user, g_api->quit(); }

static void updates_start(void) {
    static char dir[700], data[700];
    char channel[16];
    snprintf(dir, sizeof dir, "%s", g_api && g_api->mod_dir ? g_api->mod_dir : ".");
    int elsewhere = plat_getenv("RAIDERSMP_DATA_DIR", data, sizeof data) && data[0];
    int trials = own_setting("update_channel", NULL, channel, sizeof channel) && !strcmp(channel, "alpha");
    InfinityUpdateConfig c = {
        .size = sizeof c,
        .flags = INFINITY_UPDATE_ASK | (trials ? INFINITY_UPDATE_TRIALS : 0),
        .version = RAIDERSMP_VERSION,
        .mod_folder = dir,
        .data_folder = elsewhere ? data : NULL,
        .changed = on_update_changed,
        .log = raidersmp_core_log,
        .quit = g_api && SPR_PLUGIN_HAS(g_api, quit) && g_api->quit ? on_update_quit : NULL,
    };
    if (!infinity_update_open(&c)) mod_log("update: it could not start");
}
static int table_ok(const SprUiApi *ui) {
    return ui && ui->version >= SPR_UI_VERSION &&
           ui->size >= offsetof(SprUiApi, on_close) + sizeof ui->on_close &&
           ui->page && ui->nav_item && ui->tab && ui->invalidate && ui->on_close;
}

int ui_start(void) {
    atomic_store(&g_ui, NULL);
    atomic_store(&g_nav_ready, 0);
    i18n_start();
    const SprUiApi *ui = spr_ui_get(g_api);
    if (!table_ok(ui)) {
        mod_log("ui: runtime does not expose ui extension v1; continuing headless");
        return 0;
    }

    atomic_store(&g_ui, ui);
    updates_start();

    SprUiPage opt_pg = {
        .size = sizeof opt_pg,
        .layout = SPR_UI_LAYOUT_SIDEBAR_CONTENT,
        .id = PAGE_OPTIONS,
        .title = "RaidersMP",
        .start_entry = "account",
    };
    if (!ui->page(ui->ctx, &opt_pg)) {
        mod_log("ui: runtime refused options page registration");
        on_ui_close(NULL);
        return 0;
    }

    static const struct {
        const char *id;
        RaidersmpText label;
        SprUiBuildFn build;
    } kNav[] = {
        {"account", {K("raidersmp.nav.account", "Account")}, account_build},
        {"friends", {K("raidersmp.nav.friends", "Friends")}, friends_build},
        {"updates", {K("raidersmp.nav.updates", "Updates")}, updates_build},
        {"bug", {K("raidersmp.nav.bug", "Report a bug")}, bug_build},
        {"debug", {K("raidersmp.nav.debug", "Debug mode")}, debug_build},
        {"about", {K("raidersmp.nav.about", "About")}, about_build},
    };
    for (int i = 0; i < (int)(sizeof kNav / sizeof kNav[0]); i++) {
        SprUiNavItem e = {
            .size = sizeof e,
            .page = PAGE_OPTIONS,
            .id = kNav[i].id,
            .label = kNav[i].label.en,
            .order = i,
            .build = kNav[i].build,
            .label_key = kNav[i].label.key,
        };
        ui->nav_item(ui->ctx, &e);
    }

    atomic_store(&g_nav_ready, 1);
    ui_friends_badge();
    ui->on_close(ui->ctx, on_ui_close, NULL);
    return 1;
}
