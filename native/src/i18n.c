// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// Localization over SPR-Recomp-Project's "ui" extension catalogs (mods/raidersmp/i18n/<lang>.json).
// Falls back to the inline English string when the UI extension is inactive or a key is missing.
#include "mod.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

enum { NAMES_MAX = 8 };

static _Atomic(const SprUiApi *) g_i18n_ui;

void i18n_start(void) {
    const SprUiApi *ui = g_api ? spr_ui_get(g_api) : NULL;
    if (ui && !(ui->version >= SPR_UI_VERSION && SPR_UI_HAS(ui, SprUiApi, format) && ui->text && ui->format))
        ui = NULL;
    atomic_store(&g_i18n_ui, ui);
}

void i18n_closed(void) { atomic_store(&g_i18n_ui, NULL); }

const char *mod_tr(const char *key, const char *en) {
    const SprUiApi *ui = atomic_load(&g_i18n_ui);
    return (ui && ui->text) ? ui->text(ui->ctx, key, en) : en;
}

const char *raidersmp_tr(const SprUiBuilder *b, const char *key, const char *en) {
    if (b && SPR_UI_HAS(b, SprUiBuilder, tr) && b->tr) return b->tr(b, key, en);
    return mod_tr(key, en);
}

static size_t fill(char *out, size_t cap, const char *text, const char *const *names, const char *const *values, int n) {
    size_t k = 0;
    while (*text && k + 1 < cap) {
        const char *with = NULL;
        if (*text == '{') {
            for (int i = 0; i < n && !with; i++) {
                size_t len = strlen(names[i]);
                if (!strncmp(text + 1, names[i], len) && text[1 + len] == '}') {
                    with = values[i] ? values[i] : "";
                    text += len + 2;
                }
            }
        }
        if (!with) {
            out[k++] = *text++;
            continue;
        }
        while (*with && k + 1 < cap) out[k++] = *with++;
    }
    out[k] = 0;
    return k;
}

size_t raidersmp_trfv(const SprUiBuilder *b, char *out, size_t cap, const char *key, const char *en, va_list ap) {
    const char *names[NAMES_MAX], *values[NAMES_MAX];
    int n = 0;
    for (const char *name; (name = va_arg(ap, const char *)) != NULL;) {
        const char *value = va_arg(ap, const char *);
        if (n < NAMES_MAX) {
            names[n] = name;
            values[n++] = value;
        }
    }
    if (!cap) return 0;
    out[0] = 0;
    if (!key) return fill(out, cap, en ? en : "", names, values, n);
    if (b && SPR_UI_HAS(b, SprUiBuilder, trf) && b->trf) {
        const char *text = b->trf(b, key, en, names, values, n);
        size_t len = text ? strlen(text) : 0;
        if (len >= cap) len = cap - 1;
        if (len) memcpy(out, text, len);
        out[len] = 0;
        return len;
    }
    const SprUiApi *ui = atomic_load(&g_i18n_ui);
    if (ui && SPR_UI_HAS(ui, SprUiApi, format) && ui->format)
        return ui->format(ui->ctx, key, en, names, values, n, out, cap);
    return fill(out, cap, en ? en : "", names, values, n);
}

size_t raidersmp_trf(const SprUiBuilder *b, char *out, size_t cap, const char *key, const char *en, ...) {
    va_list ap;
    va_start(ap, en);
    size_t len = raidersmp_trfv(b, out, cap, key, en, ap);
    va_end(ap);
    return len;
}

void raidersmp_notice(int seconds, const char *key, const char *en, ...) {
    char line[512];
    va_list ap;
    va_start(ap, en);
    raidersmp_trfv(NULL, line, sizeof line, NULL, en, ap);
    va_end(ap);
    mod_log("notice: %s", line);
    if (!g_api || !SPR_PLUGIN_HAS(g_api, notice) || !g_api->notice) return;
    va_start(ap, en);
    raidersmp_trfv(NULL, line, sizeof line, key, en, ap);
    va_end(ap);
    g_api->notice(line, seconds);
}

const char *raidersmp_num(char *buf, size_t cap, long long value) {
    snprintf(buf, cap, "%lld", value);
    return buf;
}
