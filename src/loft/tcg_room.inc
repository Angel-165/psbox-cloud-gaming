// SPDX-License-Identifier: GPL-3.0-or-later
// Included in loft_screen.cpp. Mirrors uno_table.inc for PSBox TCG!
//   - Versus Local: strictly 2 humans on their own devices inside the Loft room,
//     each selecting a real deck from their own collection. NO bots, NO Co-op.
//     Same rules as Online PvP: 4000 PV, stages, 45s turn timer, initial Mulligan,
//     0 Gold, Rematch ("Revanche"). Leaving/disconnecting = instant win for opponent.
//   - Unlimited Spectators: up to 8 watching Versus Local, or up to 9 watching
//     1 player's Solo vs AI duel on the Loft table. Strict Fog-of-War: hands and
//     face-down traps are masked as kHiddenCardId for spectators and opponents.

static constexpr float kTcgLocalTurnSec = 45.0f;

int LoftScreen::tcgLocalSeat() const {
    return tcgFocus_ ? std::max(-1, tcgFocus_->view[localRoomRole()]) : 0;
}

const LoftScreen::TcgRoomTable* LoftScreen::tcgTable(const std::string& key) const {
    const auto it = tcgTables_.find(key);
    return it == tcgTables_.end() ? nullptr : &it->second;
}

int LoftScreen::tcgSpectatorCount(const TcgRoomTable& table) {
    int c = 0;
    for (int r = 0; r < kLoftRoomRoles; ++r) if (table.view[r] == -1) ++c;
    return c;
}

tcg::TcgRoomLobbyInfo LoftScreen::buildTcgLobbyInfo(const TcgRoomTable& table) const {
    tcg::TcgRoomLobbyInfo info;
    info.inLoftRoom = loftGuestMap_ || !loftRoomCode_.empty() || privateLoftRoomActive_ || !visiblePeers().empty();
    info.isHost = !loftGuestMap_;
    info.duelActive = table.game.isActive() && !table.game.isGameOver();
    info.soloBroadcast = table.soloBroadcast;
    info.localRole = localRoomRole();
    info.localSeat = table.view[info.localRole];
    info.spectatorCount = tcgSpectatorCount(table);
    info.turnRemainingSec = table.turnRemainingSec;
    for (int s = 0; s < 2; ++s) {
        info.seatOccupied[s] = (table.owner[s] >= 0);
        info.seatNames[s] = table.names[s];
        info.seatDeckNames[s] = table.hasDeck[s] ? table.decks[s].name : "";
        info.seatReady[s] = table.ready[s];
        info.seatRematch[s] = table.rematch[s];
    }
    return info;
}

bool LoftScreen::joinTcgRoom(const std::string& key, int role, int reqMode, const tcg::TcgDeck* chosenDeck) {
    // reqMode: 0 = Versus Local (lobby seat), -1 = Spectate (unlimited!)
    if (key.empty() || role < 0 || role >= kLoftRoomRoles) return false;
    auto& table = tcgTables_[key];
    if (table.key.empty()) table.key = key;

    const bool duelRunning = table.game.isActive() && !table.game.isGameOver();
    if (reqMode == -1) {
        if (!table.game.isActive() && !table.soloBroadcast) return false;
        // Release seat if switching from duelist to spectator (concedes active Versus duel!).
        const int prevSeat = table.view[role];
        if (prevSeat >= 0 && prevSeat <= 1 && table.owner[prevSeat] == role) {
            if (duelRunning && !table.soloBroadcast) {
                table.game.concede(prevSeat);
            }
            table.owner[prevSeat] = -1;
            table.names[prevSeat].clear();
            table.ready[prevSeat] = false;
            table.hasDeck[prevSeat] = false;
        }
        table.view[role] = -1;
        table.revision = ++tcgRevision_;
        if (role == 0) {
            if (mode_ != Mode::TcgGame) setMode(Mode::TcgGame);
            tcgFocus_ = &table;
            tcgUi_.setLocalRoomLobbyInfo(buildTcgLobbyInfo(table));
            tcgUi_.applyProjectedRoomDuel(tcg::TcgRoom::project(table.game, table.revision, -1), -1);
        }
        return true;
    }

    // Versus Local lobby seat (strictly 2 humans, no bots!)
    if (duelRunning && table.soloBroadcast) return false;
    int seat = table.view[role];
    if (seat < 0 || seat > 1 || table.owner[seat] != role) {
        seat = -1;
        if (!duelRunning) {
            for (int s = 0; s < 2; ++s) {
                if (table.owner[s] < 0) {
                    seat = s;
                    break;
                }
            }
        }
        if (seat < 0) {
            // Both seats taken (or duel already started): join as spectator instead!
            table.view[role] = -1;
            table.revision = ++tcgRevision_;
            if (role == 0) {
                if (mode_ != Mode::TcgGame) setMode(Mode::TcgGame);
                tcgFocus_ = &table;
                tcgUi_.setLocalRoomLobbyInfo(buildTcgLobbyInfo(table));
                tcgUi_.applyProjectedRoomDuel(tcg::TcgRoom::project(table.game, table.revision, -1), -1);
            }
            return true;
        }
        table.soloBroadcast = false;
        table.owner[seat] = role;
        table.view[role] = seat;
        const auto* peer = role > 0 ? roomPeer(role) : nullptr;
        const std::string nm = peer ? peer->name : (map_.wallet().gamertag.empty() ? ("Duelista " + std::to_string(seat + 1)) : map_.wallet().gamertag);
        table.names[seat] = nm;
        table.ready[seat] = false;
        table.rematch[seat] = false;
    }
    if (chosenDeck && !chosenDeck->cards.empty()) {
        table.decks[seat] = *chosenDeck;
        table.hasDeck[seat] = true;
    }
    table.revision = ++tcgRevision_;
    if (role == 0) {
        if (mode_ != Mode::TcgGame) setMode(Mode::TcgGame);
        tcgFocus_ = &table;
        tcgUi_.setLocalRoomLobbyInfo(buildTcgLobbyInfo(table));
        if (!duelRunning) tcgUi_.openLocalRoomLobby();
    }
    return true;
}

