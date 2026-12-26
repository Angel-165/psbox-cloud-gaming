// SPDX-License-Identifier: GPL-3.0-or-later
// Included in loft_screen.cpp. Mirrors uno_table.inc for PSBox Kart!
// Up to 8 human racers (seats 0..7) + unlimited spectators (seat -1) across all 10 Loft peers (roles 0..9).
// Even 1 racer + 9 spectators (or 0 racers + 10 watching bots) works seamlessly!

int LoftScreen::kartLocalSeat() const {
    return kartFocus_ ? std::max(-1, kartFocus_->view[localRoomRole()]) : 0;
}

bool LoftScreen::needsFastRoomSync() const {
    if (loftGuestMap_) return kartFocus_ && kartFocus_->raceActive;
    for (const auto& [key, table] : kartTables_) {
        if (!table.raceActive) continue;
        for (int r = 1; r < kLoftRoomRoles; ++r) {
            if (table.view[r] >= -1) return true;
        }
    }
    return false;
}

const LoftScreen::KartRoomTable* LoftScreen::kartTable(const std::string& key) const {
    const auto it = kartTables_.find(key);
    return it == kartTables_.end() ? nullptr : &it->second;
}

int LoftScreen::kartRacerCount(const KartRoomTable& table) {
    int c = 0;
    for (int s = 0; s < kart::kMaxRacers; ++s) if (table.owner[s] >= 0) ++c;
    return c;
}

int LoftScreen::kartSpectatorCount(const KartRoomTable& table) {
    int c = 0;
    for (int r = 0; r < kLoftRoomRoles; ++r) if (table.view[r] == -1) ++c;
    return c;
}

kart::KartRoomLobbyInfo LoftScreen::buildKartLobbyInfo(const KartRoomTable& table) const {
    kart::KartRoomLobbyInfo info;
    info.inLoftRoom = loftGuestMap_ || !loftRoomCode_.empty() || privateLoftRoomActive_ || !visiblePeers().empty();
    info.isHost = !loftGuestMap_;
    info.raceActive = table.raceActive;
    info.localRole = localRoomRole();
    info.localSeat = table.view[info.localRole];
    info.racerCount = kartRacerCount(table);
    info.spectatorCount = kartSpectatorCount(table);
    info.trackId = table.trackId;
    info.difficulty = table.difficulty;
    for (int s = 0; s < kart::kMaxRacers; ++s) {
        const int own = table.owner[s];
        info.racerOccupied[static_cast<size_t>(s)] = (own >= 0);
        if (own >= 0) info.racerNames[static_cast<size_t>(s)] = table.names[static_cast<size_t>(s)];
    }
    return info;
}

void LoftScreen::openKartRoom(const PlacedItem& item) {
    // Always open PSBox Kart's Main Menu first (with live room status badge if a race is running).
    kartPendingKey_ = roomObjectKey(item);
    setMode(Mode::KartGame);
    if (const auto* tbl = kartTable(kartPendingKey_)) {
        kartUi_.setRoomLobbyInfo(buildKartLobbyInfo(*tbl));
    } else {
        kart::KartRoomLobbyInfo info;
        info.inLoftRoom = loftGuestMap_ || !loftRoomCode_.empty() || privateLoftRoomActive_ || !visiblePeers().empty();
        info.isHost = !loftGuestMap_;
        info.raceActive = false;
        info.localRole = localRoomRole();
        info.localSeat = -2;
        info.racerCount = 0;
        info.spectatorCount = 0;
        kartUi_.setRoomLobbyInfo(info);
    }
}

