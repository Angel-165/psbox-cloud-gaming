// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include "loft/minigames/kart/kart_engine.h"
#include "util/json.h"

#include <algorithm>
#include <cmath>

namespace xc::loft::kart {

// Mirrors UnoRoom: the host runs the single authoritative KartEngine and sends
// compact race snapshots over the Loft P2P data channel to up to 7 remote human
// racers and an unlimited number of spectators (up to all 9 guests in a 10-peer Loft).
struct KartRoom {
    static int q10(float v) {
        return static_cast<int>(std::lround(std::clamp(v, -32000.0f, 32000.0f) * 10.0f));
    }
    static float u10(const json::Value& v) {
        return static_cast<float>(v.asNumber()) * 0.1f;
    }
    static int q100(float v) {
        return static_cast<int>(std::lround(std::clamp(v, -320.0f, 320.0f) * 100.0f));
    }
    static float u100(const json::Value& v) {
        return static_cast<float>(v.asNumber()) * 0.01f;
    }

    static json::Value project(const KartEngine& eng, int64_t revision, int viewerSeat) {
        if (eng.projected_) return {};
        if (viewerSeat < -1 || viewerSeat >= kMaxRacers) viewerSeat = -1;
        auto v = json::Value::object();
        v.set("rev", revision);
        v.set("viewer", viewerSeat);
        v.set("phase", static_cast<int>(eng.phase_));
        v.set("track", static_cast<int>(eng.track_.id));
        v.set("diff", static_cast<int>(eng.difficulty_));
        v.set("laps", eng.totalLaps_);
        v.set("el", q10(eng.raceElapsedSec_));
        v.set("cd", q10(eng.countdownTimer_));
        if (!eng.statusBanner_.empty()) v.set("ban", eng.statusBanner_);

        uint32_t boxMask = 0;
        for (size_t i = 0; i < eng.itemBoxes_.size() && i < 32; ++i) {
            if (eng.itemBoxes_[i].active) boxMask |= (1u << i);
        }
        v.set("bx", static_cast<int64_t>(boxMask));

        auto karts = json::Value::array();
        for (const auto& k : eng.karts_) {
            auto row = json::Value::array();
            row.push(q10(k.x));                                  // 0
            row.push(q10(k.y));                                  // 1
            row.push(q100(k.heading));                           // 2
            row.push(q10(k.speed));                              // 3
            row.push(k.place);                                   // 4
            row.push(k.completedLaps);                           // 5
            row.push(static_cast<int>(k.heldItem));              // 6
            row.push(k.humanPlayerIndex);                        // 7
            const int flags = (k.drifting ? 1 : 0)
                            | (k.boostTimer > 0.0f ? 2 : 0)
                            | (k.nitroTimer > 0.0f ? 4 : 0)
                            | (k.shieldActive ? 8 : 0)
                            | (k.spinTimer > 0.0f ? 16 : 0)
                            | (k.finished ? 32 : 0)
                            | (k.offRoad ? 64 : 0)
                            | (k.wrongWay ? 128 : 0);
            row.push(flags);                                     // 8
            row.push(q100(k.driftYawVisual));                    // 9
            row.push(q10(k.hopOffset));                          // 10
            row.push(k.lastRacePoints);                          // 11
            row.push(k.name);                                    // 12
            karts.push(std::move(row));
        }
        v.set("k", std::move(karts));

        auto bananas = json::Value::array();
        for (size_t i = 0; i < eng.bananas_.size() && i < 16; ++i) {
            auto b = json::Value::array();
            b.push(q10(eng.bananas_[i].x));
            b.push(q10(eng.bananas_[i].y));
            bananas.push(std::move(b));
        }
        if (!bananas.items().empty()) v.set("bn", std::move(bananas));

        auto shells = json::Value::array();
        for (size_t i = 0; i < eng.shells_.size() && i < 12; ++i) {
            auto s = json::Value::array();
            s.push(q10(eng.shells_[i].x));
            s.push(q10(eng.shells_[i].y));
            shells.push(std::move(s));
        }
        if (!shells.items().empty()) v.set("sh", std::move(shells));
        return v;
    }

