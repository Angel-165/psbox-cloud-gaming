// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#pragma once
#include <cstdint>

namespace xc::media {

enum class VideoCodec : uint8_t {
    H264 = 0,
    Hevc = 1,
};

inline const char* videoCodecName(VideoCodec codec) {
    return codec == VideoCodec::Hevc ? "H.265/HEVC" : "H.264";
}

}  // namespace xc::media
