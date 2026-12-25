// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// PSBox Nintendo Switch homebrew prototype (.nro) built with devkitA64 + libnx.
// Reuses PSBox's real portable UI renderer (Canvas, Font, i18n strings incl. Korean,
// PixelLab store/UI/pad/kbm icons) with native Joy-Con / Pro Controller / Touch input.

#include <switch.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "ui/canvas.h"
#include "ui/font.h"
#include "ui/image_cache.h"
#include "ui/pad_icons.h"
#include "ui/strings.h"

extern const unsigned char xc_icon_star_png[];
extern const std::size_t xc_icon_star_png_size;
extern const unsigned char xc_icon_gear_png[];
extern const std::size_t xc_icon_gear_png_size;
extern const unsigned char xc_icon_store_steam_png[];
extern const std::size_t xc_icon_store_steam_png_size;
extern const unsigned char xc_icon_store_xbox_png[];
extern const std::size_t xc_icon_store_xbox_png_size;
extern const unsigned char xc_icon_store_epic_png[];
extern const std::size_t xc_icon_store_epic_png_size;
extern const unsigned char xc_icon_store_gog_png[];
extern const std::size_t xc_icon_store_gog_png_size;

namespace {

constexpr int kScreenW = 1280;
constexpr int kScreenH = 720;

xc::ui::Image loadEmbeddedPng(const unsigned char* data, std::size_t size) {
    xc::ui::Image img;
    if (data && size > 1) {
        std::string bytes(reinterpret_cast<const char*>(data), size - 1);
        xc::ui::decodeImage(bytes, img);
    }
    return img;
}

xc::ui::Image scaleNearest(const xc::ui::Image& src, int dstH) {
    xc::ui::Image out;
    if (src.w <= 0 || src.h <= 0 || dstH <= 0) return out;
    const int dstW = std::max(1, (src.w * dstH) / src.h);
    out.w = dstW;
    out.h = dstH;
    out.opaque = src.opaque;
    out.px.resize(static_cast<size_t>(dstW) * static_cast<size_t>(dstH), 0);
    for (int y = 0; y < dstH; ++y) {
        const int sy = (y * src.h) / dstH;
        for (int x = 0; x < dstW; ++x) {
            const int sx = (x * src.w) / dstW;
            out.px[static_cast<size_t>(y) * static_cast<size_t>(dstW) + static_cast<size_t>(x)] =
                src.px[static_cast<size_t>(sy) * static_cast<size_t>(src.w) + static_cast<size_t>(sx)];
        }
    }
    return out;
}

void drawStoreChip(xc::ui::Canvas& c, const xc::ui::Font& font, int x, int y, int h,
                   const xc::ui::Image& icon, const char* label, xc::ui::Color bg, xc::ui::Color border) {
    const int tw = font.measure(label, 16);
    const int w = 10 + icon.w + 8 + tw + 14;
    c.fillRect({x, y, w, h}, bg, 8);
    c.strokeRect({x, y, w, h}, border, 1, 8);
    if (icon.w > 0 && icon.h > 0) {
        c.drawImage(icon, x + 8, y + (h - icon.h) / 2);
    }
    font.draw(c, label, x + 10 + icon.w + 6, font.centeredY(y, h, 16), 16, xc::ui::rgba(241, 245, 249));
}

}  // namespace

