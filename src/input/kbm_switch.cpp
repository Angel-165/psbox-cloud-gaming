// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// USB and Bluetooth keyboards and mice on Nintendo Switch via libnx HID APIs.
// Reports Windows virtual-key codes and relative mouse deltas compatible with
// Xbox Cloud Gaming and GeForce NOW native mouse & keyboard streaming.
#include <switch.h>

#include <algorithm>
#include <cstdint>
#include <vector>

#include "input/input_ext.h"
#include "input/kbm.h"
#include "util/log.h"

namespace xc::input {

namespace {

bool g_inited = false;
bool g_kbSeen = false;
bool g_mouseSeen = false;
bool g_kbLoggedFirst = false;
bool g_mouseLoggedFirst = false;
bool g_hasPrevMousePos = false;
int32_t g_prevMouseX = 0;
int32_t g_prevMouseY = 0;
uint64_t g_lastKbSample = 0;
uint64_t g_lastMouseSample = 0;
uint8_t g_prevMouseButtons = 0;
std::vector<uint8_t> g_held;

}  // namespace

bool kbmInit(int32_t) {
    if (!g_inited) {
        hidInitializeKeyboard();
        hidInitializeMouse();
        g_kbSeen = false;
        g_mouseSeen = false;
        g_kbLoggedFirst = false;
        g_mouseLoggedFirst = false;
        g_hasPrevMousePos = false;
        g_prevMouseX = 0;
        g_prevMouseY = 0;
        g_lastKbSample = 0;
        g_lastMouseSample = 0;
        g_prevMouseButtons = 0;
        g_held.clear();
        g_inited = true;
        XC_LOGI("switch kbm: libnx keyboard & mouse initialized");
    }
    return true;
}

void kbmSetCaptured(bool) {}

KbmInput kbmPoll() {
    KbmInput out;
    if (!g_inited) return out;

    // Keyboard: libnx returns states newest-first (kbStates[0] is latest).
    HidKeyboardState kbStates[16]{};
    const size_t nKb = hidGetKeyboardStates(kbStates, 16);
    if (nKb > 0) {
        const HidKeyboardState& st = kbStates[0];
        const bool anyKey = st.keys[0] != 0 || st.keys[1] != 0 || st.keys[2] != 0 || st.keys[3] != 0;
        if (st.sampling_number > 0 || anyKey || st.modifiers != 0) {
            g_kbSeen = true;
            if (!g_kbLoggedFirst && (anyKey || st.modifiers != 0)) {
                g_kbLoggedFirst = true;
                XC_LOGI("switch kbm: first keyboard input (sample=%llu mods=0x%llx)",
                        static_cast<unsigned long long>(st.sampling_number),
                        static_cast<unsigned long long>(st.modifiers));
            }
        }
        out.keyboard = g_kbSeen;

        if (st.sampling_number != g_lastKbSample) {
            g_lastKbSample = st.sampling_number;
            std::vector<uint8_t> nowHeld;
            nowHeld.reserve(16);

            for (uint32_t u = 0; u < 256; ++u) {
                if ((st.keys[u >> 6] & (1ULL << (u & 63))) == 0) continue;
                const uint8_t vk = (u >= 224 && u <= 231)
                                       ? modifierVk(static_cast<int>(u - 224))
                                       : hidToVk(static_cast<uint16_t>(u));
                if (vk != 0) nowHeld.push_back(vk);
            }

            // Fallback in case a backend/emulator sets modifier bits without keys[3].
            if (st.modifiers & HidKeyboardModifier_Control) nowHeld.push_back(0x11);
            if (st.modifiers & HidKeyboardModifier_Shift) nowHeld.push_back(0x10);
            if (st.modifiers & (HidKeyboardModifier_LeftAlt | HidKeyboardModifier_RightAlt)) nowHeld.push_back(0x12);
            if (st.modifiers & HidKeyboardModifier_Gui) nowHeld.push_back(0x5B);

            std::sort(nowHeld.begin(), nowHeld.end());
            nowHeld.erase(std::unique(nowHeld.begin(), nowHeld.end()), nowHeld.end());

            for (uint8_t vk : g_held) {
                if (!std::binary_search(nowHeld.begin(), nowHeld.end(), vk)) out.keys.push_back({vk, false});
            }
            for (uint8_t vk : nowHeld) {
                if (!std::binary_search(g_held.begin(), g_held.end(), vk)) out.keys.push_back({vk, true});
            }
            g_held = std::move(nowHeld);
        }
        out.held = g_held;
    }

    // Mouse: libnx returns states newest-first; accumulate unseen deltas so no motion is lost.
    HidMouseState mStates[16]{};
    const size_t nM = hidGetMouseStates(mStates, 16);
    if (nM > 0) {
        const HidMouseState& newest = mStates[0];
        const bool hasActivity = newest.delta_x != 0 || newest.delta_y != 0 || newest.wheel_delta_y != 0 ||
                                 newest.buttons != 0 ||
                                 (g_hasPrevMousePos && (newest.x != g_prevMouseX || newest.y != g_prevMouseY));
        if ((newest.attributes & HidMouseAttribute_IsConnected) != 0 ||
            (newest.sampling_number > 0 && hasActivity)) {
            g_mouseSeen = true;
        }
        const bool connected = g_mouseSeen || ((newest.attributes & HidMouseAttribute_IsConnected) != 0);
        out.mouse = connected;

        if (g_lastMouseSample == 0) {
            if (connected) {
                out.dx = newest.delta_x;
                out.dy = newest.delta_y;
                out.wheel = newest.wheel_delta_y;
            }
            g_lastMouseSample = newest.sampling_number;
        } else {
            for (size_t i = 0; i < nM; ++i) {
                if (mStates[i].sampling_number <= g_lastMouseSample) break;
                if (connected) {
                    out.dx += mStates[i].delta_x;
                    out.dy += mStates[i].delta_y;
                    out.wheel += mStates[i].wheel_delta_y;
                }
            }
            if (newest.sampling_number > g_lastMouseSample) g_lastMouseSample = newest.sampling_number;
        }
        if (connected && out.dx == 0 && out.dy == 0 && g_hasPrevMousePos &&
            (newest.x != g_prevMouseX || newest.y != g_prevMouseY)) {
            out.dx = newest.x - g_prevMouseX;
            out.dy = newest.y - g_prevMouseY;
        }
        if (newest.sampling_number > 0) {
            g_prevMouseX = newest.x;
            g_prevMouseY = newest.y;
            g_hasPrevMousePos = true;
        }
        if (!g_mouseLoggedFirst && hasActivity) {
            g_mouseLoggedFirst = true;
            XC_LOGI("switch kbm: first mouse input (attrs=0x%x pos=%d,%d delta=%d,%d btns=0x%x)",
                    static_cast<unsigned>(newest.attributes), newest.x, newest.y,
                    newest.delta_x, newest.delta_y, static_cast<unsigned>(newest.buttons));
        }

        // Map buttons carefully: libnx swaps Forward (BIT(3)) and Back (BIT(4))
        // relative to KbmInput::buttons (bit 3 = Back, bit 4 = Forward).
        uint8_t btns = 0;
        if (connected) {
            if (newest.buttons & HidMouseButton_Left) btns |= 1;
            if (newest.buttons & HidMouseButton_Right) btns |= 2;
            if (newest.buttons & HidMouseButton_Middle) btns |= 4;
            if (newest.buttons & HidMouseButton_Back) btns |= 8;
            if (newest.buttons & HidMouseButton_Forward) btns |= 16;
        } else {
            out.dx = 0;
            out.dy = 0;
            out.wheel = 0;
        }
        out.buttons = btns;
        out.moved = (out.dx != 0 || out.dy != 0 || out.wheel != 0 || out.buttons != g_prevMouseButtons);
        g_prevMouseButtons = out.buttons;
    }

    return out;
}

}  // namespace xc::input