void LoftScreen::setTcgRoomDeck(const std::string& key, int role, const tcg::TcgDeck& deck) {
    auto it = tcgTables_.find(key);
    if (it == tcgTables_.end() || deck.cards.empty()) return;
    auto& table = it->second;
    const int seat = table.view[role];
    if (seat < 0 || seat > 1 || table.owner[seat] != role) return;
    table.decks[seat] = deck;
    table.hasDeck[seat] = true;
    table.ready[seat] = false;
    table.revision = ++tcgRevision_;
    if (tcgFocus_ == &table) tcgUi_.setLocalRoomLobbyInfo(buildTcgLobbyInfo(table));
}

void LoftScreen::setTcgRoomReady(const std::string& key, int role, bool ready) {
    auto it = tcgTables_.find(key);
    if (it == tcgTables_.end()) return;
    auto& table = it->second;
    const int seat = table.view[role];
    if (seat < 0 || seat > 1 || table.owner[seat] != role) return;
    if (ready && !table.hasDeck[seat]) return;
    table.ready[seat] = ready;
    table.revision = ++tcgRevision_;

    // Start Versus Local ONLY when both human seats are occupied, have real decks, and are Ready!
    const bool canStart = table.owner[0] >= 0 && table.owner[1] >= 0 &&
                          table.hasDeck[0] && table.hasDeck[1] &&
                          table.ready[0] && table.ready[1];
    if (canStart) {
        const auto& cat = tcg::TcgCatalog::shared();
        if (cat.isLoaded()) {
            const uint32_t seed = static_cast<uint32_t>(platform::nowMs() ^ ++tcgRevision_);
            if (table.game.startLocalVersusDuel(cat, table.decks[0], table.decks[1],
                                                table.names[0], table.names[1], seed)) {
                table.soloBroadcast = false;
                table.turnRemainingSec = kTcgLocalTurnSec;
                table.lastActivePlayer = table.game.activePlayer();
                table.rematch = {false, false};
                table.ready = {false, false};
                table.revision = ++tcgRevision_;
                if (tcgFocus_ == &table) {
                    const int mySeat = table.view[0];
                    tcgUi_.setLocalRoomLobbyInfo(buildTcgLobbyInfo(table));
                    if (mySeat >= -1) {
                        tcgUi_.applyProjectedRoomDuel(tcg::TcgRoom::project(table.game, table.revision, mySeat), mySeat);
                    }
                }
            }
        }
    } else if (tcgFocus_ == &table) {
        tcgUi_.setLocalRoomLobbyInfo(buildTcgLobbyInfo(table));
    }
}

