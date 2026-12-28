// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Nintendo Switch controller backend using native libnx PadState & HD Rumble.
#include "input/controller.h"
#include "input/controller_backend.h"
#include "input/gyro.h"
#include "input/input_ext.h"
#include "util/log.h"

#include <switch.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>
#include <string>

namespace xc::input {

namespace {

constexpr int kSwitchMaxPads = 4;

struct SwitchSlot {
    PadState pad{};
    bool connected = false;
    HidVibrationDeviceHandle vibHandles[2]{};
    bool vibReady = false;
    HidSixAxisSensorHandle gyroHandles[2]{};
    int gyroHandleCount = 0;
    HidNpadStyleTag gyroStyle = static_cast<HidNpadStyleTag>(0);
    bool gyroStarted = false;
    std::string name;
};

std::mutex g_mutex;
bool g_inited = false;
std::array<SwitchSlot, kSwitchMaxPads> g_slots{};

constexpr HidNpadIdType kPadIds[kSwitchMaxPads] = {
    HidNpadIdType_No1,
    HidNpadIdType_No2,
    HidNpadIdType_No3,
    HidNpadIdType_No4,
};

float normStick(s32 raw) {
    return std::clamp(static_cast<float>(raw) / 32767.0f, -1.0f, 1.0f);
}

void initVibration(int slot) {
    SwitchSlot& s = g_slots[slot];
    if (s.vibReady) return;
    HidNpadStyleTag style = (slot == 0 && (padGetStyleSet(&s.pad) & HidNpadStyleTag_NpadHandheld))
                                ? HidNpadStyleTag_NpadHandheld
                                : HidNpadStyleTag_NpadFullKey;
    const Result rc = hidInitializeVibrationDevices(
        s.vibHandles, 2, slot == 0 && style == HidNpadStyleTag_NpadHandheld ? HidNpadIdType_Handheld : kPadIds[slot],
        style);
    if (R_SUCCEEDED(rc)) {
        s.vibReady = true;
    }
}

void stopGyroLocked(SwitchSlot& s) {
    if (!s.gyroStarted) return;
    for (int i = 0; i < s.gyroHandleCount; ++i) {
        hidStopSixAxisSensor(s.gyroHandles[i]);
    }
    s.gyroStarted = false;
    s.gyroHandleCount = 0;
    s.gyroStyle = static_cast<HidNpadStyleTag>(0);
}

void syncGyroLocked(int slot) {
    SwitchSlot& s = g_slots[slot];
    const u32 styleSet = padGetStyleSet(&s.pad);
    HidNpadStyleTag style = static_cast<HidNpadStyleTag>(0);
    HidNpadIdType id = kPadIds[slot];
    int count = 0;
    if (slot == 0 && (styleSet & HidNpadStyleTag_NpadHandheld)) {
        style = HidNpadStyleTag_NpadHandheld;
        id = HidNpadIdType_Handheld;
        count = 1;
    } else if (styleSet & HidNpadStyleTag_NpadFullKey) {
        style = HidNpadStyleTag_NpadFullKey;
        id = kPadIds[slot];
        count = 1;
    } else if (styleSet & HidNpadStyleTag_NpadJoyDual) {
        style = HidNpadStyleTag_NpadJoyDual;
        id = kPadIds[slot];
        count = 2;
    } else if (styleSet & HidNpadStyleTag_NpadJoyLeft) {
        style = HidNpadStyleTag_NpadJoyLeft;
        id = kPadIds[slot];
        count = 1;
    } else if (styleSet & HidNpadStyleTag_NpadJoyRight) {
        style = HidNpadStyleTag_NpadJoyRight;
        id = kPadIds[slot];
        count = 1;
    } else {
        stopGyroLocked(s);
        return;
    }
    if (s.gyroStarted && s.gyroStyle == style) return;
    stopGyroLocked(s);
    const Result rc = hidGetSixAxisSensorHandles(s.gyroHandles, count, id, style);
    if (R_SUCCEEDED(rc)) {
        bool ok = true;
        for (int i = 0; i < count; ++i) {
            if (R_FAILED(hidStartSixAxisSensor(s.gyroHandles[i]))) ok = false;
        }
        if (ok) {
            s.gyroHandleCount = count;
            s.gyroStyle = style;
            s.gyroStarted = true;
            XC_LOGI("switch input: slot %d SixAxis started (style=0x%x handles=%d)",
                    slot, static_cast<unsigned>(style), count);
        } else {
            for (int i = 0; i < count; ++i) hidStopSixAxisSensor(s.gyroHandles[i]);
        }
    }
}

void updateConnectionLocked(int slot) {
    SwitchSlot& s = g_slots[slot];
    padUpdate(&s.pad);
    const bool nowConn = padIsConnected(&s.pad);
    if (nowConn && !s.connected) {
        s.connected = true;
        s.name = (slot == 0) ? "Switch Handheld / P1" : ("Switch Controller P" + std::to_string(slot + 1));
        initVibration(slot);
        syncGyroLocked(slot);
        slotOpened(slot);
        XC_LOGI("switch input: slot %d connected (%s)", slot, s.name.c_str());
    } else if (nowConn && s.connected) {
        syncGyroLocked(slot);
    } else if (!nowConn && s.connected) {
        stopGyroLocked(s);
        s.connected = false;
        s.vibReady = false;
        slotClosed(slot);
        XC_LOGI("switch input: slot %d disconnected", slot);
    }
}

}  // namespace

namespace backend {

bool padOpen(int slot) {
    if (slot < 0 || slot >= kSwitchMaxPads) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_inited) return false;
    updateConnectionLocked(slot);
    return g_slots[slot].connected;
}

bool readPad(int slot, RawPad& out) {
    out = {};
    if (slot < 0 || slot >= kSwitchMaxPads) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_inited) return false;
    updateConnectionLocked(slot);
    SwitchSlot& s = g_slots[slot];
    if (!s.connected) return false;

