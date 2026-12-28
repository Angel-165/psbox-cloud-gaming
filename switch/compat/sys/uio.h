// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Minimal <sys/uio.h> shim for Nintendo Switch (struct iovec comes from libnx <sys/_iovec.h>).
#pragma once

#include <sys/_iovec.h>

#ifndef UIO_MAXIOV
#define UIO_MAXIOV 1024
#endif