void LoftScreen::requestTcgRoomRematch(const std::string& key, int role) {
    auto it = tcgTables_.find(key);
    if (it == tcgTables_.end()) return;
    auto& table = it->second;
    if (!table.game.isGameOver() || table.soloBroadcast) return;
    const int seat = table.view[role];
    if (seat < 0 || seat > 1 || table.owner[seat] != role) return;
    table.rematch[seat] = true;
    table.revision = ++tcgRevision_;
    if (table.rematch[0] && table.rematch[1] && table.hasDeck[0] && table.hasDeck[1]) {
        const auto& cat = tcg::TcgCatalog::shared();
        if (cat.isLoaded()) {
            const uint32_t seed = static_cast<uint32_t>(platform::nowMs() ^ ++tcgRevision_);
            table.game.startLocalVersusDuel(cat, table.decks[0], table.decks[1],
                                            table.names[0], table.names[1], seed);
            table.turnRemainingSec = kTcgLocalTurnSec;
            table.lastActivePlayer = table.game.activePlayer();
            table.rematch = {false, false};
            table.revision = ++tcgRevision_;
            if (tcgFocus_ == &table) {
                const int mySeat = table.view[0];
                tcgUi_.setLocalRoomLobbyInfo(buildTcgLobbyInfo(table));
                if (mySeat >= -1) {
                    tcgUi_.applyProjectedRoomDuel(tcg::TcgRoom::project(table.game, table.revision, mySeat), mySeat);
                }
            }
            return;
        }
    }
    if (tcgFocus_ == &table) tcgUi_.setLocalRoomLobbyInfo(buildTcgLobbyInfo(table));
}

void LoftScreen::publishSoloTcgTable(const std::string& key, const json::Value& projectedSoloState) {
    if (key.empty() || !projectedSoloState.isObject()) return;
    if (loftGuestMap_) return;
    auto& table = tcgTables_[key];
    if (table.key.empty()) table.key = key;
    if (table.game.isActive() && !table.game.isGameOver() && !table.soloBroadcast) return;
    if (tcg::TcgRoom::receive(table.game, tcg::TcgCatalog::shared(), projectedSoloState)) {
        table.soloBroadcast = true;
        table.owner = {0, -1};
        table.view[0] = 0;
        table.revision = ++tcgRevision_;
    }
}

void LoftScreen::leaveTcgRoom() {
    if (!tcgFocus_) return;
    const auto key = tcgFocus_->key;
    if (loftGuestMap_) {
        requestTcgRoomAction("leave", key);
        tcgFocus_->view[localRoomRole()] = -2;
        tcgFocus_ = nullptr;
        return;
    }
    auto& table = *tcgFocus_;
    const int seat = table.view[0];
    if (seat >= 0 && seat <= 1 && table.owner[seat] == 0) {
        // Leaving during an active Versus Local duel = instant win for the remaining opponent!
        if (table.game.isActive() && !table.game.isGameOver() && !table.soloBroadcast) {
            table.game.concede(seat);
        }
        table.owner[seat] = -1;
        table.names[seat].clear();
        table.ready[seat] = false;
        table.rematch[seat] = false;
        table.hasDeck[seat] = false;
    }
    table.view[0] = -2;
    table.revision = ++tcgRevision_;
    tcgFocus_ = nullptr;
}

void LoftScreen::disconnectTcgRole(int role) {
    if (role < 1 || role >= kLoftRoomRoles || loftGuestMap_) return;
    tcgPeerAck_[role] = 0;
    for (auto& [key, table] : tcgTables_) {
        bool changed = false;
        if (table.view[role] != -2) {
            table.view[role] = -2;
            changed = true;
        }
        for (int s = 0; s < 2; ++s) {
            if (table.owner[s] == role) {
                // Disconnecting during an active Versus Local duel = instant win for remaining opponent!
                if (table.game.isActive() && !table.game.isGameOver() && !table.soloBroadcast) {
                    table.game.concede(s);
                }
                table.owner[s] = -1;
                table.names[s].clear();
                table.ready[s] = false;
                table.rematch[s] = false;
                table.hasDeck[s] = false;
                changed = true;
            }
        }
        if (changed) {
            table.revision = ++tcgRevision_;
            if (tcgFocus_ == &table) {
                tcgUi_.setLocalRoomLobbyInfo(buildTcgLobbyInfo(table));
                const int mySeat = table.view[0];
                if (table.game.isActive() && mySeat >= -1) {
                    tcgUi_.applyProjectedRoomDuel(tcg::TcgRoom::project(table.game, table.revision, mySeat), mySeat);
                }
            }
        }
    }
}

