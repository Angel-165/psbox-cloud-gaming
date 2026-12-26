// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "gfn/gfn_client.h"

#include "net/http.h"
#include "util/fs.h"
#include "util/json.h"
#include "util/log.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <string_view>
#include <utility>

namespace xc::gfn {

namespace {

constexpr int kGfnCacheVersion = 3;
constexpr int kMaxCatalogPages = 50;
constexpr size_t kMaxRecentEntries = 50;
constexpr size_t kMaxPopularRowItems = 60;
constexpr size_t kMaxGenreRows = 16;

constexpr const char* kGfnCatalogGraphqlQuery =
    "query ($vpcId: String, $language: String, $after: String, $first: Int) { "
    "apps(vpcId: $vpcId, language: $language, after: $after, first: $first) { "
    "numberReturned "
    "pageInfo { hasNextPage endCursor } "
    "items { "
    "id title sortName shortDescription publisherName genres computedValues { paymentModels { __typename } } "
    "images { GAME_BOX_ART HERO_IMAGE KEY_ART TV_BANNER } "
    "variants { id appStore storeUrl osType supportedControls paymentModels { __typename } gfn { library { status selected } } } "
    "gfn { playType } "
    "} "
    "} "
    "}";

constexpr const char* kGfnUserAccountQuery =
    "{ userAccount { subscriptions { id } storesData { store accountLinkingData { "
    "userDisplayName expiresIn userIdentifier accountSyncingData { totalNumberOfSyncedGfnGames syncState syncDate } "
    "} } } }";

constexpr const char* kGfnLibraryPanelsQuery =
    "query GetStorePanels($vpcId: String!, $locale: String!, $panelNames: [String]!) { "
    "panels(vpcId: $vpcId, language: $locale, names: $panelNames) { "
    "id name sections { id title items { __typename ... on GameItem { app { "
    "id title variants { id appStore } "
    "} } } } } }";

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string toUpperAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string normalizeUrl(std::string url) {
    if (url.rfind("//", 0) == 0) {
        return "https:" + url;
    }
    return url;
}

std::string jsonIdString(const json::Value& v) {
    if (v.isString()) return v.str();
    if (v.isNumber()) {
        int64_t n = v.asInt(0);
        return std::to_string(n);
    }
    return {};
}

std::string extractImageUrl(const json::Value& v) {
    if (v.isString()) return normalizeUrl(v.str());
    if (v.isObject()) {
        std::string u = v["url"].str(v["URL"].str());
        return normalizeUrl(std::move(u));
    }
    return {};
}

bool controlIndicatesMkb(const std::string& ctrl) {
    const std::string u = toUpperAscii(ctrl);
    return u.find("KEYBOARD") != std::string::npos ||
           u.find("MOUSE") != std::string::npos ||
           u == "MKB";
}

std::string canonicalStoreToken(const std::string& raw) {
    const std::string l = toLowerAscii(raw);
    if (l.empty() || l == "all") return {};
    if (l == "steam" || l.find("steam") != std::string::npos) return "steam";
    if (l == "epic" || l == "egs" || l.find("epic") != std::string::npos) return "epic";
    if (l == "ubisoft" || l == "uplay" || l.find("ubisoft") != std::string::npos) return "ubisoft";
    if (l == "xbox" || l == "ms_store" || l == "microsoft" || l == "microsoft_store" ||
        l == "game_pass" || l.find("xbox") != std::string::npos || l.find("microsoft") != std::string::npos) {
        return "xbox";
    }
    if (l == "ea" || l == "ea_app" || l == "origin") return "ea";
    if (l == "gog") return "gog";
    if (l == "battlenet" || l == "battle_net" || l == "battle.net") return "battlenet";
    if (l == "nvidia" || l == "gfn" || l == "f2p") return "nvidia";
    return l;
}

bool storeMatches(const std::string& appStore, const std::string& normalizedFilter) {
    if (normalizedFilter.empty()) return true;
    const std::string tok = canonicalStoreToken(appStore);
    if (!tok.empty() && tok == normalizedFilter) return true;
    return toLowerAscii(appStore).find(normalizedFilter) != std::string::npos;
}

std::vector<std::string> splitStoreFilters(const std::string& raw) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= raw.size()) {
        size_t comma = raw.find(',', pos);
        size_t end = (comma == std::string::npos) ? raw.size() : comma;
        std::string tok = canonicalStoreToken(raw.substr(pos, end - pos));
        if (!tok.empty() && std::find(out.begin(), out.end(), tok) == out.end()) {
            out.push_back(std::move(tok));
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}

bool storeMatchesAny(const std::string& appStore, const std::vector<std::string>& filters) {
    if (filters.empty()) return true;
    for (const auto& f : filters) {
        if (storeMatches(appStore, f)) return true;
    }
    return false;
}

const GfnVariant* selectVariant(const GfnGame& game, const std::string& storeFilter) {
    const auto filters = splitStoreFilters(storeFilter);
    const GfnVariant* firstMatching = nullptr;
    const GfnVariant* firstOwned = nullptr;
    const GfnVariant* firstWithId = nullptr;
    const GfnVariant* firstFree = nullptr;

    for (const auto& v : game.variants) {
        if (!filters.empty()) {
            if (storeMatchesAny(v.appStore, filters)) {
                if (v.owned) return &v;
                if (!firstMatching) firstMatching = &v;
            }
        } else {
            if (v.freeToPlay && !firstFree) firstFree = &v;
            if (v.owned && !firstOwned) firstOwned = &v;
            if (!v.appId.empty() && !firstWithId) firstWithId = &v;
        }
    }

    if (!filters.empty()) return firstMatching;
    if (firstOwned) return firstOwned;
    if (firstFree) return firstFree;
    if (firstWithId) return firstWithId;
    return game.variants.empty() ? nullptr : &game.variants.front();
}

// An entitlement in one store does not unlock another store's variant.
// Older caches may only have title-level ownership.
bool ownsVariant(const GfnGame& game, const GfnVariant* selected) {
    if (selected && selected->owned) return true;
    return game.owned && std::none_of(game.variants.begin(), game.variants.end(),
                                     [](const auto& v) { return v.owned; });
}

void parseLibraryBlock(const json::Value& libObj, bool& outOwned, bool& outSelected) {
    if (!libObj.isObject()) return;
    const std::string status = toUpperAscii(libObj["status"].str());
    const bool selected = libObj["selected"].asBool(false);
    if (selected) outSelected = true;
    const bool statusOwned =
        status == "OWNED" || status == "IN_LIBRARY" || status == "SYNCED" ||
        status == "ADDED" || status == "USER_ADDED" || status == "PURCHASED" ||
        status == "ENTITLED";
    if (statusOwned || selected) outOwned = true;
}

bool freePaymentModel(const json::Value& models) {
    for (const auto& model : models.items()) {
        if (model["__typename"].str() == "FreeToPlayPaymentModel") return true;
    }
    return false;
}

GfnGame parseGameItem(const json::Value& item) {
    GfnGame g;
    g.cmsId = jsonIdString(item["id"]);
    if (g.cmsId.empty()) g.cmsId = jsonIdString(item["cmsId"]);
    g.title = item["title"].str();
    g.sortName = item["sortName"].str(g.title);
    if (g.sortName.empty()) g.sortName = g.title;
    g.publisherName = item["publisherName"].str(item["publisher"].str());
    g.description = item["shortDescription"].str(item["description"].str());

    for (const auto& genreVal : item["genres"].items()) {
        std::string genre = genreVal.isObject() ? genreVal["name"].str() : genreVal.str();
        if (!genre.empty() &&
            std::find(g.genres.begin(), g.genres.end(), genre) == g.genres.end()) {
            g.genres.push_back(std::move(genre));
        }
    }

    const auto& images = item["images"];
    if (images.isObject()) {
        g.boxArtUrl = extractImageUrl(images["GAME_BOX_ART"]);
        g.heroUrl = extractImageUrl(images["HERO_IMAGE"]);
        g.keyArtUrl = extractImageUrl(images["KEY_ART"]);
        g.tvBannerUrl = extractImageUrl(images["TV_BANNER"]);
    } else if (images.isArray()) {
        for (const auto& img : images.items()) {
            if (!img.isObject()) continue;
            const std::string kind = toUpperAscii(img["imageType"].str(img["type"].str()));
            const std::string url = extractImageUrl(img);
            if (url.empty()) continue;
            if (kind == "GAME_BOX_ART" && g.boxArtUrl.empty()) g.boxArtUrl = url;
            else if (kind == "HERO_IMAGE" && g.heroUrl.empty()) g.heroUrl = url;
            else if (kind == "KEY_ART" && g.keyArtUrl.empty()) g.keyArtUrl = url;
            else if (kind == "TV_BANNER" && g.tvBannerUrl.empty()) g.tvBannerUrl = url;
        }
    }
    if (g.boxArtUrl.empty()) {
        g.boxArtUrl = !g.keyArtUrl.empty() ? g.keyArtUrl : g.tvBannerUrl;
    }
    if (g.heroUrl.empty()) {
        g.heroUrl = !g.tvBannerUrl.empty() ? g.tvBannerUrl : g.keyArtUrl;
    }

    const auto& gfnObj = item["gfn"];
    g.playType = toUpperAscii(gfnObj["playType"].str(item["playType"].str()));
    g.catalogType = gfnObj["catalogType"].str(item["catalogType"].str());
    g.freeToPlay = (g.playType == "FREE_TO_PLAY") || gfnObj["freeToPlay"].asBool(false) ||
                   freePaymentModel(item["computedValues"]["paymentModels"]);

    if (gfnObj.has("library")) {
        parseLibraryBlock(gfnObj["library"], g.owned, g.selected);
    }
    if (item.has("library")) {
        parseLibraryBlock(item["library"], g.owned, g.selected);
    }

    for (const auto& varVal : item["variants"].items()) {
        if (!varVal.isObject()) continue;
        GfnVariant v;
        v.appId = jsonIdString(varVal["id"]);
        if (v.appId.empty()) v.appId = jsonIdString(varVal["appId"]);
        v.appStore = toUpperAscii(varVal["appStore"].str(varVal["store"].str(varVal["storeName"].str())));
        v.storeUrl = normalizeUrl(varVal["storeUrl"].str());
        v.osType = toUpperAscii(varVal["osType"].str());
        for (const auto& ctrl : varVal["supportedControls"].items()) {
            const std::string c = ctrl.str();
            if (!c.empty()) {
                v.supportedControls.push_back(c);
                if (controlIndicatesMkb(c)) g.mouseKeyboard = true;
            }
        }
        v.freeToPlay = freePaymentModel(varVal["paymentModels"]);
        if (v.freeToPlay) g.freeToPlay = true;
        bool varSelected = false;
        if (varVal["gfn"].has("library")) {
            parseLibraryBlock(varVal["gfn"]["library"], v.owned, varSelected);
        }
        if (varVal.has("library")) {
            parseLibraryBlock(varVal["library"], v.owned, varSelected);
        }
        if (v.owned) g.owned = true;
        if (varSelected) g.selected = true;
        g.variants.push_back(std::move(v));
    }

    if (const GfnVariant* primary = selectVariant(g, {})) {
        g.appId = !primary->appId.empty() ? primary->appId : g.cmsId;
        g.storePlatform = primary->appStore;
    } else {
        g.appId = jsonIdString(item["appId"]);
        if (g.appId.empty()) g.appId = g.cmsId;
        g.storePlatform = toUpperAscii(item["storePlatform"].str());
    }
    if (g.storePlatform.empty() && g.freeToPlay) {
        g.storePlatform = "F2P";
    }
    return g;
}

json::Value serializeGame(const GfnGame& g) {
    json::Value obj = json::Value::object();
    obj.set("cmsId", g.cmsId);
    obj.set("appId", g.appId);
    obj.set("title", g.title);
    obj.set("sortName", g.sortName);
    obj.set("publisherName", g.publisherName);
    obj.set("description", g.description);

    json::Value genres = json::Value::array();
    for (const auto& genre : g.genres) genres.push(genre);
    obj.set("genres", std::move(genres));

    obj.set("boxArtUrl", g.boxArtUrl);
    obj.set("heroUrl", g.heroUrl);
    obj.set("keyArtUrl", g.keyArtUrl);
    obj.set("tvBannerUrl", g.tvBannerUrl);
    obj.set("storePlatform", g.storePlatform);
    obj.set("playType", g.playType);
    obj.set("catalogType", g.catalogType);
    obj.set("freeToPlay", g.freeToPlay);
    obj.set("owned", g.owned);
    obj.set("selected", g.selected);
    obj.set("mouseKeyboard", g.mouseKeyboard);

    json::Value variants = json::Value::array();
    for (const auto& v : g.variants) {
        json::Value vo = json::Value::object();
        vo.set("appId", v.appId);
        vo.set("appStore", v.appStore);
        vo.set("storeUrl", v.storeUrl);
        vo.set("osType", v.osType);
        vo.set("owned", v.owned);
        vo.set("freeToPlay", v.freeToPlay);
        json::Value ctrls = json::Value::array();
        for (const auto& c : v.supportedControls) ctrls.push(c);
        vo.set("supportedControls", std::move(ctrls));
        variants.push(std::move(vo));
    }
    obj.set("variants", std::move(variants));
    return obj;
}

GfnGame deserializeGame(const json::Value& obj) {
    GfnGame g;
    g.cmsId = obj["cmsId"].str();
    g.appId = obj["appId"].str();
    g.title = obj["title"].str();
    g.sortName = obj["sortName"].str(g.title);
    g.publisherName = obj["publisherName"].str();
    g.description = obj["description"].str();
    for (const auto& genre : obj["genres"].items()) {
        if (!genre.str().empty()) g.genres.push_back(genre.str());
    }
    g.boxArtUrl = obj["boxArtUrl"].str();
    g.heroUrl = obj["heroUrl"].str();
    g.keyArtUrl = obj["keyArtUrl"].str();
    g.tvBannerUrl = obj["tvBannerUrl"].str();
    g.storePlatform = obj["storePlatform"].str();
    g.playType = obj["playType"].str();
    g.catalogType = obj["catalogType"].str();
    g.freeToPlay = obj["freeToPlay"].asBool(false);
    g.owned = obj["owned"].asBool(false);
    g.selected = obj["selected"].asBool(false);
    g.mouseKeyboard = obj["mouseKeyboard"].asBool(false);

    for (const auto& vo : obj["variants"].items()) {
        if (!vo.isObject()) continue;
        GfnVariant v;
        v.appId = vo["appId"].str();
        v.appStore = vo["appStore"].str();
        v.storeUrl = vo["storeUrl"].str();
        v.osType = vo["osType"].str();
        v.owned = vo["owned"].asBool(false);
        v.freeToPlay = vo["freeToPlay"].asBool(false);
        for (const auto& c : vo["supportedControls"].items()) {
            if (!c.str().empty()) v.supportedControls.push_back(c.str());
        }
        g.variants.push_back(std::move(v));
    }
    if (g.appId.empty()) g.appId = g.cmsId;
    return g;
}

std::string sortKeyOf(const GfnGame& g) {
    return toLowerAscii(g.sortName.empty() ? g.title : g.sortName);
}

std::string describeHttpError(const net::Response& r) {
    if (r.status == 0) return r.error.empty() ? "network error" : r.error;
    return "HTTP " + std::to_string(r.status);
}

}  // namespace

std::string canonicalProductId(const std::string& cmsIdOrProductId) {
    if (cmsIdOrProductId.empty()) return {};
    if (isGfnProductId(cmsIdOrProductId)) return cmsIdOrProductId;
    return "gfn:" + cmsIdOrProductId;
}

std::string stripProductIdPrefix(const std::string& productId) {
    if (isGfnProductId(productId)) return productId.substr(4);
    return productId;
}

bool isGfnProductId(const std::string& productId) {
    return productId.rfind("gfn:", 0) == 0;
}

bool matchesStoreFilter(const GfnGame& game, const std::string& storeFilter) {
    const auto filters = splitStoreFilters(storeFilter);
    if (filters.empty()) return true;
    for (const auto& v : game.variants) {
        if (storeMatchesAny(v.appStore, filters)) return true;
    }
    if (!game.storePlatform.empty() && storeMatchesAny(game.storePlatform, filters)) {
        return true;
    }
    return false;
}

ui::GameTile toGameTile(const GfnGame& game, const provider::GfnTierPolicy& tierPolicy,
                        const std::string& storeFilter) {
    ui::GameTile t;
    t.productId = canonicalProductId(game.cmsId);
    t.provider = provider::ProviderKind::GeForceNow;
    t.providerGameId = game.cmsId;
    t.name = game.title;
    t.publisher = game.publisherName;
    t.description = game.description;
    t.categories = game.genres;

    const GfnVariant* v = selectVariant(game, storeFilter);
    if (v) {
        t.titleId = !v->appId.empty() ? v->appId : (!game.appId.empty() ? game.appId : game.cmsId);
        t.storePlatform = !v->appStore.empty() ? v->appStore : game.storePlatform;
    } else {
        t.titleId = !game.appId.empty() ? game.appId : game.cmsId;
        t.storePlatform = game.storePlatform;
    }
    if (t.storePlatform.empty() && game.freeToPlay) {
        t.storePlatform = "F2P";
    }

    t.tileUrl = !game.boxArtUrl.empty()
                    ? game.boxArtUrl
                    : (!game.keyArtUrl.empty() ? game.keyArtUrl : game.tvBannerUrl);
    t.heroUrl = !game.heroUrl.empty()
                    ? game.heroUrl
                    : (!game.tvBannerUrl.empty() ? game.tvBannerUrl
                                                 : (!game.keyArtUrl.empty() ? game.keyArtUrl : game.boxArtUrl));

    bool variantMkb = false;
    if (v) {
        for (const auto& c : v->supportedControls) {
            if (controlIndicatesMkb(c)) {
                variantMkb = true;
                break;
            }
        }
    }
    t.mouseKeyboard = game.mouseKeyboard || variantMkb;

    const bool effectiveOwned = ownsVariant(game, v);
    t.freeToPlay = game.freeToPlay && (!v || v->freeToPlay ||
        std::none_of(game.variants.begin(), game.variants.end(), [](const auto& x) { return x.freeToPlay; }));
    t.freeInStore = t.freeToPlay;
    // GeForce NOW lets players launch any catalog title with a valid appId
    // and sign into their PC store (Steam, Epic, EA, GOG, Ubisoft) in the VM;
    // keep `purchasable` true when neither F2P nor synced-owned in GFN.
    t.playable = !t.titleId.empty();
    t.purchasable = !t.freeToPlay && !effectiveOwned;
    t.detailed = !t.description.empty();
    t.sessionLimitSeconds = tierPolicy.maxSessionSeconds;

    // Populate unique multi-store launch variants for Details store selector
    for (const auto& gv : game.variants) {
        if (gv.appId.empty() || gv.appStore.empty()) continue;
        const bool dup = std::any_of(t.storeVariants.begin(), t.storeVariants.end(), [&](const ui::GameTile::StoreVariant& sv) {
            return sv.appId == gv.appId || sv.store == gv.appStore;
        });
        if (!dup) {
            t.storeVariants.push_back({gv.appId, gv.appStore, ownsVariant(game, &gv), gv.freeToPlay, gv.storeUrl});
        }
    }
    if (t.storeVariants.empty() && !t.titleId.empty() && !t.storePlatform.empty()) {
        t.storeVariants.push_back({t.titleId, t.storePlatform, effectiveOwned, t.freeToPlay, v ? v->storeUrl : std::string{}});
    }
    return t;
}

GfnClient::GfnClient(auth::GfnEndpoints endpoints)
    : endpoints_(std::move(endpoints)) {}

GfnClient::GfnClient(auth::GfnEndpoints endpoints, const auth::GfnProfile& profile)
    : endpoints_(std::move(endpoints)) {
    if (!profile.streamingBaseUrl.empty()) endpoints_.cloudMatchBase = profile.streamingBaseUrl;
}

bool GfnClient::parseCatalogPage(const std::string& responseBody,
                                 std::vector<GfnGame>& outGames,
                                 bool& outHasNextPage,
                                 std::string& outEndCursor,
                                 std::string& err) {
    outGames.clear();
    outHasNextPage = false;
    outEndCursor.clear();

    auto j = json::parse(responseBody);
    if (!j || !j->isObject()) {
        err = "GFN catalog response is not valid JSON";
        return false;
    }

    const auto& root = *j;
    const json::Value* container = nullptr;
    if (root["data"].isObject()) {
        const auto& data = root["data"];
        if (data["apps"].isObject()) container = &data["apps"];
        else if (data["games"].isObject()) container = &data["games"];
    } else if (root["apps"].isObject()) {
        container = &root["apps"];
    } else if (root.has("items") && root["items"].isArray()) {
        container = &root;
    }

    if (!container) {
        if (root["errors"].isArray() && root["errors"].size() > 0) {
            std::string msg = root["errors"][0]["message"].str();
            err = msg.empty() ? "GFN catalog GraphQL error" : ("GFN catalog GraphQL error: " + msg);
        } else {
            err = "GFN catalog response missing data.apps";
        }
        return false;
    }

    const auto& pageInfo = (*container)["pageInfo"];
    if (pageInfo.isObject()) {
        outHasNextPage = pageInfo["hasNextPage"].asBool(false);
        outEndCursor = pageInfo["endCursor"].str(pageInfo["cursor"].str());
    }

    if (!(*container)["items"].isArray()) {
        err = "GFN catalog response missing games";
        return false;
    }
    for (const auto& item : (*container)["items"].items()) {
        if (!item.isObject()) continue;
        GfnGame g = parseGameItem(item);
        if (g.cmsId.empty() || g.title.empty()) continue;
        outGames.push_back(std::move(g));
    }
    return true;
}

static void authorizeCatalogRequest(net::Request& req, const auth::GfnEndpoints& endpoints,
                                const std::string& accessToken) {
    if (accessToken.empty()) return;
    req.headers.emplace_back("Authorization", endpoints.authScheme + " " + accessToken);
    req.headers.emplace_back("nv-client-id", "ec7e38d4-03af-4b58-b131-cfb0495903ab");
    req.headers.emplace_back("nv-client-type", "NATIVE");
    req.headers.emplace_back("nv-client-streamer", "NVIDIA-CLASSIC");
    req.headers.emplace_back("nv-client-version", "2.0.87.131");
#if defined(_WIN32)
    req.headers.emplace_back("nv-device-os", "WINDOWS");
#elif defined(__APPLE__)
    req.headers.emplace_back("nv-device-os", "MACOS");
#else
    req.headers.emplace_back("nv-device-os", "LINUX");
#endif
    req.headers.emplace_back("nv-device-type", "DESKTOP");
    req.headers.emplace_back("nv-device-make", "GENERIC");
    req.headers.emplace_back("nv-device-model", "PC");
    req.headers.emplace_back("User-Agent",
                             "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
                             "Chrome/128.0.0.0 Safari/537.36 GFN-PC/2.0.87.131");
}

bool GfnClient::parseUserAccountStores(const std::string& responseBody,
                                       std::vector<std::string>& outStores,
                                       std::string& err,
                                       int* outSyncedGames) {
    outStores.clear();
    if (outSyncedGames) *outSyncedGames = 0;
    auto j = json::parse(responseBody);
    if (!j || !j->isObject()) {
        err = "GFN userAccount response is not valid JSON";
        return false;
    }
    const auto& acct = (*j)["data"]["userAccount"];
    if (!acct.isObject()) {
        if ((*j)["errors"].isArray() && (*j)["errors"].size() > 0) {
            err = (*j)["errors"][0]["message"].str("GFN userAccount GraphQL error");
        } else {
            err = "GFN userAccount response missing data.userAccount";
        }
        return false;
    }
    int totalSynced = 0;
    for (const auto& entry : acct["storesData"].items()) {
        if (!entry.isObject()) continue;
        const auto& link = entry["accountLinkingData"];
        if (!link.isObject()) continue;
        const bool isLinked = !link["userIdentifier"].str().empty() ||
                              !link["userDisplayName"].str().empty() ||
                              link["accountSyncingData"].isObject();
        if (!isLinked) continue;
        std::string tok = canonicalStoreToken(entry["store"].str());
        if (!tok.empty() && std::find(outStores.begin(), outStores.end(), tok) == outStores.end()) {
            outStores.push_back(std::move(tok));
        }
        if (link["accountSyncingData"].isObject()) {
            totalSynced += static_cast<int>(std::max<int64_t>(0, link["accountSyncingData"]["totalNumberOfSyncedGfnGames"].asInt(0)));
        }
    }
    if (outSyncedGames) *outSyncedGames = totalSynced;
    return true;
}

bool GfnClient::fetchUserAccountStores(const std::string& accessToken,
                                       std::vector<std::string>& outStores,
                                       std::string& err,
                                       int* outSyncedGames) const {
    outStores.clear();
    if (outSyncedGames) *outSyncedGames = 0;
    if (endpoints_.catalogGraphql.empty() || accessToken.empty()) {
        err = "GFN userAccount unavailable";
        return false;
    }
    json::Value body = json::Value::object();
    body.set("query", kGfnUserAccountQuery);
    net::Request req;
    req.method = "POST";
    req.url = endpoints_.catalogGraphql;
    req.headers = {
        {"Content-Type", "application/json"},
        {"Accept", "application/json, text/plain, */*"},
    };
    authorizeCatalogRequest(req, endpoints_, accessToken);
    req.headers.emplace_back("Origin", "https://play.geforcenow.com");
    req.headers.emplace_back("Referer", "https://play.geforcenow.com/");
    req.headers.emplace_back("nv-browser-type", "CHROME");
    req.timeoutMs = 8000;
    req.body = body.dump();
    const net::Response resp = net::perform(req);
    if (!resp.ok()) {
        err = "GFN userAccount request failed: " + describeHttpError(resp);
        return false;
    }
    return parseUserAccountStores(resp.body, outStores, err, outSyncedGames);
}

bool GfnClient::parseLibraryPanelIds(const std::string& responseBody,
                                     std::set<std::string>& outCmsIds,
                                     std::set<std::string>& outVariantIds) {
    outCmsIds.clear();
    outVariantIds.clear();
    auto j = json::parse(responseBody);
    if (!j || !j->isObject() || !(*j)["data"]["panels"].isArray()) return false;
    for (const auto& panel : (*j)["data"]["panels"].items()) {
        if (!panel.isObject()) continue;
        for (const auto& section : panel["sections"].items()) {
            if (!section.isObject()) continue;
            for (const auto& item : section["items"].items()) {
                if (!item.isObject()) continue;
                const auto& app = item["app"];
                if (!app.isObject()) continue;
                const std::string cmsId = jsonIdString(app["id"]);
                if (!cmsId.empty()) outCmsIds.insert(cmsId);
                for (const auto& v : app["variants"].items()) {
                    if (!v.isObject()) continue;
                    const std::string vid = jsonIdString(v["id"]);
                    if (!vid.empty()) outVariantIds.insert(vid);
                }
            }
        }
    }
    return true;
}

bool GfnClient::resolveRegion(const std::string& accessToken, std::string& region, std::string& err,
                              std::vector<std::string>* streamingRegions) const {
    if (streamingRegions) streamingRegions->clear();
    if ((region.empty() || streamingRegions) && !accessToken.empty()) {
        net::Request info;
        info.url = endpoints_.cloudMatchBase;
        while (!info.url.empty() && info.url.back() == '/') info.url.pop_back();
        info.url += "/v2/serverInfo";
        info.headers.emplace_back("Accept", "application/json");
        authorizeCatalogRequest(info, endpoints_, accessToken);
        const auto response = net::perform(info);
        auto data = json::parse(response.body);
        if (response.ok() && data && (*data)["requestStatus"]["statusCode"].asInt(1) == 1) {
            if (region.empty()) region = (*data)["requestStatus"]["serverId"].str();
            // The catalog uses a VPC ID. CloudMatch advertises separate,
            // human-readable allocation regions for the current partner.
            if (streamingRegions) {
                for (const auto& field : (*data)["metaData"].items()) {
                    if (field["key"].str() != "gfn-regions") continue;
                    const auto list = field["value"].str();
                    size_t start = 0;
                    while (start < list.size() && streamingRegions->size() < 128) {
                        const auto end = list.find(',', start);
                        auto name = list.substr(start, end - start);
                        name.erase(0, name.find_first_not_of(" "));
                        name.erase(name.find_last_not_of(" ") + 1);
                        if (!name.empty() && name.size() <= 64 && name.find_first_of("\r\n") == std::string::npos)
                            streamingRegions->push_back(name);
                        if (end == std::string::npos) break;
                        start = end + 1;
                    }
                    break;
                }
            }
        }
        if (region.empty()) {
            err = "GFN regional server unavailable: " + describeHttpError(response);
            return false;
        }
    }
    return true;
}

bool GfnClient::fetchCatalog(std::vector<GfnGame>& out, std::string& err,
                             const std::string& accessToken,
                             const std::string& vpcId,
                             const std::string& language,
                             const std::atomic<bool>* cancel,
                             int pageSize) const {
    return fetchCatalog(accessToken, vpcId, language, out, err, cancel, pageSize);
}

bool GfnClient::fetchCatalog(const std::string& accessToken,
                             const std::string& vpcId,
                             const std::string& language,
                             std::vector<GfnGame>& out,
                             std::string& err,
                             const std::atomic<bool>* cancel,
                             int pageSize) const {
    out.clear();
    if (endpoints_.catalogGraphql.empty()) {
        err = "GFN catalogGraphql endpoint is empty";
        return false;
    }
    if (pageSize <= 0) pageSize = 200;

    if (cancel && cancel->load()) { err = "GFN catalog fetch cancelled"; return false; }
    std::string region = vpcId;
    if (!resolveRegion(accessToken, region, err)) return false;
    std::string locale = language.empty() ? "en_US" : language;
    std::replace(locale.begin(), locale.end(), '-', '_');
    std::string cursor;
    std::set<std::string> seenCursors;
    std::set<std::string> seenCmsIds;

    for (int page = 0; page < kMaxCatalogPages; ++page) {
        if (cancel && cancel->load()) {
            err = "GFN catalog fetch cancelled";
            return false;
        }

        json::Value vars = json::Value::object();
        vars.set("vpcId", region.empty() ? "GFN-PC" : region);
        vars.set("language", locale);
        if (!cursor.empty()) vars.set("after", cursor);
        vars.set("first", pageSize);

        json::Value body = json::Value::object();
        body.set("query", kGfnCatalogGraphqlQuery);
        body.set("variables", std::move(vars));

        net::Request req;
        req.method = "POST";
        req.url = endpoints_.catalogGraphql;
        req.headers = {
            {"Content-Type", "application/json"},
            {"Accept", "application/json"},
        };
        authorizeCatalogRequest(req, endpoints_, accessToken);
        req.headers.emplace_back("Origin", "https://play.geforcenow.com");
        req.headers.emplace_back("Referer", "https://play.geforcenow.com/");
        req.headers.emplace_back("nv-browser-type", "CHROME");
        req.body = body.dump();

        const net::Response resp = net::perform(req);
        if (!resp.ok()) {
            err = "GFN catalog request failed: " + describeHttpError(resp);
            return false;
        }

        std::vector<GfnGame> pageGames;
        bool hasNext = false;
        std::string nextCursor;
        if (!parseCatalogPage(resp.body, pageGames, hasNext, nextCursor, err)) {
            return false;
        }

        for (auto& g : pageGames) {
            if (seenCmsIds.insert(g.cmsId).second) {
                out.push_back(std::move(g));
            }
        }

        if (!hasNext) {
            // Best-effort merge of NVIDIA's LIBRARY panel ("My Library" / "My Private Games").
            if (!accessToken.empty() && (!cancel || !cancel->load())) {
                json::Value pVars = json::Value::object();
                pVars.set("vpcId", region.empty() ? "GFN-PC" : region);
                pVars.set("locale", locale);
                json::Value pNames = json::Value::array();
                pNames.push("LIBRARY");
                pVars.set("panelNames", std::move(pNames));
                json::Value pBody = json::Value::object();
                pBody.set("query", kGfnLibraryPanelsQuery);
                pBody.set("variables", std::move(pVars));
                net::Request pReq;
                pReq.method = "POST";
                pReq.url = endpoints_.catalogGraphql;
                pReq.headers = {
                    {"Content-Type", "application/json"},
                    {"Accept", "application/json, text/plain, */*"},
                };
                authorizeCatalogRequest(pReq, endpoints_, accessToken);
                pReq.headers.emplace_back("Origin", "https://play.geforcenow.com");
                pReq.headers.emplace_back("Referer", "https://play.geforcenow.com/");
                pReq.headers.emplace_back("nv-browser-type", "CHROME");
                pReq.timeoutMs = 8000;
                pReq.body = pBody.dump();
                const net::Response pResp = net::perform(pReq);
                std::set<std::string> libCms, libVars;
                if (pResp.ok() && parseLibraryPanelIds(pResp.body, libCms, libVars) &&
                    (!libCms.empty() || !libVars.empty())) {
                    for (auto& g : out) {
                        if (libCms.count(g.cmsId) > 0) g.owned = true;
                        for (auto& v : g.variants) {
                            if (libVars.count(v.appId) > 0) {
                                v.owned = true;
                                g.owned = true;
                            }
                        }
                    }
                }
            }
            return true;
        }
        if (nextCursor.empty() || !seenCursors.insert(nextCursor).second) {
            err = "Invalid GFN catalog cursor";
            return false;
        }
        cursor = std::move(nextCursor);
    }
    err = "GFN catalog pagination limit reached";
    return false;
}

void GfnCatalog::setTierPolicy(provider::GfnTierPolicy policy) {
    tierPolicy_ = policy;
    tierSetExplicitly_ = true;
}

void GfnCatalog::setTier(provider::GfnTier tier) {
    setTierPolicy(provider::policyForTier(tier));
}

void GfnCatalog::setStoreFilter(std::string storeFilter) {
    storeFilter_ = canonicalStoreToken(storeFilter);
    storeFilterSetExplicitly_ = true;
}

bool GfnCatalog::load(const GfnClient& client,
                      const std::string& accessToken,
                      const std::string& vpcId,
                      const std::string& language,
                      std::string& err,
                      const std::atomic<bool>* cancel) {
    std::vector<GfnGame> fetched;
    if (!client.fetchCatalog(accessToken, vpcId, language, fetched, err, cancel)) {
        return false;
    }
    games_ = std::move(fetched);
    loaded_ = true;
    if (!cachePath_.empty()) {
        saveCache();
    }
    size_t ownedCount = 0, f2pCount = 0;
    for (const auto& g : games_) {
        if (g.owned) ++ownedCount;
        if (g.freeToPlay) ++f2pCount;
    }
    XC_LOGI("gfn catalog: loaded %zu games (%zu owned, %zu f2p)", games_.size(), ownedCount, f2pCount);
    return true;
}

void GfnCatalog::setGames(std::vector<GfnGame> games) {
    games_ = std::move(games);
    loaded_ = true;
}

void GfnCatalog::clear() {
    games_.clear();
    recent_.clear();
    loaded_ = false;
}

bool GfnCatalog::loadCache() {
    if (cachePath_.empty()) return false;
    std::string text;
    if (!fs::readFile(cachePath_, text)) return false;

    auto j = json::parse(text);
    std::string().swap(text);
    if (!j || !j->isObject()) return false;
    if ((*j)["version"].asInt(0) != kGfnCacheVersion) return false;

    if (!tierSetExplicitly_ && j->has("tier")) {
        int rawTier = static_cast<int>((*j)["tier"].asInt(static_cast<int>(provider::GfnTier::Free)));
        if (rawTier >= static_cast<int>(provider::GfnTier::Unknown) &&
            rawTier <= static_cast<int>(provider::GfnTier::Ultimate)) {
            tierPolicy_ = provider::policyForTier(static_cast<provider::GfnTier>(rawTier));
        }
    }
    if (!storeFilterSetExplicitly_ && j->has("storeFilter")) {
        storeFilter_ = canonicalStoreToken((*j)["storeFilter"].str());
    }

    std::vector<GfnGame> loadedGames;
    std::set<std::string> seenCms;
    for (const auto& item : (*j)["games"].items()) {
        if (!item.isObject()) continue;
        GfnGame g = deserializeGame(item);
        if (!g.cmsId.empty() && !g.title.empty() && seenCms.insert(g.cmsId).second) {
            loadedGames.push_back(std::move(g));
        }
    }

    std::vector<std::string> loadedRecent;
    for (const auto& r : (*j)["recent"].items()) {
        std::string pid = canonicalProductId(r.str());
        if (!pid.empty() && std::find(loadedRecent.begin(), loadedRecent.end(), pid) == loadedRecent.end()) {
            loadedRecent.push_back(std::move(pid));
        }
    }

    games_ = std::move(loadedGames);
    recent_ = std::move(loadedRecent);
    loaded_ = true;
    XC_LOGI("gfn catalog: loaded %zu cached games from %s", games_.size(), cachePath_.c_str());
    return true;
}

bool GfnCatalog::saveCache() const {
    if (cachePath_.empty()) return false;

    json::Value root = json::Value::object();
    root.set("version", kGfnCacheVersion);
    root.set("tier", static_cast<int>(tierPolicy_.tier));
    root.set("maxSessionSeconds", tierPolicy_.maxSessionSeconds);
    root.set("storeFilter", storeFilter_);

    json::Value recentArr = json::Value::array();
    for (const auto& r : recent_) recentArr.push(r);
    root.set("recent", std::move(recentArr));

    json::Value gamesArr = json::Value::array();
    for (const auto& g : games_) gamesArr.push(serializeGame(g));
    root.set("games", std::move(gamesArr));

    fs::makeDirsForFile(cachePath_);
    if (!fs::writeFileAtomic(cachePath_, root.dump())) {
        XC_LOGW("gfn catalog: failed to write cache %s", cachePath_.c_str());
        return false;
    }
    return true;
}

const GfnGame* GfnCatalog::findGame(const std::string& productIdOrCmsId, const std::string& titleId) const {
    const std::string targetCms = stripProductIdPrefix(productIdOrCmsId);
    if (!targetCms.empty()) {
        for (const auto& g : games_) {
            if (g.cmsId == targetCms) return &g;
        }
    }
    const std::string lookupAppId = !titleId.empty() ? titleId : targetCms;
    if (!lookupAppId.empty()) {
        for (const auto& g : games_) {
            if (g.appId == lookupAppId) return &g;
            for (const auto& v : g.variants) {
                if (v.appId == lookupAppId) return &g;
            }
        }
    }
    return nullptr;
}

std::vector<ui::GameRow> GfnCatalog::rows() const {
    std::vector<ui::GameRow> out;
    if (games_.empty()) return out;

    auto makeTile = [&](const GfnGame& g) { return toGameTile(g, tierPolicy_, storeFilter_); };

    // 1. Favorites
    if (!favorites_.empty()) {
        ui::GameRow favRow;
        favRow.title = "Favorites";
        favRow.gamePassBadges = false;
        favRow.isGrid = false;
        std::set<std::string> seen;
        for (const auto& favId : favorites_) {
            if (favId.empty()) continue;
            const GfnGame* g = findGame(favId);
            if (!g || !matchesStoreFilter(*g, storeFilter_)) continue;
            if (seen.insert(g->cmsId).second) {
                favRow.tiles.push_back(makeTile(*g));
            }
        }
        if (!favRow.tiles.empty()) out.push_back(std::move(favRow));
    }

    // 2. Recently Played
    if (!recent_.empty()) {
        ui::GameRow recentRow;
        recentRow.title = "Recently Played";
        recentRow.gamePassBadges = false;
        recentRow.isGrid = false;
        std::set<std::string> seen;
        for (const auto& pid : recent_) {
            const GfnGame* g = findGame(pid);
            if (!g || !matchesStoreFilter(*g, storeFilter_)) continue;
            if (seen.insert(g->cmsId).second) {
                recentRow.tiles.push_back(makeTile(*g));
            }
        }
        if (!recentRow.tiles.empty()) out.push_back(std::move(recentRow));
    }

    // Collect store-filtered games
    std::vector<const GfnGame*> filtered;
    filtered.reserve(games_.size());
    for (const auto& g : games_) {
        if (matchesStoreFilter(g, storeFilter_)) filtered.push_back(&g);
    }
    if (filtered.empty()) return out;

    // 3. GeForce NOW • Free to Play
    bool hasF2pShelf = false;
    {
        ui::GameRow f2pRow;
        f2pRow.title = "GeForce NOW • Free to Play";
        f2pRow.gamePassBadges = false;
        f2pRow.isGrid = false;
        std::vector<const GfnGame*> f2pGames;
        for (const auto* g : filtered) {
            if (g->freeToPlay && makeTile(*g).freeToPlay) f2pGames.push_back(g);
        }
        std::sort(f2pGames.begin(), f2pGames.end(), [](const GfnGame* a, const GfnGame* b) {
            return sortKeyOf(*a) < sortKeyOf(*b);
        });
        f2pRow.tiles.reserve(f2pGames.size());
        for (const auto* g : f2pGames) f2pRow.tiles.push_back(makeTile(*g));
        if (!f2pRow.tiles.empty()) {
            hasF2pShelf = true;
            out.push_back(std::move(f2pRow));
        }
    }

    // 4. GeForce NOW • Popular
    {
        ui::GameRow popRow;
        popRow.title = "GeForce NOW • Popular";
        popRow.gamePassBadges = false;
        popRow.isGrid = false;
        const size_t limit = std::min(filtered.size(), kMaxPopularRowItems);
        popRow.tiles.reserve(limit);
        for (size_t i = 0; i < limit; ++i) {
            popRow.tiles.push_back(makeTile(*filtered[i]));
        }
        if (!popRow.tiles.empty()) out.push_back(std::move(popRow));
    }

    // 5. Genre rows
    std::map<std::string, std::vector<const GfnGame*>> byGenre;
    for (const auto* g : filtered) {
        for (const auto& genre : g->genres) {
            if (genre.empty()) continue;
            if (hasF2pShelf && toUpperAscii(genre) == "FREE_TO_PLAY") continue;
            byGenre[genre].push_back(g);
        }
    }
    std::vector<std::pair<std::string, std::vector<const GfnGame*>>> genreList;
    genreList.reserve(byGenre.size());
    for (auto& [genre, list] : byGenre) {
        genreList.emplace_back(genre, std::move(list));
    }
    std::sort(genreList.begin(), genreList.end(), [](const auto& a, const auto& b) {
        if (a.second.size() != b.second.size()) return a.second.size() > b.second.size();
        return a.first < b.first;
    });
    if (genreList.size() > kMaxGenreRows) genreList.resize(kMaxGenreRows);
    for (auto& [genre, list] : genreList) {
        std::sort(list.begin(), list.end(), [&](const GfnGame* a, const GfnGame* b) {
            const bool pa = a->freeToPlay || a->owned;
            const bool pb = b->freeToPlay || b->owned;
            if (pa != pb) return pa > pb;
            return sortKeyOf(*a) < sortKeyOf(*b);
        });
        ui::GameRow row;
        row.title = genre;
        row.gamePassBadges = false;
        row.isGrid = false;
        row.tiles.reserve(list.size());
        for (const auto* g : list) row.tiles.push_back(makeTile(*g));
        if (!row.tiles.empty()) out.push_back(std::move(row));
    }

    return out;
}

std::vector<ui::GameTile> GfnCatalog::owned() const {
    struct Entry {
        const GfnGame* game;
        ui::GameTile tile;
    };
    std::vector<Entry> entries;
    for (const auto& g : games_) {
        if (!matchesStoreFilter(g, storeFilter_)) continue;
        ui::GameTile t = toGameTile(g, tierPolicy_, storeFilter_);
        const GfnVariant* v = selectVariant(g, storeFilter_);
        const bool isOwned = ownsVariant(g, v);
        if (!isOwned) continue;
        entries.push_back({&g, std::move(t)});
    }

    auto rankRecent = [&](const ui::GameTile& t) -> size_t {
        auto it = std::find(recent_.begin(), recent_.end(), t.productId);
        if (it != recent_.end()) return static_cast<size_t>(it - recent_.begin());
        if (!t.titleId.empty()) {
            auto itT = std::find(recent_.begin(), recent_.end(), t.titleId);
            if (itT != recent_.end()) return static_cast<size_t>(itT - recent_.begin());
        }
        return static_cast<size_t>(1000000000);
    };
    auto lookupPlaytime = [&](const ui::GameTile& t) -> uint64_t {
        if (playtime_.empty()) return 0;
        if (auto it = playtime_.find(t.productId); it != playtime_.end() && it->second > 0) return it->second;
        if (!t.titleId.empty()) {
            if (auto it = playtime_.find(t.titleId); it != playtime_.end() && it->second > 0) return it->second;
        }
        return 0;
    };

    std::stable_sort(entries.begin(), entries.end(), [&](const Entry& a, const Entry& b) {
        const size_t ra = rankRecent(a.tile);
        const size_t rb = rankRecent(b.tile);
        if (ra != rb) return ra < rb;
        if (ra >= 1000000000 && rb >= 1000000000) {
            const uint64_t pa = lookupPlaytime(a.tile);
            const uint64_t pb = lookupPlaytime(b.tile);
            if (pa != pb) return pa > pb;
        }
        return sortKeyOf(*a.game) < sortKeyOf(*b.game);
    });

    std::vector<ui::GameTile> out;
    out.reserve(entries.size());
    for (auto& e : entries) out.push_back(std::move(e.tile));
    return out;
}

std::vector<ui::GameTile> GfnCatalog::purchasable() const {
    std::vector<ui::GameTile> out;
    for (const auto& g : games_) {
        if (!matchesStoreFilter(g, storeFilter_)) continue;
        ui::GameTile t = toGameTile(g, tierPolicy_, storeFilter_);
        if (t.purchasable) {
            out.push_back(std::move(t));
        }
    }
    return out;
}

std::vector<ui::GameTile> GfnCatalog::searchPool() const {
    std::vector<ui::GameTile> out;
    std::set<std::string> seen;
    for (const auto& g : games_) {
        if (!matchesStoreFilter(g, storeFilter_)) continue;
        if (!seen.insert(g.cmsId).second) continue;
        out.push_back(toGameTile(g, tierPolicy_, storeFilter_));
    }
    return out;
}

ui::GameTile GfnCatalog::tile(const std::string& productId, const std::string& titleId) const {
    if (const GfnGame* g = findGame(productId, titleId)) {
        return toGameTile(*g, tierPolicy_, storeFilter_);
    }
    ui::GameTile t;
    t.provider = provider::ProviderKind::GeForceNow;
    t.productId = productId.empty() ? std::string() : canonicalProductId(productId);
    t.providerGameId = stripProductIdPrefix(productId);
    t.titleId = titleId;
    t.playable = false;
    t.purchasable = false;
    t.sessionLimitSeconds = tierPolicy_.maxSessionSeconds;
    return t;
}

void GfnCatalog::recordRecent(const std::string& productIdOrTitleId) {
    if (productIdOrTitleId.empty()) return;
    std::string pid;
    if (const GfnGame* g = findGame(productIdOrTitleId, productIdOrTitleId)) {
        pid = canonicalProductId(g->cmsId);
    } else {
        pid = canonicalProductId(productIdOrTitleId);
    }
    if (pid.empty()) return;

    auto it = std::find(recent_.begin(), recent_.end(), pid);
    if (it != recent_.end()) recent_.erase(it);
    recent_.insert(recent_.begin(), std::move(pid));
    if (recent_.size() > kMaxRecentEntries) recent_.resize(kMaxRecentEntries);
    if (!cachePath_.empty()) {
        saveCache();
    }
}

namespace {

std::string stripTrademarkSymbols(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size();) {
        unsigned char c = static_cast<unsigned char>(raw[i]);
        // UTF-8 ® (C2 AE), © (C2 A9)
        if (c == 0xC2 && i + 1 < raw.size() &&
            (static_cast<unsigned char>(raw[i + 1]) == 0xAE || static_cast<unsigned char>(raw[i + 1]) == 0xA9)) {
            i += 2;
            continue;
        }
        // UTF-8 ™ (E2 84 A2)
        if (c == 0xE2 && i + 2 < raw.size() &&
            static_cast<unsigned char>(raw[i + 1]) == 0x84 &&
            static_cast<unsigned char>(raw[i + 2]) == 0xA2) {
            i += 3;
            continue;
        }
        out.push_back(static_cast<char>(c));
        ++i;
    }
    return out;
}

std::string normalizeTitleForMatch(std::string_view raw) {
    static const char kLatin1[] = "aaaaaaaceeeeiiiidnooooo ouuuuytsaaaaaaaceeeeiiiidnooooo ouuuuyty";
    const std::string clean = stripTrademarkSymbols(raw);
    std::string out;
    out.reserve(clean.size());
    bool lastSpace = true;
    for (size_t i = 0; i < clean.size();) {
        unsigned char c = static_cast<unsigned char>(clean[i]);
        uint32_t cp = ' ';
        size_t n = 1;
        if (c < 0x80) {
            cp = c;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < clean.size()) {
            cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(clean[i + 1]) & 0x3Fu);
            n = 2;
        } else if ((c & 0xF0) == 0xE0) {
            n = 3;
        } else if ((c & 0xF8) == 0xF0) {
            n = 4;
        }
        i += n;
        char ch = ' ';
        if (cp < 0x80 && std::isalnum(static_cast<int>(cp))) {
            ch = static_cast<char>(std::tolower(static_cast<int>(cp)));
        } else if (cp >= 0xC0 && cp <= 0xFF) {
            ch = kLatin1[cp - 0xC0];
        }
        if (ch == ' ') {
            if (!lastSpace) {
                out.push_back(' ');
                lastSpace = true;
            }
        } else {
            out.push_back(ch);
            lastSpace = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool containsWord(const std::string& hay, std::string_view word) {
    if (word.empty() || hay.size() < word.size()) return false;
    size_t pos = 0;
    while ((pos = hay.find(word, pos)) != std::string::npos) {
        const bool leftOk = (pos == 0 || hay[pos - 1] == ' ');
        const bool rightOk = (pos + word.size() == hay.size() || hay[pos + word.size()] == ' ');
        if (leftOk && rightOk) return true;
        pos += word.size();
    }
    return false;
}

int scoreTitleMatch(const std::string& queryNorm, const std::string& candNorm) {
    if (queryNorm.empty() || candNorm.empty()) return 0;
    if (queryNorm == candNorm) return 100;

    static constexpr const char* kAddonWords[] = {
        "soundtrack", "ost", "artbook", "dlc", "season pass", "upgrade",
        "expansion", "pack", "demo", "redkit", "modkit", "beta", "pts", "test server"
    };
    for (const char* w : kAddonWords) {
        if (containsWord(candNorm, w) && !containsWord(queryNorm, w)) return 0;
    }

    // Allow exact prefix match when store appends edition suffix (e.g. "Game: Definitive Edition")
    if (candNorm.size() > queryNorm.size() &&
        candNorm.compare(0, queryNorm.size(), queryNorm) == 0 &&
        candNorm[queryNorm.size()] == ' ') {
        return 80;
    }
    if (queryNorm.size() > candNorm.size() &&
        queryNorm.compare(0, candNorm.size(), candNorm) == 0 &&
        queryNorm[candNorm.size()] == ' ') {
        return 75;
    }
    return 0;
}

std::string gogCurrencyForMarket(const std::string& cc) {
    if (cc == "BR") return "BRL";
    if (cc == "GB" || cc == "UK") return "GBP";
    if (cc == "CA") return "CAD";
    if (cc == "PL") return "PLN";
    if (cc == "JP") return "JPY";
    if (cc == "KR") return "KRW";
    if (cc == "AU") return "AUD";
    if (cc == "DE" || cc == "FR" || cc == "ES" || cc == "IT" || cc == "PT" || cc == "NL" || cc == "BE") return "EUR";
    return "USD";
}

}  // namespace

std::string buildGfnStorePurchaseUrl(const std::string& title, const std::string& storePlatform,
                                     const std::string& storeCountry) {
    const std::string cleanTitle = stripTrademarkSymbols(title);
    const std::string q = net::urlEncode(cleanTitle);
    const std::string tok = canonicalStoreToken(storePlatform);
    if (tok == "steam") return "https://store.steampowered.com/search/?term=" + q;
    if (tok == "epic") return "https://store.epicgames.com/browse?q=" + q;
    if (tok == "gog") return "https://www.gog.com/en/games?query=" + q;
    if (tok == "ubisoft") return "https://store.ubisoft.com/search?q=" + q;
    if (tok == "ea") return "https://www.ea.com/games/library?search=" + q;
    if (tok == "battlenet") return "https://shop.battle.net/search?q=" + q;
    if (tok == "xbox") {
        std::string loc = "en-US";
        const std::string cc = toLowerAscii(storeCountry);
        if (cc == "br") loc = "pt-BR";
        else if (cc == "es" || cc == "mx") loc = "es-ES";
        else if (cc == "fr") loc = "fr-FR";
        else if (cc == "de") loc = "de-DE";
        else if (cc == "it") loc = "it-IT";
        else if (cc == "jp") loc = "ja-JP";
        else if (cc == "kr") loc = "ko-KR";
        return "https://www.xbox.com/" + loc + "/search?q=" + q;
    }
    return "https://store.steampowered.com/search/?term=" + q;
}

bool fetchGfnPrice(const std::string& title, const std::string& storePlatform,
                   const std::string& market, GfnPriceResult& out, bool& found, std::string& err,
                   const std::string& storeUrl) {
    out = GfnPriceResult{};
    found = false;
    err.clear();
    const std::string cleanTitle = stripTrademarkSymbols(title);
    const std::string queryNorm = normalizeTitleForMatch(cleanTitle);
    if (queryNorm.empty() && storeUrl.empty()) return true;

    std::string cc = toUpperAscii(market);
    if (cc.size() != 2) cc = "US";
    const std::string tok = canonicalStoreToken(storePlatform);

    auto trySteamAppId = [&]() -> bool {
        if (tok != "steam" && !tok.empty()) return true;
        const std::string marker = "store.steampowered.com/app/";
        const size_t pos = storeUrl.find(marker);
        if (pos == std::string::npos) return true;
        size_t i = pos + marker.size();
        std::string appId;
        while (i < storeUrl.size() && std::isdigit(static_cast<unsigned char>(storeUrl[i]))) {
            appId.push_back(storeUrl[i++]);
        }
        if (appId.empty()) return true;
        net::Request req;
        req.method = "GET";
        req.url = "https://store.steampowered.com/api/appdetails?appids=" + appId +
                  "&cc=" + cc + "&filters=price_overview";
        req.headers = {{"Accept", "application/json"}, {"User-Agent", "PSBox/2.0"}};
        req.timeoutMs = 6000;
        const net::Response resp = net::perform(req);
        if (!resp.ok()) return true;
        auto j = json::parse(resp.body);
        if (!j || !(*j)[appId]["success"].asBool(false)) return true;
        const auto& po = (*j)[appId]["data"]["price_overview"];
        if (!po.isObject()) return true;
        const double finalCents = po["final"].asNumber(0.0);
        const double initCents = po["initial"].asNumber(finalCents);
        const std::string cur = po["currency"].str();
        if (cur.empty() || finalCents <= 0.0) return true;
        out.list = finalCents / 100.0;
        out.msrp = std::max(initCents, finalCents) / 100.0;
        out.currency = cur;
        out.storeUrl = "https://store.steampowered.com/app/" + appId + "/";
        found = true;
        return true;
    };

    auto tryGog = [&]() -> bool {
        net::Request req;
        req.method = "GET";
        req.url = "https://catalog.gog.com/v1/catalog?query=like:" + net::urlEncode(cleanTitle) +
                  "&countryCode=" + cc + "&currencyCode=" + gogCurrencyForMarket(cc) + "&limit=5";
        req.headers = {{"Accept", "application/json"}, {"User-Agent", "PSBox/2.0"}};
        req.timeoutMs = 6000;
        const net::Response resp = net::perform(req);
        if (!resp.ok()) {
            err = "gog price: " + describeHttpError(resp);
            return false;
        }
        auto j = json::parse(resp.body);
        if (!j || !(*j)["products"].isArray()) return true;
        int bestScore = 0;
        for (const auto& prod : (*j)["products"].items()) {
            const int sc = scoreTitleMatch(queryNorm, normalizeTitleForMatch(prod["title"].str()));
            if (sc <= bestScore) continue;
            const auto& priceObj = prod["price"];
            if (!priceObj.isObject()) continue;
            const auto& fm = priceObj["finalMoney"];
            const auto& bm = priceObj["baseMoney"];
            std::string fStr = fm["amount"].str();
            std::string bStr = bm["amount"].str();
            std::string cur = fm["currency"].str(gogCurrencyForMarket(cc));
            if (fStr.empty()) continue;
            double list = std::strtod(fStr.c_str(), nullptr);
            double msrp = bStr.empty() ? list : std::strtod(bStr.c_str(), nullptr);
            if (list <= 0.005 && msrp <= 0.005) continue;
            bestScore = sc;
            out.list = list;
            out.msrp = std::max(msrp, list);
            out.currency = cur;
            std::string slug = prod["slug"].str();
            if (!slug.empty()) out.storeUrl = "https://www.gog.com/en/game/" + slug;
            found = true;
        }
        return true;
    };

    auto trySteam = [&]() -> bool {
        net::Request req;
        req.method = "GET";
        req.url = "https://store.steampowered.com/api/storesearch/?term=" + net::urlEncode(cleanTitle) +
                  "&l=english&cc=" + cc;
        req.headers = {{"Accept", "application/json"}, {"User-Agent", "PSBox/2.0"}};
        req.timeoutMs = 6000;
        const net::Response resp = net::perform(req);
        if (!resp.ok()) {
            err = "steam price: " + describeHttpError(resp);
            return false;
        }
        auto j = json::parse(resp.body);
        if (!j || !(*j)["items"].isArray()) return true;
        int bestScore = 0;
        for (const auto& item : (*j)["items"].items()) {
            const int sc = scoreTitleMatch(queryNorm, normalizeTitleForMatch(item["name"].str()));
            if (sc <= bestScore) continue;
            const auto& priceObj = item["price"];
            if (!priceObj.isObject()) continue;
            const double finalCents = priceObj["final"].asNumber(0.0);
            const double initCents = priceObj["initial"].asNumber(finalCents);
            const std::string cur = priceObj["currency"].str();
            if (cur.empty() || finalCents <= 0.0) continue;
            bestScore = sc;
            out.list = finalCents / 100.0;
            out.msrp = std::max(initCents, finalCents) / 100.0;
            out.currency = cur;
            const std::string appId = jsonIdString(item["id"]);
            if (!appId.empty() && (tok == "steam" || tok.empty())) {
                out.storeUrl = "https://store.steampowered.com/app/" + appId + "/";
            }
            found = true;
        }
        return true;
    };

    if (tok == "gog") {
        bool ok = tryGog();
        if (found) return true;
        if (!ok) return false;
    }
    trySteamAppId();
    if (found) return true;
    return trySteam();
}

}  // namespace xc::gfn
