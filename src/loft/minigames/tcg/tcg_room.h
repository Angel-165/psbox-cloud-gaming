// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include "loft/minigames/tcg/tcg_engine.h"
#include "util/json.h"

#include <algorithm>
#include <array>

namespace xc::loft::tcg {

// Mirrors UnoRoom: the host runs the single authoritative TcgEngine and projects
// a strict Fog-of-War view for each connected Loft peer.
//   - Versus Local: viewer 0 sees ONLY player 0's hand & face-down traps;
//                   viewer 1 sees ONLY player 1's hand & face-down traps;
//                   viewer -1 (Spectator, UNLIMITED!) sees NEITHER hand nor face-down traps.
//   - Solo vs AI:   spectator (viewer -1, up to 9 watching) sees NEITHER hand nor face-down traps.
struct TcgRoom {
    static json::Value packDeck(const TcgDeck& deck) {
        auto out = json::Value::object();
        out.set("name", deck.name);
        auto cards = json::Value::array();
        for (const auto& ck : deck.cards) {
            auto row = json::Value::array();
            row.push(ck.cardId);
            if (ck.foil || ck.fullArt) {
                row.push(ck.foil);
                row.push(ck.fullArt);
            }
            cards.push(std::move(row));
        }
        out.set("cards", std::move(cards));
        return out;
    }

    static bool unpackDeck(const json::Value& v, TcgDeck& out) {
        if (!v.isObject() || !v["cards"].isArray()) return false;
        out = TcgDeck{};
        out.name = v["name"].str("Deck");
        for (const auto& item : v["cards"].items()) {
            if (!item.isArray() || item.items().empty() || !item.items()[0].isString()) continue;
            TcgCardVariantKey ck;
            ck.cardId = item.items()[0].str();
            if (item.items().size() > 1) ck.foil = item.items()[1].asBool();
            if (item.items().size() > 2) ck.fullArt = item.items()[2].asBool();
            if (!ck.cardId.empty() && ck.cardId.size() <= 64) out.cards.push_back(std::move(ck));
            if (out.cards.size() >= 60) break;
        }
        return !out.cards.empty();
    }

    static json::Value packCard(const TcgCardInstance& c, bool reveal) {
        auto o = json::Value::object();
        o.set("i", static_cast<int64_t>(c.instanceId));
        if (reveal) {
            o.set("c", c.cardId);
            if (c.foil) o.set("f", true);
            if (c.fullArt) o.set("a", true);
        } else {
            o.set("c", kHiddenCardId);
        }
        return o;
    }

    static bool unpackCard(const json::Value& v, TcgCardInstance& out) {
        if (!v.isObject() || !v["c"].isString()) return false;
        out.instanceId = static_cast<uint32_t>(std::max<int64_t>(0, v["i"].asInt(0)));
        out.cardId = v["c"].str();
        out.foil = v["f"].asBool();
        out.fullArt = v["a"].asBool();
        return !out.cardId.empty() && out.cardId.size() <= 64;
    }

    static json::Value packCreature(const TcgFieldCreature& cr) {
        auto o = json::Value::object();
        o.set("card", packCard(cr.card, true));
        o.set("hp", cr.currentHp);
        o.set("mhp", cr.maxHp);
        o.set("atk", cr.baseAtk);
        o.set("tab", cr.tempAtkBonus);
        o.set("frz", cr.frozenTurns);
        o.set("as", cr.attackedThisTurn);
        o.set("ab", cr.usedAbilityThisTurn);
        o.set("st", cr.summonedThisTurn);
        o.set("sh", cr.shieldThisTurn);
        if (!cr.equipments.empty()) {
            auto eq = json::Value::array();
            for (const auto& item : cr.equipments) eq.push(packCard(item, true));
            o.set("eq", std::move(eq));
        }
        auto en = json::Value::array();
        for (const auto& e : cr.attachedEnergies) en.push(packCard(e, true));
        if (!en.items().empty()) o.set("en", std::move(en));
        return o;
    }

    static bool canRevealPrivate(int viewerSeat, int ownerSeat, TcgLocalMode /*mode*/) {
        if (viewerSeat < 0) return false; // Spectators NEVER see private hands or face-down traps!
        return viewerSeat == ownerSeat;
    }