void LoftScreen::tickTcgRoom(float dt) {
    if (loftGuestMap_ || dt <= 0.0f) return;
    for (auto& [key, table] : tcgTables_) {
        if (!table.game.isActive() || table.game.isGameOver() || table.soloBroadcast) continue;
        const int ap = table.game.activePlayer();
        if (ap != table.lastActivePlayer) {
            table.lastActivePlayer = ap;
            table.turnRemainingSec = kTcgLocalTurnSec;
        }
        table.turnRemainingSec = std::max(0.0f, table.turnRemainingSec - dt);
        if (table.turnRemainingSec <= 0.0f) {
            // Match Online PvP turn timeout: auto-pass the active player's turn!
            table.turnRemainingSec = kTcgLocalTurnSec;
            if (table.game.hasPendingTrapPrompt()) {
                tcg::TcgNetAction resp{};
                resp.actor = table.game.pendingTrapPrompt().trapOwner;
                resp.kind = "trap_resp";
                resp.a = -1;
                table.game.applyNetAction(resp);
            } else {
                table.game.endTurn(ap);
            }
            table.lastActivePlayer = table.game.activePlayer();
            table.revision = ++tcgRevision_;
            if (tcgFocus_ == &table) {
                const int mySeat = table.view[0];
                if (mySeat >= -1) {
                    tcgUi_.applyProjectedRoomDuel(tcg::TcgRoom::project(table.game, table.revision, mySeat), mySeat);
                }
            }
        }
        if (tcgFocus_ == &table) {
            tcgUi_.setLocalRoomTurnRemaining(table.turnRemainingSec);
        }
    }
}

void LoftScreen::resetTcgRoomSession() {
    tcgFocus_ = nullptr;
    tcgTables_.clear();
    tcgRequest_ = tcgAck_ = tcgRevision_ = 0;
    tcgPeerAck_.fill(0);
    tcgPending_ = {};
}

void LoftScreen::requestTcgRoomAction(const std::string& op, const std::string& key,
                                      const std::string& kind, int a, int b, int c,
                                      const tcg::TcgDeck* deck) {
    tcgPending_ = json::Value::object();
    tcgPending_.set("seq", ++tcgRequest_);
    tcgPending_.set("op", op);
    tcgPending_.set("key", key);
    if (!kind.empty()) {
        tcgPending_.set("kind", kind);
        tcgPending_.set("a", a);
        tcgPending_.set("b", b);
        tcgPending_.set("c", c);
    }
    if (deck && !deck->cards.empty()) {
        tcgPending_.set("deck", tcg::TcgRoom::packDeck(*deck));
    }
}

json::Value LoftScreen::tcgRoomMessage(int role) const {
    if (loftGuestMap_) return tcgPending_;
    auto msg = json::Value::object();
    msg.set("ack", tcgPeerAck_[role]);
    msg.set("serial", tcgRevision_);
    auto summaries = json::Value::array();
    for (const auto& [key, table] : tcgTables_) {
        if (table.view[role] == -2) {
            if (!table.game.isActive() && table.owner[0] < 0 && table.owner[1] < 0) continue;
            auto row = json::Value::array();
            row.push(key);
            row.push(table.soloBroadcast ? 1 : 0);
            row.push(table.owner[0]);
            row.push(table.owner[1]);
            row.push(tcgSpectatorCount(table));
            summaries.push(std::move(row));
            continue;
        }
        msg.set("key", key);
        msg.set("solo", table.soloBroadcast);
        msg.set("seat", table.view[role]);
        msg.set("sc", tcgSpectatorCount(table));
        msg.set("tr", static_cast<int>(std::lround(table.turnRemainingSec)));
        auto occ = json::Value::array(), nms = json::Value::array(), dks = json::Value::array(), rdy = json::Value::array(), rmc = json::Value::array();
        for (int s = 0; s < 2; ++s) {
            occ.push(table.owner[s] >= 0);
            nms.push(table.names[s]);
            dks.push(table.hasDeck[s] ? table.decks[s].name : "");
            rdy.push(table.ready[s]);
            rmc.push(table.rematch[s]);
        }
        msg.set("occ", std::move(occ));
        msg.set("nms", std::move(nms));
        msg.set("dks", std::move(dks));
        msg.set("rdy", std::move(rdy));
        msg.set("rmc", std::move(rmc));
        if (table.game.isActive()) {
            // STRICT per-role Fog-of-War projection!
            msg.set("state", tcg::TcgRoom::project(table.game, table.revision, table.view[role]));
        }
    }
    if (!summaries.items().empty()) msg.set("tables", std::move(summaries));
    return msg;
}