bool LoftScreen::joinKartRoom(const std::string& key, int role, bool preferSpectate) {
    if (key.empty() || role < 0 || role >= kLoftRoomRoles) return false;
    // Remove role from any other kart cabinet first.
    for (auto& [other, st] : kartTables_) {
        if (other != key && st.view[role] != -2) {
            const int oldSeat = st.view[role];
            st.view[role] = -2;
            if (oldSeat >= 0 && oldSeat < kart::kMaxRacers && st.owner[oldSeat] == role) {
                st.owner[oldSeat] = -1;
                st.names[oldSeat].clear();
                st.inputs[oldSeat] = {};
                if (st.raceActive) st.game.setSlotHuman(oldSeat, false);
            }
            st.revision = ++kartRevision_;
        }
    }
    auto& table = kartTables_[key];
    if (table.key.empty()) table.key = key;

    // Release previous seat if switching between racer and spectator.
    const int curSeat = table.view[role];
    if (curSeat >= 0 && curSeat < kart::kMaxRacers && table.owner[curSeat] == role && preferSpectate) {
        table.owner[curSeat] = -1;
        table.names[curSeat].clear();
        table.inputs[curSeat] = {};
        if (table.raceActive) table.game.setSlotHuman(curSeat, false);
        table.view[role] = -1;
    } else if (curSeat < 0 || table.owner[curSeat] != role) {
        int chosenSeat = -1; // Default to spectator when race is full or active!
        if (!preferSpectate && !table.raceActive) {
            for (int s = 0; s < kart::kMaxRacers; ++s) {
                if (table.owner[s] < 0) {
                    chosenSeat = s;
                    break;
                }
            }
        }
        table.view[role] = chosenSeat;
        if (chosenSeat >= 0) {
            table.owner[chosenSeat] = role;
            const auto* peer = role > 0 ? roomPeer(role) : nullptr;
            const std::string nm = peer ? peer->name
                                 : (map_.wallet().gamertag.empty() ? loftText("Jogador") : map_.wallet().gamertag);
            table.names[static_cast<size_t>(chosenSeat)] = nm;
            table.avatars[static_cast<size_t>(chosenSeat)] = peer ? peer->config : map_.avatarConfig();
        }
    }
    table.revision = ++kartRevision_;
    if (role == 0) {
        if (mode_ != Mode::KartGame) setMode(Mode::KartGame);
        kartFocus_ = &table;
        kartUi_.setRoomLobbyInfo(buildKartLobbyInfo(table));
        if (table.raceActive) {
            kartUi_.setViewerSeat(table.view[0]);
        } else {
            kartUi_.openRoomLobby();
        }
    }
    return true;
}

void LoftScreen::startKartRoomRace(const std::string& key) {
    auto it = kartTables_.find(key);
    if (it == kartTables_.end() || loftGuestMap_) return;
    auto& table = it->second;
    kart::KartRaceConfig cfg;
    cfg.trackId = table.trackId;
    cfg.difficulty = table.difficulty;
    cfg.totalLaps = 3;
    cfg.numRacers = kart::kMaxRacers;
    cfg.introSeconds = 0.0f;
    cfg.countdownSeconds = 3.0f;
    cfg.isRoomVersus = true;
    cfg.seed = static_cast<uint32_t>(platform::nowMs() ^ ++kartRevision_);
    cfg.playerName = map_.wallet().gamertag.empty() ? "Player" : map_.wallet().gamertag;
    cfg.playerAvatar = map_.avatarConfig();
    cfg.playerKartStyle = map_.kartStyle();
    for (int s = 0; s < kart::kMaxRacers; ++s) {
        if (table.owner[s] >= 0) {
            cfg.humanSlots[static_cast<size_t>(s)] = true;
            cfg.humanNames[static_cast<size_t>(s)] = table.names[static_cast<size_t>(s)];
            cfg.humanAvatars[static_cast<size_t>(s)] = table.avatars[static_cast<size_t>(s)];
            cfg.humanKartStyles[static_cast<size_t>(s)] =
                (table.owner[s] == 0) ? map_.kartStyle() : KartStyle{};
        }
    }
    table.game.startNewRace(cfg);
    table.raceActive = true;
    table.inputs = {};
    table.revision = ++kartRevision_;
    if (kartFocus_ == &table) {
        kartUi_.setRoomLobbyInfo(buildKartLobbyInfo(table));
        kartUi_.enterRoomRace(table.view[0], cfg);
    }
}