int main(int, char**) {
    // Initialize RomFS for optional Korean Hangul fallback font.
    const Result rcRomfs = romfsInit();

    NWindow* win = nwindowGetDefault();
    Framebuffer fb;
    framebufferCreate(&fb, win, kScreenW, kScreenH, PIXEL_FORMAT_RGBA_8888, 2);
    framebufferMakeLinear(&fb);

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    hidInitializeTouchScreen();

    xc::ui::Fonts fonts;
    fonts.load("romfs:/fonts");
    if (R_SUCCEEDED(rcRomfs)) {
        fonts.cjkFallback.load("romfs:/fonts/NanumGothic-Regular.ttf");
        if (fonts.cjkFallback.loaded()) {
            fonts.regular.setFallback(&fonts.cjkFallback);
            fonts.semibold.setFallback(&fonts.cjkFallback);
            fonts.bold.setFallback(&fonts.cjkFallback);
        }
    }

    const auto starIcon = scaleNearest(loadEmbeddedPng(xc_icon_star_png, xc_icon_star_png_size), 28);
    const auto gearIcon = scaleNearest(loadEmbeddedPng(xc_icon_gear_png, xc_icon_gear_png_size), 28);
    const auto steamIcon = scaleNearest(loadEmbeddedPng(xc_icon_store_steam_png, xc_icon_store_steam_png_size), 24);
    const auto xboxIcon = scaleNearest(loadEmbeddedPng(xc_icon_store_xbox_png, xc_icon_store_xbox_png_size), 24);
    const auto epicIcon = scaleNearest(loadEmbeddedPng(xc_icon_store_epic_png, xc_icon_store_epic_png_size), 24);
    const auto gogIcon = scaleNearest(loadEmbeddedPng(xc_icon_store_gog_png, xc_icon_store_gog_png_size), 24);

    xc::ui::Canvas canvas(kScreenW, kScreenH, xc::ui::rgba(11, 15, 24));
    xc::ui::setLanguage(xc::ui::Language::PortugueseBR);

    int activeTab = 0;  // 0=Xbox Cloud, 1=GeForce NOW, 2=PSBox Loft
    int activeCard = 0;
    uint32_t frame = 0;
    std::string lastInput = "Ready — press buttons or touch screen";
    int touchX = -1, touchY = -1;

    struct CardInfo {
        const char* title;
        const char* subtitle;
        xc::ui::Color accent;
    };
    const CardInfo tabCards[3][3] = {
        {
            {"Halo Infinite", "Xbox Cloud Gaming", xc::ui::rgba(16, 124, 16)},
            {"Forza Horizon 5", "Xbox Cloud Gaming", xc::ui::rgba(22, 163, 74)},
            {"Sea of Thieves", "Xbox Cloud Gaming", xc::ui::rgba(15, 118, 110)},
        },
        {
            {"The Forest", "GeForce NOW • Steam", xc::ui::rgba(102, 192, 244)},
            {"Cyberpunk 2077", "GeForce NOW • GOG", xc::ui::rgba(192, 132, 252)},
            {"Alan Wake 2", "GeForce NOW • Epic", xc::ui::rgba(148, 163, 184)},
        },
        {
            {"PSBox Loft", "Multiplayer Hub (10p)", xc::ui::rgba(99, 102, 241)},
            {"PSBox Kart", "Versus Local & Online", xc::ui::rgba(234, 88, 12)},
            {"PSBox TCG", "Set #01 • 7 Idiomas", xc::ui::rgba(168, 85, 247)},
        },
    };

    while (appletMainLoop()) {
        padUpdate(&pad);
        const u64 kDown = padGetButtonsDown(&pad);
        if (kDown & HidNpadButton_Plus) break;

        if (kDown & (HidNpadButton_R | HidNpadButton_ZR)) {
            activeTab = (activeTab + 1) % 3;
            lastInput = "R / ZR: next tab";
        }
        if (kDown & (HidNpadButton_L | HidNpadButton_ZL)) {
            activeTab = (activeTab + 2) % 3;
            lastInput = "L / ZL: prev tab";
        }
        if (kDown & (HidNpadButton_Left | HidNpadButton_StickLLeft)) {
            activeCard = (activeCard + 2) % 3;
            lastInput = "D-Pad Left";
        }
        if (kDown & (HidNpadButton_Right | HidNpadButton_StickLRight)) {
            activeCard = (activeCard + 1) % 3;
            lastInput = "D-Pad Right";
        }
        if (kDown & HidNpadButton_Y) {
            const int next = (static_cast<int>(xc::ui::language()) + 1) % static_cast<int>(xc::ui::Language::Count);
            xc::ui::setLanguage(static_cast<xc::ui::Language>(next));
            lastInput = std::string("Y: language -> ") + xc::ui::languageName(xc::ui::language());
        }
        if (kDown & HidNpadButton_A) lastInput = "A: Confirm selected item";
        if (kDown & HidNpadButton_B) lastInput = "B: Back";
        if (kDown & HidNpadButton_X) lastInput = "X: Details / Options";

        HidTouchScreenState touch{};
        if (hidGetTouchScreenStates(&touch, 1) > 0 && touch.count > 0) {
            touchX = static_cast<int>(touch.touches[0].x);
            touchY = static_cast<int>(touch.touches[0].y);
            lastInput = "Touch: " + std::to_string(touchX) + ", " + std::to_string(touchY);
            if (touchY >= 100 && touchY <= 156) {
                if (touchX >= 48 && touchX < 280) activeTab = 0;
                else if (touchX >= 290 && touchX < 520) activeTab = 1;
                else if (touchX >= 530 && touchX < 760) activeTab = 2;
            }
        } else {
            touchX = -1;
            touchY = -1;
        }

        // Render frame using PSBox Software Canvas.
        canvas.gradientV({0, 0, kScreenW, kScreenH}, xc::ui::rgba(13, 18, 30), xc::ui::rgba(7, 10, 18));

        // Top bar
        canvas.fillRect({0, 0, kScreenW, 84}, xc::ui::rgba(15, 23, 42, 220));
        canvas.fillRect({0, 83, kScreenW, 1}, xc::ui::rgba(51, 65, 85, 180));
        fonts.bold.draw(canvas, "PSBox", 48, fonts.bold.centeredY(0, 84, 34), 34, xc::ui::rgba(255, 255, 255));
        fonts.semibold.draw(canvas, "Nintendo Switch Prototype • v2.0.0", 168,
                            fonts.semibold.centeredY(0, 84, 20), 20, xc::ui::rgba(148, 163, 184));

        // Right-aligned language pill + star/gear icons
        const std::string langLabel = xc::ui::languageName(xc::ui::language());
        const int lw = fonts.bold.measure(langLabel, 18) + 28;
        canvas.fillRect({kScreenW - 48 - lw - 96, 22, lw, 40}, xc::ui::rgba(30, 41, 59), 20);
        canvas.strokeRect({kScreenW - 48 - lw - 96, 22, lw, 40}, xc::ui::rgba(100, 116, 139), 1, 20);
        fonts.bold.draw(canvas, langLabel, kScreenW - 48 - lw - 96 + 14,
                        fonts.bold.centeredY(22, 40, 18), 18, xc::ui::rgba(226, 232, 240));
        if (starIcon.w > 0) canvas.drawImage(starIcon, kScreenW - 48 - 76, 28);
        if (gearIcon.w > 0) canvas.drawImage(gearIcon, kScreenW - 48 - 36, 28);

        // Master tabs
        const char* tabLabels[3] = {"Xbox Cloud", "GeForce NOW", "PSBox Loft"};
        for (int i = 0; i < 3; ++i) {
            const int tx = 48 + i * 240;
            const bool sel = (i == activeTab);
            canvas.fillRect({tx, 108, 224, 48},
                            sel ? xc::ui::rgba(37, 99, 235) : xc::ui::rgba(30, 41, 59, 190), 24);
            if (sel) canvas.strokeRect({tx, 108, 224, 48}, xc::ui::rgba(147, 197, 253), 2, 24);
            const int tw = fonts.bold.measure(tabLabels[i], 20);
            fonts.bold.draw(canvas, tabLabels[i], tx + (224 - tw) / 2,
                            fonts.bold.centeredY(108, 48, 20), 20, xc::ui::rgba(255, 255, 255));
        }

        // Game / Hub cards
        for (int i = 0; i < 3; ++i) {
            const int cx = 48 + i * 400;
            const int cy = 196;
            const int cw = 376;
            const int ch = 264;
            const bool sel = (i == activeCard);
            const auto& card = tabCards[activeTab][i];
            canvas.fillRect({cx, cy, cw, ch}, xc::ui::rgba(18, 25, 38), 16);
            canvas.gradientV({cx + 2, cy + 2, cw - 4, 150}, card.accent, xc::ui::rgba(18, 25, 38));
            canvas.strokeRect({cx, cy, cw, ch},
                              sel ? xc::ui::rgba(255, 255, 255) : xc::ui::rgba(51, 65, 85), sel ? 3 : 1, 16);
            fonts.bold.drawTruncated(canvas, card.title, cx + 22, cy + 166, 26, cw - 44, xc::ui::rgba(255, 255, 255));
            fonts.regular.drawTruncated(canvas, card.subtitle, cx + 22, cy + 206, 18, cw - 44, xc::ui::rgba(148, 163, 184));
        }

        // Store badges showcase row
        int bx = 48;
        drawStoreChip(canvas, fonts.bold, bx, 496, 40, steamIcon, "Steam", xc::ui::rgba(23, 38, 62), xc::ui::rgba(102, 192, 244));
        bx += 126;
        drawStoreChip(canvas, fonts.bold, bx, 496, 40, xboxIcon, "Xbox", xc::ui::rgba(12, 42, 20), xc::ui::rgba(74, 222, 128));
        bx += 116;
        drawStoreChip(canvas, fonts.bold, bx, 496, 40, epicIcon, "Epic", xc::ui::rgba(28, 28, 32), xc::ui::rgba(226, 232, 240));
        bx += 112;
        drawStoreChip(canvas, fonts.bold, bx, 496, 40, gogIcon, "GOG", xc::ui::rgba(58, 24, 72), xc::ui::rgba(192, 132, 252));

        // Status / Live input banner (localized sample string + live controls)
        const std::string localizedHint = xc::ui::tr(xc::ui::Str::Select);
        canvas.fillRect({48, 560, kScreenW - 96, 48}, xc::ui::rgba(15, 23, 42, 220), 10);
        canvas.strokeRect({48, 560, kScreenW - 96, 48}, xc::ui::rgba(51, 65, 85), 1, 10);
        fonts.semibold.drawTruncated(canvas,
                                     "Input: " + lastInput + "   |   " + localizedHint +
                                         "   |   Frame " + std::to_string(frame),
                                     66, fonts.semibold.centeredY(560, 48, 18), 18, kScreenW - 132,
                                     xc::ui::rgba(203, 213, 225));

        // Bottom bar: PixelLab player-colored controller + KBM icons & hints
        xc::ui::PadSlots slots{};
        slots[0] = {true, "P1", false, xc::ui::PadDevice::Gamepad};
        slots[1] = {false, "P2", false, xc::ui::PadDevice::Gamepad};
        slots[2] = {false, "KBM", true, xc::ui::PadDevice::Keyboard};
        slots[3] = {false, "P4", false, xc::ui::PadDevice::Gamepad};
        xc::ui::drawPadRow(canvas, fonts.bold, 48, 632, 48, 16, slots, xc::ui::rgba(7, 10, 18), nullptr);

        const char* footer = "[L/R] Aba   [<-/->] Card   [Y] Idioma   [+] Sair";
        const int fw = fonts.semibold.measure(footer, 18);
        fonts.semibold.draw(canvas, footer, kScreenW - 48 - fw, 652, 18, xc::ui::rgba(148, 163, 184));

        if (touchX >= 0 && touchY >= 0) {
            canvas.fillCircle(static_cast<float>(touchX), static_cast<float>(touchY), 16.0f,
                              xc::ui::rgba(56, 189, 248, 120));
            canvas.strokeCircle(static_cast<float>(touchX), static_cast<float>(touchY), 16.0f, 2.0f,
                                xc::ui::rgba(255, 255, 255));
        }

        // Present to Switch linear RGBA8888 framebuffer.
        u32 stride = 0;
        u32* outBuf = static_cast<u32*>(framebufferBegin(&fb, &stride));
        const u32* srcPx = canvas.data();
        const u32 stridePx = stride / sizeof(u32);
        for (int y = 0; y < kScreenH; ++y) {
            std::memcpy(outBuf + static_cast<size_t>(y) * stridePx,
                        srcPx + static_cast<size_t>(y) * kScreenW,
                        kScreenW * sizeof(u32));
        }
        framebufferEnd(&fb);
        ++frame;
    }

    framebufferClose(&fb);
    if (R_SUCCEEDED(rcRomfs)) romfsExit();
    return 0;
}
