// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Pure C++ USB HID 1.11 mouse report descriptor & packet parser.
// Supports boot/generic 8-bit mice, 16-bit gaming mice, and multi-report
// receivers (e.g. Logitech Unifying 12-bit packed X/Y).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace xc::input {

struct HidMouseLayout {
    bool valid = false;
    bool usesReportId = false;
    uint8_t reportId = 0;
    uint16_t xBitOffset = 0;
    uint8_t xBitSize = 0;
    bool xSigned = true;
    uint16_t yBitOffset = 0;
    uint8_t yBitSize = 0;
    bool ySigned = true;
    uint16_t wheelBitOffset = 0;
    uint8_t wheelBitSize = 0;
    bool wheelSigned = true;
    uint8_t buttonCount = 0;
    uint16_t buttonBitOffset[5] = {};  // bits 0..4 => L, R, M, Back/X1, Forward/X2
    bool hasButton[5] = {};
};

struct HidMouseSample {
    int32_t dx = 0;
    int32_t dy = 0;
    int32_t wheel = 0;
    uint8_t buttons = 0;  // KbmInput::buttons bitmask (1=L, 2=R, 4=M, 8=Back, 16=Forward)
};

namespace hid_mouse_detail {

inline uint32_t readUnsignedLe(const uint8_t* p, size_t n) {
    uint32_t v = 0;
    for (size_t i = 0; i < n; ++i) {
        v |= static_cast<uint32_t>(p[i]) << (i * 8u);
    }
    return v;
}

inline int32_t readSignedLe(const uint8_t* p, size_t n) {
    if (n == 0) return 0;
    uint32_t v = readUnsignedLe(p, n);
    if (n < 4) {
        const uint32_t signBit = 1u << (n * 8u - 1u);
        if (v & signBit) v |= ~((signBit << 1u) - 1u);
    }
    return static_cast<int32_t>(v);
}

inline int32_t readHidBits(const uint8_t* data, size_t len, uint32_t bitOff, uint8_t bitSize, bool isSigned) {
    if (bitSize == 0 || bitSize > 32) return 0;
    const size_t totalBits = len * 8u;
    if (static_cast<size_t>(bitOff) + bitSize > totalBits) return 0;
    uint32_t val = 0;
    for (uint8_t i = 0; i < bitSize; ++i) {
        const size_t absBit = static_cast<size_t>(bitOff) + i;
        const uint8_t byte = data[absBit >> 3u];
        const uint8_t bit = static_cast<uint8_t>((byte >> (absBit & 7u)) & 1u);
        val |= static_cast<uint32_t>(bit) << i;
    }
    if (isSigned && bitSize < 32) {
        const uint32_t signBit = 1u << (bitSize - 1u);
        if (val & signBit) val |= ~((signBit << 1u) - 1u);
    }
    return static_cast<int32_t>(val);
}

struct GlobalState {
    uint16_t usagePage = 0;
    int32_t logicalMin = 0;
    int32_t logicalMax = 0;
    uint32_t reportSize = 0;
    uint32_t reportCount = 0;
    uint8_t reportId = 0;
};

struct Candidate {
    HidMouseLayout layout{};
    bool inMouseCollection = false;
};

}  // namespace hid_mouse_detail