    const u64 held = padGetButtons(&s.pad);
    out.dpadUp = (held & HidNpadButton_Up) != 0;
    out.dpadDown = (held & HidNpadButton_Down) != 0;
    out.dpadLeft = (held & HidNpadButton_Left) != 0;
    out.dpadRight = (held & HidNpadButton_Right) != 0;

    // Nintendo Switch physical face layout (East A confirm, South B back, West Y, North X).
    out.btnA = (held & HidNpadButton_A) != 0;
    out.btnB = (held & HidNpadButton_B) != 0;
    out.btnX = (held & HidNpadButton_Y) != 0;
    out.btnY = (held & HidNpadButton_X) != 0;

    out.btnL1 = (held & HidNpadButton_L) != 0;
    out.btnR1 = (held & HidNpadButton_R) != 0;
    out.l2 = (held & HidNpadButton_ZL) ? 1.0f : 0.0f;
    out.r2 = (held & HidNpadButton_ZR) ? 1.0f : 0.0f;
    out.btnL3 = (held & HidNpadButton_StickL) != 0;
    out.btnR3 = (held & HidNpadButton_StickR) != 0;
    out.btnOptions = (held & HidNpadButton_Plus) != 0;
    out.btnTouchpad = (held & HidNpadButton_Minus) != 0;

    const HidAnalogStickState ls = padGetStickPos(&s.pad, 0);
    const HidAnalogStickState rs = padGetStickPos(&s.pad, 1);
    // libnx +Y is UP; PSBox RawPad +Y is DOWN.
    out.leftX = normStick(ls.x);
    out.leftY = -normStick(ls.y);
    out.rightX = normStick(rs.x);
    out.rightY = -normStick(rs.y);
    if (s.gyroStarted && s.gyroHandleCount > 0) {
        HidSixAxisSensorState st{};
        size_t n = 0;
        // For JoyDual (2 handles), prefer the right Joy-Con (index 1), falling back to index 0.
        if (s.gyroHandleCount == 2) {
            n = hidGetSixAxisSensorStates(s.gyroHandles[1], &st, 1);
            if (n == 0 || (st.attributes & HidSixAxisSensorAttribute_IsConnected) == 0) {
                n = hidGetSixAxisSensorStates(s.gyroHandles[0], &st, 1);
            }
        } else {
            n = hidGetSixAxisSensorStates(s.gyroHandles[0], &st, 1);
        }
        if (n > 0 && (st.attributes & HidSixAxisSensorAttribute_IsConnected) != 0) {
            const float angVel[3] = {st.angular_velocity.x, st.angular_velocity.y, st.angular_velocity.z};
            const float accel[3] = {st.acceleration.x, st.acceleration.y, st.acceleration.z};
            switchSixAxisToRawPad(angVel, accel, out.gyro, out.accel);
            out.hasAccel = true;
        }
    }
    return true;
}

