// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// UI translation convenience macros for builder callbacks (requires `b` in scope).
#ifndef RAIDERSMP_UI_TEXT_H
#define RAIDERSMP_UI_TEXT_H

#include "mod.h"

#define T(text) raidersmp_tr(b, text)
#define SAY(tone, ...)                                                         \
    do {                                                                       \
        char said_[1024];                                                      \
        raidersmp_trf(b, said_, sizeof said_, __VA_ARGS__, NULL);                  \
        b->text(b, tone, said_);                                               \
    } while (0)

#endif