inline bool parseHidMouseDescriptor(const uint8_t* desc, size_t len, HidMouseLayout& out) {
    out = {};
    if (!desc || len == 0) return false;

    using namespace hid_mouse_detail;

    GlobalState global{};
    std::vector<GlobalState> stack;
    stack.reserve(16);

    std::vector<uint32_t> localUsages;
    bool hasUsageMin = false;
    bool hasUsageMax = false;
    uint32_t usageMin = 0;
    uint32_t usageMax = 0;

    int collectionDepth = 0;
    int mouseCollectionDepth = -1;
    bool anyReportId = false;

    std::array<uint32_t, 256> bitOffsets{};
    std::array<Candidate, 256> candidates{};
    for (size_t i = 0; i < 256; ++i) {
        candidates[i].layout.reportId = static_cast<uint8_t>(i);
    }

    auto resolveUsage = [&](uint32_t k, uint16_t& pageOut, uint16_t& usageOut) -> bool {
        uint32_t raw = 0;
        bool hasRaw = false;
        if (!localUsages.empty()) {
            const size_t idx = (k < localUsages.size()) ? k : (localUsages.size() - 1u);
            raw = localUsages[idx];
            hasRaw = true;
        } else if (hasUsageMin && hasUsageMax && usageMax >= usageMin) {
            const uint32_t span = usageMax - usageMin;
            raw = usageMin + (k <= span ? k : span);
            hasRaw = true;
        }
        if (!hasRaw) return false;
        if (raw > 0xFFFFu) {
            pageOut = static_cast<uint16_t>((raw >> 16u) & 0xFFFFu);
            usageOut = static_cast<uint16_t>(raw & 0xFFFFu);
        } else {
            pageOut = global.usagePage;
            usageOut = static_cast<uint16_t>(raw & 0xFFFFu);
        }
        return true;
    };

    auto clearLocal = [&]() {
        localUsages.clear();
        hasUsageMin = false;
        hasUsageMax = false;
        usageMin = 0;
        usageMax = 0;
    };

    size_t pos = 0;
    while (pos < len) {
        const uint8_t prefix = desc[pos++];
        if (prefix == 0xFE) {
            // Long item: data size, tag, then payload bytes.
            if (pos + 2 > len) return false;
            const uint8_t dataSize = desc[pos];
            pos += 2;
            if (pos + dataSize > len) return false;
            pos += dataSize;
            continue;
        }

        const uint8_t sizeCode = prefix & 0x03u;
        const size_t dataSize = (sizeCode == 3u) ? 4u : sizeCode;
        const uint8_t type = (prefix >> 2u) & 0x03u;
        const uint8_t tag = (prefix >> 4u) & 0x0Fu;

        if (pos + dataSize > len) return false;
        const uint8_t* data = desc + pos;
        pos += dataSize;

        if (type == 1u) {
            // Global item
            switch (tag) {
                case 0x0: global.usagePage = static_cast<uint16_t>(readUnsignedLe(data, dataSize)); break;
                case 0x1: global.logicalMin = readSignedLe(data, dataSize); break;
                case 0x2: global.logicalMax = readSignedLe(data, dataSize); break;
                case 0x7: global.reportSize = readUnsignedLe(data, dataSize); break;
                case 0x8:
                    global.reportId = static_cast<uint8_t>(readUnsignedLe(data, dataSize) & 0xFFu);
                    anyReportId = true;
                    break;
                case 0x9: global.reportCount = readUnsignedLe(data, dataSize); break;
                case 0xA:
                    if (stack.size() < 16u) stack.push_back(global);
                    break;
                case 0xB:
                    if (!stack.empty()) {
                        global = stack.back();
                        stack.pop_back();
                    }
                    break;
                default:
                    break;
            }
        } else if (type == 2u) {
            // Local item
            switch (tag) {
                case 0x0:
                    localUsages.push_back(readUnsignedLe(data, dataSize));
                    break;
                case 0x1:
                    usageMin = readUnsignedLe(data, dataSize);
                    hasUsageMin = true;
                    break;
                case 0x2:
                    usageMax = readUnsignedLe(data, dataSize);
                    hasUsageMax = true;
                    break;
                default:
                    break;
            }
        } else if (type == 0u) {
            // Main item
            if (tag == 0xA) {
                // Collection
                ++collectionDepth;
                if (mouseCollectionDepth < 0) {
                    uint16_t page = 0;
                    uint16_t usage = 0;
                    if (resolveUsage(0, page, usage) && page == 0x01u && (usage == 0x02u || usage == 0x01u)) {
                        mouseCollectionDepth = collectionDepth;
                    }
                }
            } else if (tag == 0xC) {
                // End Collection
                if (collectionDepth > 0) {
                    if (mouseCollectionDepth == collectionDepth) {
                        mouseCollectionDepth = -1;
                    }
                    --collectionDepth;
                }
            } else if (tag == 0x8) {
                // Input item
                const uint32_t flags = readUnsignedLe(data, dataSize);
                const bool isConstant = (flags & 0x01u) != 0;
                const bool isVariable = (flags & 0x02u) != 0;
                const bool isRelative = (flags & 0x04u) != 0;
                const uint8_t rid = global.reportId;
                uint32_t& bitOff = bitOffsets[rid];
                Candidate& cand = candidates[rid];
                const bool inMouse = (mouseCollectionDepth > 0);
                const bool collectingMouse = inMouse || cand.layout.buttonCount > 0 ||
                                             cand.layout.xBitSize > 0 || cand.layout.yBitSize > 0;

                if (!isConstant && isVariable && global.reportSize > 0 && global.reportSize <= 32u) {
                    for (uint32_t k = 0; k < global.reportCount; ++k) {
                        uint16_t page = 0;
                        uint16_t usage = 0;
                        if (resolveUsage(k, page, usage)) {
                            if (page == 0x09u && usage >= 1u && usage <= 5u && collectingMouse &&
                                bitOff <= 0xFFFFu && !cand.layout.hasButton[usage - 1u]) {
                                cand.layout.hasButton[usage - 1u] = true;
                                cand.layout.buttonBitOffset[usage - 1u] = static_cast<uint16_t>(bitOff);
                                ++cand.layout.buttonCount;
                                if (inMouse) cand.inMouseCollection = true;
                            } else if (page == 0x01u && usage == 0x30u && isRelative &&
                                       bitOff <= 0xFFFFu && cand.layout.xBitSize == 0) {
                                cand.layout.xBitOffset = static_cast<uint16_t>(bitOff);
                                cand.layout.xBitSize = static_cast<uint8_t>(global.reportSize);
                                cand.layout.xSigned = (global.logicalMin < 0);
                                if (inMouse) cand.inMouseCollection = true;
                            } else if (page == 0x01u && usage == 0x31u && isRelative &&
                                       bitOff <= 0xFFFFu && cand.layout.yBitSize == 0) {
                                cand.layout.yBitOffset = static_cast<uint16_t>(bitOff);
                                cand.layout.yBitSize = static_cast<uint8_t>(global.reportSize);
                                cand.layout.ySigned = (global.logicalMin < 0);
                                if (inMouse) cand.inMouseCollection = true;
                            } else if (page == 0x01u && usage == 0x38u && isRelative &&
                                       bitOff <= 0xFFFFu && cand.layout.wheelBitSize == 0) {
                                cand.layout.wheelBitOffset = static_cast<uint16_t>(bitOff);
                                cand.layout.wheelBitSize = static_cast<uint8_t>(global.reportSize);
                                cand.layout.wheelSigned = (global.logicalMin < 0);
                                if (inMouse) cand.inMouseCollection = true;
                            }
                        }
                        if (bitOff <= 0xFFFF0000u) bitOff += global.reportSize;
                    }
                } else {
                    const uint64_t advance = static_cast<uint64_t>(global.reportSize) * global.reportCount;
                    if (advance <= 0xFFFF0000ull && bitOff <= 0xFFFF0000u - static_cast<uint32_t>(advance)) {
                        bitOff += static_cast<uint32_t>(advance);
                    }
                }
            }
            clearLocal();
        }
    }

    int bestIdx = -1;
    int bestScore = -1;
    for (int i = 0; i < 256; ++i) {
        const Candidate& cand = candidates[i];
        if (cand.layout.xBitSize == 0 || cand.layout.xBitSize > 32u ||
            cand.layout.yBitSize == 0 || cand.layout.yBitSize > 32u) {
            continue;
        }
        int score = 1;
        if (cand.inMouseCollection) score += 2;
        if (cand.layout.hasButton[0]) score += 4;
        if (score > bestScore) {
            bestScore = score;
            bestIdx = i;
        }
    }
    if (bestIdx < 0) return false;

    out = candidates[bestIdx].layout;
    out.usesReportId = anyReportId;
    out.valid = true;
    return true;
}

