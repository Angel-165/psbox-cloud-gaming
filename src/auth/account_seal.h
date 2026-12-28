// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// The saved sign-in (refresh/access tokens) is kept sealed on disk:
//   - v3 (current): OS-native secret protection (Windows DPAPI) where supported,
//     otherwise AES-256-GCM with AAD under a per-save HKDF-SHA256 key derived from
//     platform::deviceHardwareId() and a private per-device random key file.
//   - v2 (legacy, read-only): SHA-256 + AES-256-GCM without AAD, kept solely so
//     existing sign-ins open cleanly and migrate transparently to v3 on load.
// A copy of the file that leaves the device (a backup, a shared folder, a leak)
// cannot be used elsewhere. It is not a defence against someone with full access
// to the device itself: the app must be able to open the file unattended.
#pragma once

#include <string>

namespace xc::auth {

// `plain` sealed as a small JSON document (version 3); empty on failure.
std::string sealAccount(const std::string& plain);
// The reverse; false for anything that is not a sealed document (v2 or v3) made on this device.
bool unsealAccount(const std::string& sealed, std::string& plain);
// True when `text` is a sealed document (v2 or v3, whoever made it).
bool isSealedAccount(const std::string& text);
// True when `text` uses the legacy v2 seal format (safe to open and transparently upgrade to v3).
bool isLegacySealedAccount(const std::string& text);
// Securely zeroes `s`'s buffer using mbedtls_platform_zeroize before clearing it.
void secureZero(std::string& s);

}  // namespace xc::auth