void setMotors(int slot, uint8_t large, uint8_t small, uint32_t) {
    if (slot < 0 || slot >= kSwitchMaxPads) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    SwitchSlot& s = g_slots[slot];
    if (!s.connected || !s.vibReady) return;
    HidVibrationValue vals[2]{};
    const float ampLow = static_cast<float>(large) / 255.0f;
    const float ampHigh = static_cast<float>(small) / 255.0f;
    vals[0].amp_low = ampLow;
    vals[0].freq_low = 160.0f;
    vals[0].amp_high = ampHigh;
    vals[0].freq_high = 320.0f;
    vals[1] = vals[0];
    hidSendVibrationValues(s.vibHandles, vals, 2);
}

TriggerStyle triggerStyle(int) { return TriggerStyle::None; }
int setTriggerEffects(int, const TriggerCommand*) { return -1; }
void setTriggerMotors(int, uint8_t, uint8_t, uint32_t) {}
void setLight(int, uint8_t, uint8_t, uint8_t) {}
void resetLight(int) {}
bool readDeviceMotion(RawPad&) { return false; }

}  // namespace backend

bool init() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_inited) return true;
    padConfigureInput(kSwitchMaxPads, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&g_slots[0].pad);
    for (int i = 1; i < kSwitchMaxPads; ++i) {
        padInitialize(&g_slots[i].pad, kPadIds[i]);
    }
    g_inited = true;
    for (int i = 0; i < kSwitchMaxPads; ++i) {
        updateConnectionLocked(i);
    }
    XC_LOGI("switch input: initialized (%d slots)", kSwitchMaxPads);
    return true;
}

void shutdown() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_inited) return;
    for (int i = 0; i < kSwitchMaxPads; ++i) {
        if (g_slots[i].connected) {
            stopGyroLocked(g_slots[i]);
            if (g_slots[i].vibReady) {
                HidVibrationValue zero[2]{};
                hidSendVibrationValues(g_slots[i].vibHandles, zero, 2);
            }
            slotClosed(i);
        }
        g_slots[i] = {};
    }
    g_inited = false;
}

void setSensorsActive(bool) {}

bool poll(ControllerState& out) { return pollPad(0, out); }

void refreshPads() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_inited) return;
    for (int i = 0; i < kSwitchMaxPads; ++i) {
        updateConnectionLocked(i);
    }
}

std::string padUserName(int) { return {}; }

std::string padDeviceName(int slot) {
    if (slot < 0 || slot >= kSwitchMaxPads) return {};
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_slots[slot].name;
}

int32_t padUserId(int) { return -1; }
void setEmbeddedMicActive(bool, int) {}

PadCaps padCaps(int slot) {
    PadCaps c{};
    if (slot >= 0 && slot < kSwitchMaxPads) {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_slots[slot].connected) {
            c.kind = PadKind::Switch;
            c.rumble = g_slots[slot].vibReady;
            c.gyro = g_slots[slot].gyroStarted;
        }
    }
    return c;
}

PadCaps anyPadCaps() {
    PadCaps c{};
    for (int i = 0; i < kSwitchMaxPads; ++i) {
        const PadCaps p = padCaps(i);
        if (p.kind != PadKind::None && c.kind == PadKind::None) {
            c.kind = p.kind;
        }
        c.rumble |= p.rumble;
        c.gyro |= p.gyro;
    }
    return c;
}

}  // namespace xc::input