    static json::Value project(const TcgEngine& eng, int64_t revision, int viewerSeat) {
        if (!eng.active_ || eng.projected_) return {};
        if (viewerSeat < -1 || viewerSeat > 1) viewerSeat = -1;
        auto v = json::Value::object();
        v.set("rev", revision);
        v.set("viewer", viewerSeat);
        v.set("mode", static_cast<int>(eng.localMode_));
        v.set("pvp", eng.pvpMode_);
        v.set("ap", eng.activePlayer_);
        v.set("tn", eng.turnNumber_);
        v.set("st", static_cast<int>(eng.stage_));
        v.set("stg", eng.stagedTurns_);
        v.set("go", eng.gameOver_);
        v.set("win", eng.winner_);
        v.set("m0", eng.mulliganUsed_[0]);
        v.set("m1", eng.mulliganUsed_[1]);

        auto players = json::Value::array();
        for (int s = 0; s < 2; ++s) {
            const auto& p = eng.players_[static_cast<size_t>(s)];
            const bool reveal = canRevealPrivate(viewerSeat, s, eng.localMode_);
            auto po = json::Value::object();
            po.set("name", p.name);
            po.set("hp", p.hp);
            po.set("mhp", p.maxHp);
            po.set("dn", static_cast<int>(p.deck.size()));
            po.set("gn", static_cast<int>(p.graveyard.size()));

            auto hand = json::Value::array();
            for (const auto& c : p.hand) hand.push(packCard(c, reveal));
            po.set("h", std::move(hand));

            auto traps = json::Value::array();
            for (const auto& t : p.traps) {
                if (t.has_value()) traps.push(packCard(*t, reveal));
                else traps.push(json::Value());
            }
            po.set("tr", std::move(traps));

            auto creatures = json::Value::array();
            for (const auto& cr : p.creatures) {
                if (cr.has_value()) creatures.push(packCreature(*cr));
                else creatures.push(json::Value());
            }
            po.set("cr", std::move(creatures));

            auto freeEn = json::Value::array();
            for (const auto& e : p.freeEnergies) {
                auto feo = json::Value::object();
                feo.set("c", packCard(e.card, true));
                feo.set("el", static_cast<int>(e.element));
                if (e.spent) feo.set("sp", true);
                freeEn.push(std::move(feo));
            }
            if (!freeEn.items().empty()) po.set("fe", std::move(freeEn));

            if (p.fieldCard.has_value()) po.set("fc", packCard(*p.fieldCard, true));
            if (!p.graveyard.empty()) po.set("gt", packCard(p.graveyard.back(), true));
            players.push(std::move(po));
        }
        v.set("p", std::move(players));

        if (eng.trapPrompt_.active) {
            auto tp = json::Value::object();
            tp.set("own", eng.trapPrompt_.trapOwner);
            tp.set("trg", static_cast<int>(eng.trapPrompt_.trigger));
            tp.set("sum", eng.trapPrompt_.eventSummary);
            if (eng.trapPrompt_.trapOwner == viewerSeat) {
                auto slots = json::Value::array();
                for (int sl : eng.trapPrompt_.eligibleTrapSlots) slots.push(sl);
                tp.set("sl", std::move(slots));
            }
            v.set("tp", std::move(tp));
        }
        return v;
    }