inline bool parseHidMouseReport(const HidMouseLayout& layout, const uint8_t* data, size_t len, HidMouseSample& out) {
    out = {};
    if (!layout.valid || !data || len == 0) return false;
    if (layout.usesReportId) {
        if (data[0] != layout.reportId) return false;
        ++data;
        --len;
    }
    const size_t totalBits = len * 8u;
    if (static_cast<size_t>(layout.xBitOffset) + layout.xBitSize > totalBits ||
        static_cast<size_t>(layout.yBitOffset) + layout.yBitSize > totalBits) {
        return false;
    }
    out.dx = hid_mouse_detail::readHidBits(data, len, layout.xBitOffset, layout.xBitSize, layout.xSigned);
    out.dy = hid_mouse_detail::readHidBits(data, len, layout.yBitOffset, layout.yBitSize, layout.ySigned);
    if (layout.wheelBitSize > 0 && static_cast<size_t>(layout.wheelBitOffset) + layout.wheelBitSize <= totalBits) {
        out.wheel = hid_mouse_detail::readHidBits(data, len, layout.wheelBitOffset, layout.wheelBitSize,
                                                  layout.wheelSigned);
    }
    uint8_t buttons = 0;
    for (int b = 0; b < 5; ++b) {
        if (!layout.hasButton[b]) continue;
        const size_t off = layout.buttonBitOffset[b];
        if (off >= totalBits) continue;
        if ((data[off >> 3u] >> (off & 7u)) & 1u) {
            buttons = static_cast<uint8_t>(buttons | (1u << b));
        }
    }
    out.buttons = buttons;
    return true;
}

}  // namespace xc::input
