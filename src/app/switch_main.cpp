// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Nintendo Switch entry point: creates early SDMC boot log and runs xc::app::runApp().
#include "app/app_core.h"
#include "util/fs.h"
#include "util/log.h"

#include <cstdio>
#include <cstdlib>

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    xc::fs::makeDirs("sdmc:/switch/psbox");
    if (FILE* f = std::freopen("sdmc:/switch/psbox/boot.log", "a", stderr)) {
        (void)f;
        std::setvbuf(stderr, nullptr, _IOLBF, 0);
    }
    std::fprintf(stderr, "=== PSBox Nintendo Switch starting ===\n");
    std::fflush(stderr);

    const int rc = xc::app::runApp();
    if (rc != 0) {
        XC_LOGE("switch main: runApp returned %d", rc);
    }
    std::fprintf(stderr, "=== PSBox Nintendo Switch exiting (code=%d) ===\n", rc);
    std::fflush(nullptr);
    return rc;
}