    static bool receive(TcgEngine& eng, const TcgCatalog& catalog, const json::Value& v) {
        if (!v.isObject() || !catalog.isLoaded()) return false;
        const int64_t rev = v["rev"].asInt(-1);
        const int viewer = static_cast<int>(v["viewer"].asInt(-2));
        const int modeInt = static_cast<int>(v["mode"].asInt(0));
        const auto& ps = v["p"].items();
        if (rev < 0 || viewer < -1 || viewer > 1 || modeInt < 0 || modeInt > 1 || ps.size() != 2) return false;

        std::array<TcgPlayerState, 2> nextPlayers{};
        for (int s = 0; s < 2; ++s) {
            const auto& po = ps[static_cast<size_t>(s)];
            if (!po.isObject()) return false;
            auto& dst = nextPlayers[static_cast<size_t>(s)];
            dst.name = po["name"].str();
            dst.hp = static_cast<int>(po["hp"].asInt(0));
            dst.maxHp = std::max(1, static_cast<int>(po["mhp"].asInt(4000)));
            const int dn = std::clamp(static_cast<int>(po["dn"].asInt(0)), 0, 80);
            dst.deck.resize(static_cast<size_t>(dn), TcgCardInstance{0, kHiddenCardId, false, false});
            const int gn = std::clamp(static_cast<int>(po["gn"].asInt(0)), 0, 80);
            if (gn > 0) {
                dst.graveyard.resize(static_cast<size_t>(gn), TcgCardInstance{0, kHiddenCardId, false, false});
                if (po["gt"].isObject()) unpackCard(po["gt"], dst.graveyard.back());
            }
            for (const auto& hc : po["h"].items()) {
                TcgCardInstance c;
                if (!unpackCard(hc, c)) return false;
                dst.hand.push_back(std::move(c));
            }
            const auto& trs = po["tr"].items();
            for (size_t i = 0; i < trs.size() && i < 3; ++i) {
                if (trs[i].isObject()) {
                    TcgCardInstance c;
                    if (!unpackCard(trs[i], c)) return false;
                    dst.traps[i] = std::move(c);
                }
            }
            const auto& crs = po["cr"].items();
            for (size_t i = 0; i < crs.size() && i < 4; ++i) {
                if (!crs[i].isObject()) continue;
                const auto& co = crs[i];
                TcgFieldCreature cr;
                if (!unpackCard(co["card"], cr.card)) return false;
                cr.currentHp = static_cast<int>(co["hp"].asInt(0));
                cr.maxHp = static_cast<int>(co["mhp"].asInt(0));
                cr.baseAtk = static_cast<int>(co["atk"].asInt(0));
                cr.tempAtkBonus = static_cast<int>(co["tab"].asInt(0));
                cr.frozenTurns = static_cast<int>(co["frz"].asInt(0));
                cr.attackedThisTurn = co["as"].asBool();
                cr.usedAbilityThisTurn = co["ab"].asBool();
                cr.summonedThisTurn = co["st"].asBool();
                cr.shieldThisTurn = co["sh"].asBool();
                for (const auto& eqv : co["eq"].items()) {
                    TcgCardInstance eq;
                    if (unpackCard(eqv, eq)) cr.equipments.push_back(std::move(eq));
                }
                for (const auto& ec : co["en"].items()) {
                    TcgCardInstance e;
                    if (unpackCard(ec, e)) cr.attachedEnergies.push_back(std::move(e));
                }
                dst.creatures[i] = std::move(cr);
            }
            for (const auto& ec : po["fe"].items()) {
                TcgFreeEnergy fe;
                if (ec.isObject() && unpackCard(ec["c"], fe.card)) {
                    fe.element = static_cast<TcgElement>(std::clamp(static_cast<int>(ec["el"].asInt(0)), 0, 5));
                    fe.spent = ec["sp"].asBool();
                    dst.freeEnergies.push_back(std::move(fe));
                }
            }
            if (po["fc"].isObject()) {
                TcgCardInstance fc;
                if (unpackCard(po["fc"], fc)) dst.fieldCard = std::move(fc);
            }
        }

        eng.catalog_ = &catalog;
        eng.bal_ = catalog.balance();
        eng.players_ = std::move(nextPlayers);
        eng.active_ = true;
        eng.projected_ = true;
        eng.localMode_ = static_cast<TcgLocalMode>(modeInt);
        eng.pvpMode_ = v["pvp"].asBool();
        eng.activePlayer_ = std::clamp(static_cast<int>(v["ap"].asInt(0)), 0, 1);
        eng.turnNumber_ = std::max(1, static_cast<int>(v["tn"].asInt(1)));
        eng.stage_ = static_cast<TurnStage>(std::clamp(static_cast<int>(v["st"].asInt(0)), 0, 2));
        eng.stagedTurns_ = v["stg"].asBool();
        eng.gameOver_ = v["go"].asBool();
        eng.winner_ = static_cast<int>(v["win"].asInt(-1));
        eng.mulliganUsed_ = {v["m0"].asBool(false), v["m1"].asBool(false)};
        eng.trapPrompt_ = TcgPendingTrapPrompt{};
        if (v["tp"].isObject()) {
            const auto& tp = v["tp"];
            eng.trapPrompt_.active = true;
            eng.trapPrompt_.trapOwner = std::clamp(static_cast<int>(tp["own"].asInt(0)), 0, 1);
            eng.trapPrompt_.trigger = static_cast<TcgTrapTrigger>(tp["trg"].asInt(0));
            eng.trapPrompt_.eventSummary = tp["sum"].str();
            for (const auto& sl : tp["sl"].items()) {
                eng.trapPrompt_.eligibleTrapSlots.push_back(static_cast<int>(sl.asInt(0)));
            }
        }
        return true;
    }
};

} // namespace xc::loft::tcg