void LoftScreen::leaveKartRoom() {
    if (kartOnlineP2pStop) kartOnlineP2pStop();
    if (!kartFocus_) return;
    const auto key = kartFocus_->key;
    if (loftGuestMap_) {
        requestKartAction("leave", key);
        kartFocus_->view[localRoomRole()] = -2;
        kartFocus_ = nullptr;
        return;
    }
    auto& table = *kartFocus_;
    const int oldSeat = table.view[0];
    table.view[0] = -2;
    if (oldSeat >= 0 && oldSeat < kart::kMaxRacers && table.owner[oldSeat] == 0) {
        table.owner[oldSeat] = -1;
        table.names[oldSeat].clear();
        table.inputs[oldSeat] = {};
        if (table.raceActive) table.game.setSlotHuman(oldSeat, false);
    }
    table.revision = ++kartRevision_;
    kartFocus_ = nullptr;
}

void LoftScreen::disconnectKartRole(int role) {
    if (role < 1 || role >= kLoftRoomRoles || loftGuestMap_) return;
    kartPeerAck_[role] = 0;
    for (auto& [key, table] : kartTables_) {
        bool changed = false;
        if (table.view[role] != -2) {
            table.view[role] = -2;
            changed = true;
        }
        for (int s = 0; s < kart::kMaxRacers; ++s) {
            if (table.owner[s] == role) {
                table.owner[s] = -1;
                table.names[s].clear();
                table.inputs[s] = {};
                if (table.raceActive) table.game.setSlotHuman(s, false);
                changed = true;
            }
        }
        if (changed) table.revision = ++kartRevision_;
    }
}

void LoftScreen::resetKartRoomSession() {
    kartFocus_ = nullptr;
    kartTables_.clear();
    kartRequest_ = kartAck_ = kartRevision_ = 0;
    kartPeerAck_.fill(0);
    kartPending_ = {};
}

void LoftScreen::tickKartRoom(float dt) {
    if (loftGuestMap_) return;
    for (auto& [key, table] : kartTables_) {
        if (!table.raceActive) continue;
        if (table.view[0] >= 0 && kartFocus_ == &table && mode_ == Mode::KartGame) {
            table.inputs[static_cast<size_t>(table.view[0])] = kartUi_.pendingLocalInput();
        }
        table.game.step(dt, table.inputs);
        table.revision = ++kartRevision_;
        if (kartFocus_ == &table) {
            const int mySeat = table.view[0];
            if (mySeat >= -1) {
                kartUi_.applyProjectedRoomRace(kart::KartRoom::project(table.game, table.revision, mySeat), mySeat);
            }
        }
        if (table.game.isFinished()) {
            table.raceActive = false;
            table.revision = ++kartRevision_;
            if (kartFocus_ == &table) {
                kartUi_.setRoomLobbyInfo(buildKartLobbyInfo(table));
            }
        }
    }
}

void LoftScreen::requestKartAction(const std::string& op, const std::string& key, const kart::KartInput* input) {
    kartPending_ = json::Value::object();
    kartPending_.set("seq", ++kartRequest_);
    kartPending_.set("op", op);
    kartPending_.set("key", key);
    if (input) {
        kartPending_.set("st", static_cast<int>(std::lround(std::clamp(input->steer, -1.0f, 1.0f) * 100.0f)));
        const int fl = (input->accelerate ? 1 : 0)
                     | (input->brakeOrReverse ? 2 : 0)
                     | (input->drift ? 4 : 0)
                     | (input->useItem ? 8 : 0);
        kartPending_.set("fl", fl);
    }
}

