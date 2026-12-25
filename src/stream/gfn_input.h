// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// NVST binary input encoder / rumble decoder for GeForce NOW WebRTC data channels
// (input_channel_v1 / input_channel_partially_reliable).
#pragma once

#include "input/controller.h"
#include "stream/input_packet.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace xc::stream {

enum class NvstEventType : uint32_t {
    KeyDown         = 0x00000003u,
    KeyUp           = 0x00000004u,
    MouseMove       = 0x00000007u,
    MouseButtonDown = 0x00000008u,
    MouseButtonUp   = 0x00000009u,
    MouseWheel      = 0x0000000Au,
    Controller      = 0x0000000Cu,
    Rumble          = 0x0000000Du,
};

// Sizes of the v2 payloads, before any negotiated v3 envelope.
constexpr size_t kNvstControllerPacketSize = 38;
constexpr size_t kNvstMouseMovePacketSize  = 22;
constexpr size_t kNvstMouseBtnPacketSize   = 18;
constexpr size_t kNvstMouseWheelPacketSize = 22;
constexpr size_t kNvstKeyPacketSize        = 18;
constexpr size_t kNvstRumbleHeaderSize     = 16;
constexpr size_t kNvstRumbleMinPacketSize  = kNvstRumbleHeaderSize + 6;

std::array<uint8_t, 56> nvstQosPacket(uint32_t sequence, uint64_t elapsedMs);
void forEachControlEvent(const uint8_t* data, size_t len,
                         const std::function<void(const Vibration&)>& rumble,
                         const std::function<void(uint16_t, uint32_t)>& sessionCommand);

class GfnInputEncoder {
public:
    GfnInputEncoder() = default;

    void reset();
    bool acceptHandshake(const uint8_t* data, size_t len);
    uint16_t protocolVersion() const { return protocol_; }

    void setGamepadConnected(int index, bool connected);
    uint16_t connectedMask() const { return connectedMask_; }

    std::vector<uint8_t> encodeGamepad(const GamepadFrame& frame, uint64_t timestampUs = 0,
                                      bool partiallyReliable = true);
    std::vector<uint8_t> encodeControllerState(const input::ControllerState& state, int index = 0,
                                               uint64_t timestampUs = 0);
    std::vector<std::vector<uint8_t>> encodeMouse(const MouseFrame& frame, uint64_t timestampUs = 0);
    std::vector<uint8_t> encodeKey(const KeyFrame& frame, uint64_t timestampUs = 0);
    std::vector<std::vector<uint8_t>> encodeKeys(const std::vector<KeyFrame>& keys, uint64_t timestampUs = 0);

    static bool decodeVibration(const uint8_t* data, size_t len, Vibration& out);
    static uint32_t mapGamepadButtons(uint16_t xcButtons);
    static GamepadFrame toGamepadFrame(const input::ControllerState& state, int index = 0);

private:
    std::vector<uint8_t> wrap(std::vector<uint8_t> packet, uint64_t timestampUs, int pad = -1);

    uint16_t protocol_ = 2;
    uint16_t padSequence_[4] = {1, 1, 1, 1};
    uint16_t connectedMask_ = 0x0001u;
    uint8_t lastMouseButtons_ = 0;
    uint8_t modifierMask_ = 0;
    uint16_t modifierKeyBits_ = 0;
};

}  // namespace xc::stream