void LoftScreen::receiveTcgRoomMessage(const json::Value& msg, int role) {
    if (!msg.isObject()) return;
    if (!loftGuestMap_) {
        const auto seq = msg["seq"].asInt(0);
        const auto op = msg["op"].str();
        const auto key = msg["key"].str();
        if (seq <= tcgPeerAck_[role] || key.empty() || key.size() > 256 || !roomPeer(role)) return;
        tcg::TcgDeck parsedDeck;
        const bool hasParsedDeck = msg["deck"].isObject() && tcg::TcgRoom::unpackDeck(msg["deck"], parsedDeck);
        if (op == "join_vs") {
            joinTcgRoom(key, role, 0, hasParsedDeck ? &parsedDeck : nullptr);
        } else if (op == "deck" && hasParsedDeck) {
            setTcgRoomDeck(key, role, parsedDeck);
        } else if (op == "ready") {
            setTcgRoomReady(key, role, true);
        } else if (op == "unready") {
            setTcgRoomReady(key, role, false);
        } else if (op == "rematch") {
            requestTcgRoomRematch(key, role);
        } else if (op == "spectate") {
            joinTcgRoom(key, role, -1);
        } else if (op == "leave") {
            disconnectTcgRole(role);
        } else if (op == "act") {
            if (auto it = tcgTables_.find(key); it != tcgTables_.end()) {
                auto& table = it->second;
                const int seat = table.view[role];
                if (seat >= 0 && seat <= 1 && table.owner[seat] == role && !table.soloBroadcast) {
                    tcg::TcgNetAction act;
                    act.actor = seat;
                    act.kind = msg["kind"].str();
                    act.a = static_cast<int>(msg["a"].asInt(-1));
                    act.b = static_cast<int>(msg["b"].asInt(-1));
                    act.c = static_cast<int>(msg["c"].asInt(-1));
                    if (table.game.applyNetAction(act)) {
                        if (table.game.activePlayer() != table.lastActivePlayer) {
                            table.lastActivePlayer = table.game.activePlayer();
                            table.turnRemainingSec = kTcgLocalTurnSec;
                        }
                        table.revision = ++tcgRevision_;
                        if (tcgFocus_ == &table) {
                            const int mySeat = table.view[0];
                            if (mySeat >= -1) {
                                tcgUi_.applyProjectedRoomDuel(tcg::TcgRoom::project(table.game, table.revision, mySeat), mySeat);
                            }
                        }
                    }
                }
            }
        }
        tcgPeerAck_[role] = seq;
        return;
    }
    const auto serial = msg["serial"].asInt(-1);
    if (serial <= tcgRevision_) return;
    tcgRevision_ = serial;
    if (msg["ack"].asInt(0) >= tcgRequest_) tcgAck_ = tcgRequest_;
    const auto key = msg["key"].str();
    if (!key.empty()) {
        auto& table = tcgTables_[key];
        table.key = key;
        table.soloBroadcast = msg["solo"].asBool();
        table.turnRemainingSec = static_cast<float>(std::max<int64_t>(0, msg["tr"].asInt(45)));
        const int mySeat = std::clamp(static_cast<int>(msg["seat"].asInt(-1)), -1, 1);
        table.view[localRoomRole()] = mySeat;
        const auto& occ = msg["occ"].items();
        const auto& nms = msg["nms"].items();
        const auto& dks = msg["dks"].items();
        const auto& rdy = msg["rdy"].items();
        const auto& rmc = msg["rmc"].items();
        for (int s = 0; s < 2; ++s) {
            table.owner[s] = (s < static_cast<int>(occ.size()) && occ[s].asBool()) ? s : -1;
            if (s < static_cast<int>(nms.size())) table.names[s] = nms[s].str();
            if (s < static_cast<int>(dks.size())) table.decks[s].name = dks[s].str();
            if (s < static_cast<int>(rdy.size())) table.ready[s] = rdy[s].asBool();
            if (s < static_cast<int>(rmc.size())) table.rematch[s] = rmc[s].asBool();
        }
        tcgFocus_ = &table;
        tcgUi_.setLocalRoomLobbyInfo(buildTcgLobbyInfo(table));
        if (msg["state"].isObject()) {
            tcgUi_.applyProjectedRoomDuel(msg["state"], mySeat);
        }
    }
}
