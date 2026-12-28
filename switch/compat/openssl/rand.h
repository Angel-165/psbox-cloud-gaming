// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Minimal <openssl/rand.h> shim for usrsctp on Nintendo Switch (routes RAND_bytes to csrng).
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int xc_switch_rand_bytes(uint8_t* buf, int num);

static inline int RAND_bytes(uint8_t* buf, int num) {
    return xc_switch_rand_bytes(buf, num);
}

#ifdef __cplusplus
}
#endif