    static bool receive(KartEngine& eng, const json::Value& v) {
        if (!v.isObject()) return false;
        const int64_t rev = v["rev"].asInt(-1);
        const int phaseInt = static_cast<int>(v["phase"].asInt(-1));
        const int trackInt = static_cast<int>(v["track"].asInt(-1));
        const int diffInt = static_cast<int>(v["diff"].asInt(1));
        const int laps = static_cast<int>(v["laps"].asInt(3));
        const auto& krows = v["k"].items();
        if (rev < 0 || phaseInt < 0 || phaseInt > 3 || trackInt < 0 || trackInt >= kCupTrackCount ||
            krows.size() < 2 || krows.size() > kMaxRacers) {
            return false;
        }
        const auto trackId = static_cast<TrackId>(trackInt);
        const auto diff = static_cast<KartDifficulty>(std::clamp(diffInt, 0, 2));
        if (!eng.projected_ || eng.track_.id != trackId || eng.karts_.size() != krows.size()) {
            KartRaceConfig cfg;
            cfg.trackId = trackId;
            cfg.difficulty = diff;
            cfg.totalLaps = std::clamp(laps, 1, 5);
            cfg.numRacers = static_cast<int>(krows.size());
            cfg.isRoomVersus = true;
            cfg.countdownSeconds = 0.0f;
            eng.startNewRace(cfg);
            eng.projected_ = true;
        }
        eng.isRoomVersus_ = true;
        eng.phase_ = static_cast<RacePhase>(phaseInt);
        eng.difficulty_ = diff;
        eng.totalLaps_ = std::clamp(laps, 1, 5);
        eng.raceElapsedSec_ = u10(v["el"]);
        eng.countdownTimer_ = std::max(0.0f, u10(v["cd"]));
        if (v.has("ban")) eng.statusBanner_ = v["ban"].str();

        const uint32_t boxMask = static_cast<uint32_t>(v["bx"].asInt(0));
        for (size_t i = 0; i < eng.itemBoxes_.size() && i < 32; ++i) {
            eng.itemBoxes_[i].active = ((boxMask >> i) & 1u) != 0;
        }

        for (size_t i = 0; i < krows.size(); ++i) {
            const auto& row = krows[i].items();
            if (row.size() < 12) return false;
            auto& k = eng.karts_[i];
            k.x = u10(row[0]);
            k.y = u10(row[1]);
            k.heading = u100(row[2]);
            k.speed = u10(row[3]);
            k.place = std::clamp(static_cast<int>(row[4].asInt(static_cast<int>(i) + 1)), 1, kMaxRacers);
            k.completedLaps = static_cast<int>(row[5].asInt(0));
            k.heldItem = static_cast<KartItem>(std::clamp(static_cast<int>(row[6].asInt(0)), 0, 4));
            k.humanPlayerIndex = static_cast<int>(row[7].asInt(-1));
            k.isPlayer = (k.humanPlayerIndex >= 0);
            const int flags = static_cast<int>(row[8].asInt(0));
            k.drifting = (flags & 1) != 0;
            k.boostTimer = (flags & 2) != 0 ? 0.25f : 0.0f;
            k.nitroTimer = (flags & 4) != 0 ? 0.25f : 0.0f;
            k.shieldActive = (flags & 8) != 0;
            k.spinTimer = (flags & 16) != 0 ? 0.25f : 0.0f;
            k.finished = (flags & 32) != 0;
            k.offRoad = (flags & 64) != 0;
            k.wrongWay = (flags & 128) != 0;
            k.driftYawVisual = u100(row[9]);
            k.hopOffset = u10(row[10]);
            k.lastRacePoints = static_cast<int>(row[11].asInt(0));
            if (row.size() >= 13 && row[12].isString() && !row[12].str().empty()) {
                k.name = row[12].str();
            }
        }

        eng.bananas_.clear();
        for (const auto& b : v["bn"].items()) {
            if (b.items().size() < 2) continue;
            HazardBanana hb;
            hb.x = u10(b.items()[0]);
            hb.y = u10(b.items()[1]);
            eng.bananas_.push_back(hb);
        }
        eng.shells_.clear();
        for (const auto& s : v["sh"].items()) {
            if (s.items().size() < 2) continue;
            ProjectileShell sh;
            sh.x = u10(s.items()[0]);
            sh.y = u10(s.items()[1]);
            eng.shells_.push_back(sh);
        }
        return true;
    }
};

} // namespace xc::loft::kart
