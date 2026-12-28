// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// RaidersMP: entry point called by SPR-Recomp-Project before guest modules load.
#include "net.h"
#include "plat_http.h"

#include <stdio.h>
#include <string.h>

const SprPluginApi *g_api;

uint64_t raidersmp_sym(const char *name) {
    return (g_api && SPR_PLUGIN_HAS(g_api, guest_symbol) && g_api->guest_symbol && name)
             ? g_api->guest_symbol(name)
             : 0;
}

static void on_game_loaded(void *user) {
    (void)user;
    mod_log("game loaded: main=%#llx sdk=%#llx",
            (unsigned long long)(g_api->module_base ? g_api->module_base("main") : 0),
            (unsigned long long)(g_api->module_base ? g_api->module_base("sdk") : 0));
    if (g_cfg.mode == RAIDERSMP_ONLINE) game_install();
}

static void on_module_loaded(const char *name, uint64_t base, uint64_t size, void *user) {
    (void)user;
    mod_log("module loaded: %s base=%#llx size=%#llx",
            name ? name : "?", (unsigned long long)base, (unsigned long long)size);
}

static void on_frame(SprCpu *c, uint64_t frame, void *user) {
    (void)c;
    (void)frame;
    (void)user;
    online_on_frame();
}

static void on_http_log(const char *method, const char *url, int status, size_t bytes, unsigned ms, const char *err) {
    if (!g_cfg.verbose) return;
    if (status > 0) mod_trace("http: %s %s -> %d (%u bytes, %u ms)", method, url, status, (unsigned)bytes, ms);
    else mod_trace("http: %s %s -> ERR %s (%u ms)", method, url, (err && *err) ? err : "no answer", ms);
}

static void on_exit_cb(void *user) {
    (void)user;
    mod_log("shutting down");
    if (g_cfg.mode == RAIDERSMP_ONLINE) {
        seat_exit();
        net_stop();
    }
    raidersmp_log_close();
}

SPR_PLUGIN_EXPORT int spr_plugin_init(const SprPluginApi *api, uint32_t api_version, const char **message) {
    static char why[256];
    if (!api || api_version < SPR_PLUGIN_API_VERSION ||
        !SPR_PLUGIN_HAS(api, log) || !SPR_PLUGIN_HAS(api, override_symbol) ||
        !SPR_PLUGIN_HAS(api, override_address) || !SPR_PLUGIN_HAS(api, call_original) ||
        !SPR_PLUGIN_HAS(api, on_game_loaded) || !SPR_PLUGIN_HAS(api, on_module_loaded) ||
        !SPR_PLUGIN_HAS(api, call) || !SPR_PLUGIN_HAS(api, guest_symbol) ||
        !SPR_PLUGIN_HAS(api, module_base)) {
        snprintf(why, sizeof why, "RaidersMP %s needs SPR-Recomp-Project plugin API %u or newer.",
                 RAIDERSMP_VERSION, (unsigned)SPR_PLUGIN_API_VERSION);
        if (message) *message = why;
        return 1;
    }

    if (api->game_version && *api->game_version && strcmp(api->game_version, RAIDERSMP_GAME_VERSION) != 0 &&
        strcmp(api->game_version, RAIDERSMP_GAME_BUILD) != 0) {
        snprintf(why, sizeof why, "RaidersMP %s supports Splatoon Raiders %s (found %s).",
                 RAIDERSMP_VERSION, RAIDERSMP_GAME_VERSION, api->game_version);
        if (message) *message = why;
        return 1;
    }

    g_api = api;
    raidersmp_log_open();
    raidersmp_config_load();
    plat_http_set_logger(on_http_log);
    i18n_start();
    mod_log("RaidersMP %s on SPR-Recomp-Project %s, game %s (slot %d, mode %s, debug %d)",
            RAIDERSMP_VERSION,
            api->port_version ? api->port_version : "?",
            api->game_version ? api->game_version : "?",
            g_cfg.slot,
            raidersmp_mode_name(g_cfg.mode),
            g_cfg.verbose ? 1 : 0);

    if (g_cfg.mode == RAIDERSMP_OFF) return 0;

    if (g_cfg.mode == RAIDERSMP_ONLINE && online_install() < 0) {
        g_cfg.mode = RAIDERSMP_TRACE;
        raidersmp_notice(8, K("raidersmp.notice.offline_fallback",
                          "RaidersMP: could not start online mode (see mods/raidersmp/raidersmp.log)."), NULL);
    }
    if (g_cfg.mode == RAIDERSMP_ONLINE || (g_cfg.mode == RAIDERSMP_TRACE && g_cfg.net)) {
        if (netsock_install() < 0) {
            raidersmp_notice(8, K("raidersmp.notice.no_network",
                              "RaidersMP: host sockets unavailable (see mods/raidersmp/raidersmp.log)."), NULL);
        }
        fiber_install();
    }
    nettrace_install();

    api->on_game_loaded(on_game_loaded, NULL);
    api->on_module_loaded(on_module_loaded, NULL);
    if (SPR_PLUGIN_HAS(api, on_guest_frame) && api->on_guest_frame) api->on_guest_frame(on_frame, NULL);
    if (SPR_PLUGIN_HAS(api, on_exit) && api->on_exit) api->on_exit(on_exit_cb, NULL);

    ui_start();
    if (g_cfg.mode == RAIDERSMP_ONLINE) {
        net_start();
        seat_start();
    }
    return 0;
}