json::Value LoftScreen::kartRoomMessage(int role) const {
    if (loftGuestMap_) return kartPending_;
    auto msg = json::Value::object();
    msg.set("ack", kartPeerAck_[role]);
    msg.set("serial", kartRevision_);
    auto summaries = json::Value::array();
    for (const auto& [key, table] : kartTables_) {
        if (table.view[role] == -2) {
            auto row = json::Value::array();
            row.push(key);
            row.push(table.raceActive ? 1 : 0);
            row.push(kartRacerCount(table));
            row.push(kartSpectatorCount(table));
            summaries.push(std::move(row));
            continue;
        }
        msg.set("key", key);
        msg.set("act", table.raceActive);
        msg.set("tr", static_cast<int>(table.trackId));
        msg.set("df", static_cast<int>(table.difficulty));
        msg.set("seat", table.view[role]);
        msg.set("rc", kartRacerCount(table));
        msg.set("sc", kartSpectatorCount(table));
        auto owners = json::Value::array(), names = json::Value::array();
        for (int s = 0; s < kart::kMaxRacers; ++s) {
            owners.push(table.owner[s]);
            names.push(table.names[s]);
        }
        msg.set("owners", std::move(owners));
        msg.set("names", std::move(names));
        if (table.raceActive) {
            msg.set("state", kart::KartRoom::project(table.game, table.revision, table.view[role]));
        }
    }
    if (!summaries.items().empty()) msg.set("tables", std::move(summaries));
    return msg;
}

void LoftScreen::receiveKartRoomMessage(const json::Value& msg, int role) {
    if (!msg.isObject()) return;
    if (!loftGuestMap_) {
        const auto seq = msg["seq"].asInt(0);
        const auto op = msg["op"].str();
        const auto key = msg["key"].str();
        if (seq <= kartPeerAck_[role] || key.empty() || key.size() > 256 || !roomPeer(role)) return;
        if (op == "join") {
            joinKartRoom(key, role, /*preferSpectate=*/false);
        } else if (op == "spectate") {
            joinKartRoom(key, role, /*preferSpectate=*/true);
        } else if (op == "leave") {
            disconnectKartRole(role);
        } else if (op == "in") {
            if (auto it = kartTables_.find(key); it != kartTables_.end()) {
                const int seat = it->second.view[role];
                if (seat >= 0 && seat < kart::kMaxRacers && it->second.owner[seat] == role) {
                    kart::KartInput in;
                    in.steer = std::clamp(static_cast<float>(msg["st"].asInt(0)) * 0.01f, -1.0f, 1.0f);
                    const int fl = static_cast<int>(msg["fl"].asInt(0));
                    in.accelerate = (fl & 1) != 0;
                    in.brakeOrReverse = (fl & 2) != 0;
                    in.drift = (fl & 4) != 0;
                    in.useItem = (fl & 8) != 0;
                    it->second.inputs[static_cast<size_t>(seat)] = in;
                }
            }
        }
        kartPeerAck_[role] = seq;
        return;
    }
    const auto serial = msg["serial"].asInt(-1);
    if (serial <= kartRevision_) return;
    kartRevision_ = serial;
    if (msg["ack"].asInt(0) >= kartRequest_) kartAck_ = kartRequest_;

    const auto key = msg["key"].str();
    if (!key.empty()) {
        auto& table = kartTables_[key];
        table.key = key;
        table.raceActive = msg["act"].asBool();
        table.trackId = static_cast<kart::TrackId>(std::clamp(static_cast<int>(msg["tr"].asInt(0)), 0, kart::kCupTrackCount - 1));
        table.difficulty = static_cast<kart::KartDifficulty>(std::clamp(static_cast<int>(msg["df"].asInt(1)), 0, 2));
        const int mySeat = std::clamp(static_cast<int>(msg["seat"].asInt(-1)), -1, kart::kMaxRacers - 1);
        table.view[localRoomRole()] = mySeat;
        const auto& owners = msg["owners"].items();
        const auto& names = msg["names"].items();
        for (int s = 0; s < kart::kMaxRacers && s < static_cast<int>(owners.size()); ++s) {
            table.owner[s] = static_cast<int>(owners[s].asInt(-1));
            if (s < static_cast<int>(names.size())) table.names[s] = names[s].str();
        }
        kartFocus_ = &table;
        kartUi_.setRoomLobbyInfo(buildKartLobbyInfo(table));
        if (table.raceActive && msg["state"].isObject()) {
            kartUi_.applyProjectedRoomRace(msg["state"], mySeat);
        }
    }
}
