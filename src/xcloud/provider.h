// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Streaming provider & tier policy model shared across auth, catalog,
// streaming, app orchestration, and UI.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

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

struct GfnLinkedStoreInfo {
    std::string store;             // lowercase canonical PSBox slug ("steam", "ubisoft", "gaijin", ...)
    std::string alsPlatform;       // uppercase ALS/GraphQL token ("STEAM", "UPLAY", "GAIJIN", ...)
    std::string displayName;       // storefront display name if provided by API, else canonical label
    bool linked = false;
    bool linkingSupported = true;  // true for the 7 linkable stores / AccountLinkingSso||AccountGamesSyncing; false for EA/F2P
    std::string userDisplayName;
    std::string userIdentifier;
    std::string syncState;         // e.g. "SYNC_SUCCESS", "SYNC_IN_PROGRESS", "SYNC_ERROR"
    int syncedGames = 0;           // from accountSyncingData.totalNumberOfSyncedGfnGames
    std::string syncDate;
    int64_t expiresIn = 0;         // 0 or -1 = no expiry; < -1 = expired
    bool syncSupported = true;     // false for SSO-only storefronts (e.g. Epic Games on GFN)

    bool operator==(const GfnLinkedStoreInfo& o) const {
        return store == o.store && alsPlatform == o.alsPlatform && displayName == o.displayName &&
               linked == o.linked && linkingSupported == o.linkingSupported &&
               userDisplayName == o.userDisplayName && userIdentifier == o.userIdentifier &&
               syncState == o.syncState && syncedGames == o.syncedGames &&
               syncDate == o.syncDate && expiresIn == o.expiresIn &&
               syncSupported == o.syncSupported;
    }
    bool operator!=(const GfnLinkedStoreInfo& o) const { return !(*this == o); }
};

struct GfnStoreLinkStatus {
    bool active = false;
    bool cancelling = false;
    std::string store;             // lowercase canonical slug ("steam", "gaijin", ...)
    std::string mode;              // "loopback" | "device_code"
    std::string userCode;
    std::string verificationUri;
    std::string verificationUriComplete;
    std::string statusText;
    std::string error;
    bool busy = false;
};

}  // namespace xc::provider
