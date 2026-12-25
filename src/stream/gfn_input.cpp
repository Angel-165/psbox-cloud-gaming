// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "stream/gfn_input.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace xc::stream {

namespace {

inline void put16le(uint8_t* p, size_t at, uint16_t v) {
    p[at]     = static_cast<uint8_t>(v & 0xFFu);
    p[at + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void put32le(uint8_t* p, size_t at, uint32_t v) {
    p[at]     = static_cast<uint8_t>(v & 0xFFu);
    p[at + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[at + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[at + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void put64le(uint8_t* p, size_t at, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        p[at + static_cast<size_t>(i)] = static_cast<uint8_t>((v >> (8 * i)) & 0xFFu);
    }
}

inline void put16be(uint8_t* p, size_t at, uint16_t v) {
    p[at] = static_cast<uint8_t>(v >> 8);
    p[at + 1] = static_cast<uint8_t>(v);
}

inline void put64be(uint8_t* p, size_t at, uint64_t v) {
    for (size_t i = 0; i < 8; ++i) p[at + 7 - i] = static_cast<uint8_t>(v >> (8 * i));
}

inline uint16_t get16le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint8_t motorPercent(uint16_t raw) {
    return static_cast<uint8_t>((raw * 100u + 32767u) / 65535u);
}

inline uint32_t get32le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline int16_t scaleAxis(float v) {
    if (!std::isfinite(v)) return 0;
    return static_cast<int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
}

inline uint8_t scaleTrigger(float v) {
    if (!std::isfinite(v)) return 0;
    return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

// Track each left/right/generic modifier key independently so releasing one
// side preserves the active modifier bit while the other side remains held.
constexpr uint16_t kModShiftGeneric = 1u << 0;
constexpr uint16_t kModShiftLeft    = 1u << 1;
constexpr uint16_t kModShiftRight   = 1u << 2;
constexpr uint16_t kModShiftMask    = kModShiftGeneric | kModShiftLeft | kModShiftRight;

constexpr uint16_t kModCtrlGeneric  = 1u << 3;
constexpr uint16_t kModCtrlLeft     = 1u << 4;
constexpr uint16_t kModCtrlRight    = 1u << 5;
constexpr uint16_t kModCtrlMask     = kModCtrlGeneric | kModCtrlLeft | kModCtrlRight;

constexpr uint16_t kModAltGeneric   = 1u << 6;
constexpr uint16_t kModAltLeft      = 1u << 7;
constexpr uint16_t kModAltRight     = 1u << 8;
constexpr uint16_t kModAltMask      = kModAltGeneric | kModAltLeft | kModAltRight;

uint16_t modifierKeyBitForVk(uint8_t vk) {
    switch (vk) {
        case 0x10: return kModShiftGeneric;  // VK_SHIFT
        case 0xA0: return kModShiftLeft;     // VK_LSHIFT
        case 0xA1: return kModShiftRight;    // VK_RSHIFT
        case 0x11: return kModCtrlGeneric;   // VK_CONTROL
        case 0xA2: return kModCtrlLeft;      // VK_LCONTROL
        case 0xA3: return kModCtrlRight;     // VK_RCONTROL
        case 0x12: return kModAltGeneric;    // VK_MENU
        case 0xA4: return kModAltLeft;       // VK_LMENU
        case 0xA5: return kModAltRight;      // VK_RMENU
        default:   return 0u;
    }
}

uint8_t computeModifierMask(uint16_t keyBits) {
    return static_cast<uint8_t>(
        ((keyBits & kModShiftMask) != 0 ? 0x01u : 0u) |
        ((keyBits & kModCtrlMask)  != 0 ? 0x02u : 0u) |
        ((keyBits & kModAltMask)   != 0 ? 0x04u : 0u));
}

}  // namespace

void GfnInputEncoder::reset() {
    protocol_ = 2;
    for (auto& seq : padSequence_) seq = 1;
    connectedMask_ = 0x0001u;
    lastMouseButtons_ = 0;
    modifierMask_ = 0;
    modifierKeyBits_ = 0;
}

void GfnInputEncoder::setGamepadConnected(int index, bool connected) {
    if (index < 0 || index >= 4) return;
    const uint16_t bit = static_cast<uint16_t>(1u << index);
    if (connected) connectedMask_ |= bit;
    else connectedMask_ &= static_cast<uint16_t>(~bit);
}

bool GfnInputEncoder::acceptHandshake(const uint8_t* data, size_t len) {
    if (!data || len < 2 || data[0] != 0x0eu) return false;
    const uint8_t major = data[1];
    const uint8_t minor = len >= 3 ? data[2] : 0u;
    if (major == 2u) {
        protocol_ = (minor >= 3u) ? static_cast<uint16_t>(minor) : 2u;
    } else if (major >= 3u) {
        protocol_ = major;
    } else {
        protocol_ = 2u;
    }
    return true;
}

// v3 wraps the raw event in a timestamped envelope. Movement and controller
// packets carry a length, and only unordered gamepad packets need a sequence.
std::vector<uint8_t> GfnInputEncoder::wrap(std::vector<uint8_t> packet, uint64_t timestampUs, int pad) {
    if (protocol_ <= 2) return packet;
    const auto type = static_cast<NvstEventType>(get32le(packet.data()));
    const bool sized = type == NvstEventType::Controller || type == NvstEventType::MouseMove;
    const size_t prefix = (sized ? 12 : 10) + (pad >= 0 ? 4 : 0);
    const auto len = static_cast<uint16_t>(packet.size());
    packet.insert(packet.begin(), prefix, 0);
    packet[0] = 0x23;
    put64be(packet.data(), 1, timestampUs);
    size_t at = 9;
    if (pad >= 0) {
        packet[at++] = 0x26;
        packet[at++] = static_cast<uint8_t>(pad);
        put16be(packet.data(), at, padSequence_[pad]++);
        at += 2;
    }
    packet[at++] = sized ? 0x21 : 0x22;
    if (sized) put16be(packet.data(), at, len);
    return packet;
}

uint32_t GfnInputEncoder::mapGamepadButtons(uint16_t b) {
    // Maps xc::stream::GamepadButton -> NVST / XInput button bitmask
    uint32_t out = 0;
    if (b & kDPadUp)        out |= 0x0001u;
    if (b & kDPadDown)      out |= 0x0002u;
    if (b & kDPadLeft)      out |= 0x0004u;
    if (b & kDPadRight)     out |= 0x0008u;
    if (b & kMenu)          out |= 0x0010u;
    if (b & kView)          out |= 0x0020u;
    if (b & kLeftThumb)     out |= 0x0040u;
    if (b & kRightThumb)    out |= 0x0080u;
    if (b & kLeftShoulder)  out |= 0x0100u;
    if (b & kRightShoulder) out |= 0x0200u;
    if (b & kNexus)         out |= 0x0400u;
    if (b & kA)             out |= 0x1000u;
    if (b & kB)             out |= 0x2000u;
    if (b & kX)             out |= 0x4000u;
    if (b & kY)             out |= 0x8000u;
    return out;
}

GamepadFrame GfnInputEncoder::toGamepadFrame(const input::ControllerState& state, int index) {
    GamepadFrame f;
    f.index = static_cast<uint8_t>(std::clamp(index, 0, 3));
    if (state.btnA)        f.buttons |= kA;
    if (state.btnB)        f.buttons |= kB;
    if (state.btnX)        f.buttons |= kX;
    if (state.btnY)        f.buttons |= kY;
    if (state.dpadUp)      f.buttons |= kDPadUp;
    if (state.dpadDown)    f.buttons |= kDPadDown;
    if (state.dpadLeft)    f.buttons |= kDPadLeft;
    if (state.dpadRight)   f.buttons |= kDPadRight;
    if (state.btnL1)       f.buttons |= kLeftShoulder;
    if (state.btnR1)       f.buttons |= kRightShoulder;
    if (state.btnL3)       f.buttons |= kLeftThumb;
    if (state.btnR3)       f.buttons |= kRightThumb;
    if (state.btnOptions)  f.buttons |= kMenu;
    if (state.btnTouchpad) f.buttons |= kView;
    if (state.btnNexus)    f.buttons |= kNexus;
    f.leftX = state.leftStickX;
    f.leftY = -state.leftStickY;  // pad: +down; wire: +up
    f.rightX = state.rightStickX;
    f.rightY = -state.rightStickY;
    f.leftTrigger = state.triggerL2;
    f.rightTrigger = state.triggerR2;
    return f;
}

std::vector<uint8_t> GfnInputEncoder::encodeGamepad(const GamepadFrame& frame, uint64_t timestampUs,
                                                     bool partiallyReliable) {
    std::vector<uint8_t> pkt(kNvstControllerPacketSize);
    const uint16_t idx = frame.index & 3;
    put32le(pkt.data(), 0, static_cast<uint32_t>(NvstEventType::Controller));
    put16le(pkt.data(), 4, 26);
    put16le(pkt.data(), 6, idx);
    put16le(pkt.data(), 8, static_cast<uint16_t>(connectedMask_ | (1u << idx)));
    put16le(pkt.data(), 10, 20);
    put16le(pkt.data(), 12, static_cast<uint16_t>(mapGamepadButtons(frame.buttons)));
    pkt[14] = scaleTrigger(frame.leftTrigger);
    pkt[15] = scaleTrigger(frame.rightTrigger);
    put16le(pkt.data(), 16, static_cast<uint16_t>(scaleAxis(frame.leftX)));
    put16le(pkt.data(), 18, static_cast<uint16_t>(scaleAxis(frame.leftY)));
    put16le(pkt.data(), 20, static_cast<uint16_t>(scaleAxis(frame.rightX)));
    put16le(pkt.data(), 22, static_cast<uint16_t>(scaleAxis(frame.rightY)));
    put16le(pkt.data(), 26, 0x55);
    put64le(pkt.data(), 30, timestampUs);
    return wrap(std::move(pkt), timestampUs, partiallyReliable ? idx : -1);
}

std::vector<uint8_t> GfnInputEncoder::encodeControllerState(const input::ControllerState& state, int index,
                                                            uint64_t timestampUs) {
    return encodeGamepad(toGamepadFrame(state, index), timestampUs);
}

std::vector<std::vector<uint8_t>> GfnInputEncoder::encodeMouse(const MouseFrame& frame, uint64_t timestampUs) {
    std::vector<std::vector<uint8_t>> packets;
    auto movement = [&](NvstEventType type, int horizontal, int vertical) {
        std::vector<uint8_t> pkt(kNvstMouseMovePacketSize);
        put32le(pkt.data(), 0, static_cast<uint32_t>(type));
        put16be(pkt.data(), 4, static_cast<uint16_t>(std::clamp(horizontal, -32768, 32767)));
        put16be(pkt.data(), 6, static_cast<uint16_t>(std::clamp(vertical, -32768, 32767)));
        put64be(pkt.data(), 14, timestampUs);
        packets.push_back(wrap(std::move(pkt), timestampUs));
    };
    if (frame.dx || frame.dy) movement(NvstEventType::MouseMove, frame.dx, frame.dy);
    constexpr uint8_t buttonIds[] = {1, 3, 2, 4, 5};  // L, R, middle, back, forward
    const uint8_t changed = frame.buttons ^ lastMouseButtons_;
    for (int bit = 0; bit < 5; ++bit) {
        const uint8_t mask = static_cast<uint8_t>(1u << bit);
        if (!(changed & mask)) continue;
        auto type = frame.buttons & mask ? NvstEventType::MouseButtonDown : NvstEventType::MouseButtonUp;
        std::vector<uint8_t> pkt(kNvstMouseBtnPacketSize);
        put32le(pkt.data(), 0, static_cast<uint32_t>(type));
        pkt[4] = buttonIds[bit];
        put64be(pkt.data(), 10, timestampUs);
        packets.push_back(wrap(std::move(pkt), timestampUs));
    }
    lastMouseButtons_ = frame.buttons;
    if (frame.wheelY || frame.wheelX) movement(NvstEventType::MouseWheel, frame.wheelX, frame.wheelY);
    return packets;
}

std::vector<uint8_t> GfnInputEncoder::encodeKey(const KeyFrame& frame, uint64_t timestampUs) {
    const uint16_t keyBit = modifierKeyBitForVk(frame.vk);
    if (keyBit != 0) {
        if (frame.pressed) modifierKeyBits_ |= keyBit;
        else modifierKeyBits_ &= static_cast<uint16_t>(~keyBit);
        modifierMask_ = computeModifierMask(modifierKeyBits_);
    }
    std::vector<uint8_t> pkt(kNvstKeyPacketSize);
    const auto type = frame.pressed ? NvstEventType::KeyDown : NvstEventType::KeyUp;
    put32le(pkt.data(), 0, static_cast<uint32_t>(type));
    put16be(pkt.data(), 4, frame.vk);
    put16be(pkt.data(), 6, modifierMask_);
    put64be(pkt.data(), 10, timestampUs);
    return wrap(std::move(pkt), timestampUs);
}

std::vector<std::vector<uint8_t>> GfnInputEncoder::encodeKeys(const std::vector<KeyFrame>& keys, uint64_t timestampUs) {
    std::vector<std::vector<uint8_t>> packets;
    packets.reserve(keys.size());
    for (const auto& k : keys) {
        packets.push_back(encodeKey(k, timestampUs));
    }
    return packets;
}

bool GfnInputEncoder::decodeVibration(const uint8_t* data, size_t len, Vibration& out) {
    if (!data || len < kNvstRumbleMinPacketSize) return false;
    if (get32le(data) != static_cast<uint32_t>(NvstEventType::Rumble)) return false;

    const uint16_t padIndex = get16le(data + kNvstRumbleHeaderSize + 0);
    const uint16_t leftRaw  = get16le(data + kNvstRumbleHeaderSize + 2);
    const uint16_t rightRaw = get16le(data + kNvstRumbleHeaderSize + 4);
    const uint16_t durMs    = (len >= kNvstRumbleHeaderSize + 8) ? get16le(data + kNvstRumbleHeaderSize + 6) : 0;

    out = Vibration{};
    out.gamepadIndex = static_cast<uint8_t>(padIndex & 0x03u);
    out.leftMotor    = motorPercent(leftRaw);
    out.rightMotor   = motorPercent(rightRaw);
    out.durationMs   = durMs;
    return true;
}

std::array<uint8_t, 56> nvstQosPacket(uint32_t sequence, uint64_t elapsedMs) {
    std::array<uint8_t, 56> packet{};
    put16le(packet.data(), 0, 0x0207);
    put16le(packet.data(), 2, 52);
    put32le(packet.data(), 4, 7);
    put32le(packet.data(), 12, sequence);
    put16le(packet.data(), 34, 1000);
    put16le(packet.data(), 36, 1000);
    put32le(packet.data(), 40, static_cast<uint32_t>(elapsedMs * 90u));
    return packet;
}

void forEachControlEvent(const uint8_t* data, size_t len,
                         const std::function<void(const Vibration&)>& rumble,
                         const std::function<void(uint16_t, uint32_t)>& sessionCommand) {
    if (!data) return;
    Vibration legacy;
    if (GfnInputEncoder::decodeVibration(data, len, legacy)) {
        if (rumble) rumble(legacy);
        return;
    }

    while (len >= 4) {
        const uint16_t code = get16le(data);
        const size_t length = get16le(data + 2);
        if (length > len - 4) return;
        const uint8_t* payload = data + 4;
        data += 4 + length;
        len -= 4 + length;
        if (length < 4) continue;
        if (code == 0x0104 || code == 0x0105 || code == 0x0109) {
            if (sessionCommand) sessionCommand(code, get32le(payload));
            if (code == 0x0109) return;
            continue;
        }
        if (code != 0x010b || !rumble) continue;
        const uint16_t kind = get16le(payload);
        if (kind != 1 && kind != 2) continue;
        const size_t recordLen = kind == 1 ? 6 : 8;
        const size_t available = std::min<size_t>(get16le(payload + 2), length - 4);
        for (size_t at = 0; at + recordLen <= available; at += recordLen) {
            const uint8_t* rec = payload + 4 + at;
            const uint16_t pad = get16le(rec);
            if (pad >= 4) continue;
            Vibration v{};
            v.gamepadIndex = static_cast<uint8_t>(pad);
            v.leftMotor = motorPercent(get16le(rec + 2));
            v.rightMotor = motorPercent(get16le(rec + 4));
            if (kind == 2) v.durationMs = get16le(rec + 6);
            if (!v.durationMs && (v.leftMotor || v.rightMotor)) v.durationMs = 1000;
            rumble(v);
        }
    }
}

}  // namespace xc::stream
