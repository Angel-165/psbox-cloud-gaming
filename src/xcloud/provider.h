// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Streaming provider & tier policy model shared across auth, catalog,
// streaming, app orchestration, and UI.
#pragma once

#include <cstdint>

namespace xc::provider {

enum class ProviderKind : uint8_t {
    XboxCloud  = 0,  // Existing xCloud (Game Pass / BYOG)
    XboxHome   = 1,  // Existing Xbox Remote Play (xhome)
    GeForceNow = 2,  // GeForce NOW (Free tier baseline, paid tier ready)
};

enum class GfnTier : uint8_t {
    Unknown  = 0,
    Free     = 1,  // Ad-supported/queued, 60-min (3600s) session cap, 1080p/60 max
    Priority = 2,  // Paid Priority/Performance tier (longer sessions, priority queue, 1440p)
    Ultimate = 3,  // Paid Ultimate tier (4K/120/HDR/longest sessions)
};

struct GfnTierPolicy {
    GfnTier tier = GfnTier::Free;
    int maxSessionSeconds = 3600;  // 60 min baseline for Free; 21600 / 28800 for paid
    int maxWidth = 1920;
    int maxHeight = 1080;
    int maxFps = 60;
    bool priorityQueue = false;
    bool supportsPaidFeatures = false;
};

inline GfnTierPolicy policyForTier(GfnTier tier) {
    switch (tier) {
        case GfnTier::Ultimate:
            return GfnTierPolicy{
                GfnTier::Ultimate,
                28800,  // 8 hours
                3840,
                2160,
                120,
                true,
                true,
            };
        case GfnTier::Priority:
            return GfnTierPolicy{
                GfnTier::Priority,
                21600,  // 6 hours
                2560,
                1440,
                60,
                true,
                true,
            };
        case GfnTier::Free:
        case GfnTier::Unknown:
        default:
            return GfnTierPolicy{
                tier == GfnTier::Unknown ? GfnTier::Unknown : GfnTier::Free,
                3600,  // 60 minutes
                1920,
                1080,
                60,
                false,
                false,
            };
    }
}

inline const char* providerId(ProviderKind kind) {
    switch (kind) {
        case ProviderKind::XboxCloud:  return "xcloud";
        case ProviderKind::XboxHome:   return "xhome";
        case ProviderKind::GeForceNow: return "gfn";
        default:                       return "unknown";
    }
}

inline const char* providerDisplayName(ProviderKind kind) {
    switch (kind) {
        case ProviderKind::XboxCloud:  return "Xbox Cloud";
        case ProviderKind::XboxHome:   return "Xbox Console";
        case ProviderKind::GeForceNow: return "GeForce NOW";
        default:                       return "Unknown";
    }
}

}  // namespace xc::provider
