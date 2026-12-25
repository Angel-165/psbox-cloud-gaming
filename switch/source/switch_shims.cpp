// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Minimal platform shims allowing the Nintendo Switch prototype (.nro) to reuse
// PSBox's portable UI modules (Canvas, Font, strings, pad_icons) under libnx.

#include "platform/platform.h"
#include "ui/image_cache.h"
#include "ui/svg_icon.h"
#include "util/log.h"

#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <sstream>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include "stb_image.h"

namespace xc::platform {

bool readFile(const std::string& path, std::string& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    out = oss.str();
    return true;
}

}  // namespace xc::platform

namespace xc::log {

static Level g_level = Level::Info;

void setLevel(Level level) { g_level = level; }
void flush() { std::fflush(stderr); }

void write(Level level, const char* fmt, ...) {
    if (static_cast<int>(level) < static_cast<int>(g_level)) return;
    va_list args;
    va_start(args, fmt);
    std::vfprintf(stderr, fmt, args);
    std::fputc('\n', stderr);
    va_end(args);
}

}  // namespace xc::log

namespace xc::ui {

bool decodeImage(const std::string& bytes, Image& out) {
    out = Image{};
    if (bytes.empty()) return false;
    int w = 0, h = 0, comp = 0;
    unsigned char* raw = stbi_load_from_memory(
        reinterpret_cast<const stbi_uc*>(bytes.data()),
        static_cast<int>(bytes.size()), &w, &h, &comp, 4);
    if (!raw || w <= 0 || h <= 0) {
        if (raw) stbi_image_free(raw);
        return false;
    }
    out.w = w;
    out.h = h;
    out.opaque = true;
    out.px.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
    for (size_t i = 0; i < out.px.size(); ++i) {
        const unsigned char r = raw[i * 4 + 0];
        const unsigned char g = raw[i * 4 + 1];
        const unsigned char b = raw[i * 4 + 2];
        const unsigned char a = raw[i * 4 + 3];
        if (a < 255) out.opaque = false;
        out.px[i] = rgba(r, g, b, a);
    }
    stbi_image_free(raw);
    return true;
}

bool drawSvgIcon(Canvas&, SvgIcon, int, int, int, Color) {
    return false;
}

}  // namespace xc::ui
