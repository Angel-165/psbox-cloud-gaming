// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// LG webOS hardware H.264 video decoder (and coordinated PCM audio handoff)
// via libNDL_directmedia.so.1 (supports both API v1 on webOS 4.x and API v2 on webOS 5+).
// Loaded dynamically via dlopen so builds remain portable and fall back cleanly
// to FFmpeg software decode if NDL fails to initialize.
#include "media/hw_decoder.h"
#include "util/log.h"

#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

namespace xc::media {

namespace {

// Exact ABI definitions from libndl-media/NDL_directmedia_types.h (API v2, webOS 5+).
// Defined directly here because the SDK header's _REPLACE_ENUM/_REPLACE_STRUCT
// deprecation macros conflict with typedef names under GCC 16 C++.
using ResourceReleased = void (*)(const char* type);
using NDLMediaLoadCallback = void (*)(int, long long, const char*);

enum NdlDirectMediaAppState : int {
    kAppStateForeground = 0,
    kAppStateBackground = 1,
};

enum NdlVideoType : int {
    kVideoTypeH264 = 1,
};

enum NdlAudioType : int {
    kAudioTypePcm = 1,
};

enum NdlPcmSampleRate : int {
    kPcmSampleRate48kHz = 1,
};

struct NdlDirectAudioPcmInfo {
    NdlAudioType type;
    int unknown1;
    const char* format;
    const char* layout;
    const char* channelMode;
    NdlPcmSampleRate sampleRate;
};

struct NdlDirectMediaDataInfo {
    struct {
        int width;
        int height;
        NdlVideoType type;
        int unknown1;
    } video;
    union {
        NdlAudioType type;
        NdlDirectAudioPcmInfo pcm;
        char padding[32];
    } audio;
};

static_assert(sizeof(NdlDirectMediaDataInfo::video) == 16, "NDL video info ABI mismatch");
static_assert(sizeof(NdlDirectMediaDataInfo::audio) == 32, "NDL audio info ABI mismatch");
static_assert(sizeof(NdlDirectMediaDataInfo) == 48, "NDL media info ABI mismatch");

// Exact ABI definitions from libndl-media/NDL_directmedia_types.h (API v1, webOS 4.x).
struct NdlDirectVideoDataInfoV1 {
    int width;
    int height;
    int source;  // 1 = NDL_DIRECTVIDEO_SRC_TYPE_H264
};
struct NdlDirectAudioDataInfoV1 {
    unsigned int number_of_channel;
    unsigned int bit_per_sample;
    int no_delay_mode;        // 1 = CUSTOM
    int no_delay_upper_time;  // 48
    int no_delay_lower_time;  // 16
    int channel;              // 0 = MAIN
    int source;               // 1 = PCM
    int frequency;            // 10 = NDL_DIRECTAUDIO_SAMPLING_FREQ_48_KHZ
};
static_assert(sizeof(NdlDirectVideoDataInfoV1) == 12, "NDL v1 video info ABI mismatch");
static_assert(sizeof(NdlDirectAudioDataInfoV1) == 32, "NDL v1 audio info ABI mismatch");

using FnInit = int (*)(const char*, ResourceReleased);
using FnQuit = int (*)(void);
using FnLoad = int (*)(NdlDirectMediaDataInfo*, NDLMediaLoadCallback);
using FnUnload = int (*)(void);
using FnGetError = const char* (*)(void);
using FnSetAppState = int (*)(NdlDirectMediaAppState);
using FnVideoPlay = int (*)(void*, unsigned int, long long);
using FnVideoSetArea = int (*)(int, int, int, int);
using FnVideoFlush = int (*)(void);
using FnVideoGetBufLen = int (*)(int*);
using FnAudioPlay = int (*)(void*, unsigned int, long long);
// v1 (webOS 4.x)
using FnVideoOpenV1 = int (*)(NdlDirectVideoDataInfoV1*);
using FnVideoCloseV1 = int (*)(void);
using FnVideoPlayV1 = int (*)(void*, unsigned int);
using FnAudioOpenV1 = int (*)(NdlDirectAudioDataInfoV1*);
using FnAudioCloseV1 = int (*)(void);
using FnAudioPlayV1 = int (*)(void*, unsigned int);

struct NdlSymbols {
    void* lib = nullptr;
    FnInit init = nullptr;
    FnQuit quit = nullptr;
    FnLoad load = nullptr;
    FnUnload unload = nullptr;
    FnGetError getError = nullptr;
    FnSetAppState setAppState = nullptr;
    FnVideoPlay videoPlay = nullptr;
    FnVideoSetArea videoSetArea = nullptr;
    FnVideoFlush videoFlush = nullptr;
    FnVideoGetBufLen videoGetBufLen = nullptr;
    FnAudioPlay audioPlay = nullptr;
    // v1 (webOS 4.x)
    FnVideoOpenV1 videoOpenV1 = nullptr;
    FnVideoCloseV1 videoCloseV1 = nullptr;
    FnVideoPlayV1 videoPlayV1 = nullptr;
    FnAudioOpenV1 audioOpenV1 = nullptr;
    FnAudioCloseV1 audioCloseV1 = nullptr;
    FnAudioPlayV1 audioPlayV1 = nullptr;
    int apiVersion = 0;  // 0 = unavailable, 1 = webOS 4.x, 2 = webOS 5+
    bool attempted = false;
    bool ok = false;
};

NdlSymbols g_ndl;
std::mutex g_ndlMutex;
std::atomic<bool> g_ndlAudioActive{false};
std::atomic<bool> g_ndlSessionReady{false};
std::atomic<int64_t> g_ndlStartMs{0};
std::vector<int16_t> g_pcmScratch;

int64_t monoUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

int64_t monoMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

int64_t ndlPtsMsLocked() {
    const int64_t now = monoMs();
    const int64_t base = g_ndlStartMs.load(std::memory_order_acquire);
    return now > base ? (now - base) : 0;
}

const char* ndlErrLocked() {
    if (!g_ndl.getError) return "(no error string)";
    const char* e = g_ndl.getError();
    return (e && *e) ? e : "(empty)";
}

bool loadSymbolsLocked() {
    if (g_ndl.attempted) return g_ndl.ok;
    g_ndl.attempted = true;
    g_ndl.lib = dlopen("libNDL_directmedia.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!g_ndl.lib) {
        g_ndl.lib = dlopen("libNDL_directmedia.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (!g_ndl.lib) {
        XC_LOGW("webos ndl: dlopen failed: %s", dlerror());
        return false;
    }
    auto sym = [](const char* name) { return dlsym(g_ndl.lib, name); };
    g_ndl.init = reinterpret_cast<FnInit>(sym("NDL_DirectMediaInit"));
    g_ndl.quit = reinterpret_cast<FnQuit>(sym("NDL_DirectMediaQuit"));
    g_ndl.load = reinterpret_cast<FnLoad>(sym("NDL_DirectMediaLoad"));
    g_ndl.unload = reinterpret_cast<FnUnload>(sym("NDL_DirectMediaUnload"));
    g_ndl.getError = reinterpret_cast<FnGetError>(sym("NDL_DirectMediaGetError"));
    g_ndl.setAppState = reinterpret_cast<FnSetAppState>(sym("NDL_DirectMediaSetAppState"));
    g_ndl.videoPlay = reinterpret_cast<FnVideoPlay>(sym("NDL_DirectVideoPlay"));
    g_ndl.videoSetArea = reinterpret_cast<FnVideoSetArea>(sym("NDL_DirectVideoSetArea"));
    g_ndl.videoFlush = reinterpret_cast<FnVideoFlush>(sym("NDL_DirectVideoFlushRenderBuffer"));
    g_ndl.videoGetBufLen = reinterpret_cast<FnVideoGetBufLen>(sym("NDL_DirectVideoGetRenderBufferLength"));
    g_ndl.audioPlay = reinterpret_cast<FnAudioPlay>(sym("NDL_DirectAudioPlay"));
    g_ndl.videoOpenV1 = reinterpret_cast<FnVideoOpenV1>(sym("NDL_DirectVideoOpen"));
    g_ndl.videoCloseV1 = reinterpret_cast<FnVideoCloseV1>(sym("NDL_DirectVideoClose"));
    g_ndl.videoPlayV1 = reinterpret_cast<FnVideoPlayV1>(sym("NDL_DirectVideoPlay"));
    g_ndl.audioOpenV1 = reinterpret_cast<FnAudioOpenV1>(sym("NDL_DirectAudioOpen"));
    g_ndl.audioCloseV1 = reinterpret_cast<FnAudioCloseV1>(sym("NDL_DirectAudioClose"));
    g_ndl.audioPlayV1 = reinterpret_cast<FnAudioPlayV1>(sym("NDL_DirectAudioPlay"));

    if (g_ndl.init && g_ndl.quit && g_ndl.load && g_ndl.unload && g_ndl.videoPlay) {
        g_ndl.apiVersion = 2;
        g_ndl.ok = true;
        XC_LOGI("webos ndl: loaded API v2 (webOS 5+)");
    } else if (g_ndl.init && g_ndl.quit && g_ndl.videoOpenV1 && g_ndl.videoCloseV1 && g_ndl.videoPlayV1) {
        g_ndl.apiVersion = 1;
        g_ndl.ok = true;
        XC_LOGI("webos ndl: loaded API v1 (webOS 4.x)");
    } else {
        g_ndl.apiVersion = 0;
        g_ndl.ok = false;
        XC_LOGW("webos ndl: required symbols missing in libNDL_directmedia");
    }
    return g_ndl.ok;
}

void onResourceReleased(const char* type) {
    XC_LOGW("webos ndl: resource released (%s)", type ? type : "?");
    g_ndlAudioActive.store(false, std::memory_order_release);
}

void onMediaLoad(int type, long long numValue, const char* strValue) {
    const char* label = type == 0x16 ? "LOADCOMPLETED"
                      : type == 0x17 ? "UNLOADCOMPLETED"
                      : type == 0x1a ? "PLAYING"
                                     : "EVENT";
    XC_LOGI("webos ndl: %s type=0x%02x val=%lld str=%s",
            label, type, numValue, strValue ? strValue : "");
}

bool hasSpsOrIdr(const uint8_t* data, size_t len) {
    if (!data || len < 5) return false;
    size_t i = 0;
    while (i + 4 <= len) {
        if (data[i] == 0 && data[i + 1] == 0) {
            size_t hdr = 0;
            if (data[i + 2] == 1) {
                hdr = i + 3;
            } else if (i + 5 <= len && data[i + 2] == 0 && data[i + 3] == 1) {
                hdr = i + 4;
            }
            if (hdr > 0 && hdr < len) {
                const uint8_t nal = data[hdr] & 0x1Fu;
                if (nal == 5 || nal == 7) return true;
                i = hdr + 1;
                continue;
            }
        }
        ++i;
    }
    return false;
}

struct NdlDecoderState {
    int width = 1920;
    int height = 1080;
    bool inited = false;
    bool loaded = false;
    bool audioOpened = false;
    bool awaitingKey = true;
    uint32_t errorLogs = 0;
    uint32_t submittedFrames = 0;
};

int normalizeHeight(int h) {
    if (h == 1088) return 1080;
    return h > 0 ? h : 1080;
}

bool loadMediaLocked(NdlDecoderState& st, int w, int h) {
    w = w > 0 ? w : 1920;
    h = normalizeHeight(h);
    if (g_ndl.apiVersion == 2) {
        NdlDirectMediaDataInfo info{};
        info.video.width = w;
        info.video.height = h;
        info.video.type = kVideoTypeH264;
        info.video.unknown1 = 0;
        info.audio.pcm.type = kAudioTypePcm;
        info.audio.pcm.unknown1 = 0;
        info.audio.pcm.format = "S16LE";
        info.audio.pcm.layout = nullptr;
        info.audio.pcm.channelMode = "stereo";
        info.audio.pcm.sampleRate = kPcmSampleRate48kHz;

        const int rc = g_ndl.load(&info, onMediaLoad);
        if (rc != 0) {
            XC_LOGE("webos ndl: NDL_DirectMediaLoad(%dx%d, H264+PCM48k) failed rc=%d err=%s",
                    w, h, rc, ndlErrLocked());
            return false;
        }
        st.audioOpened = (g_ndl.audioPlay != nullptr);
    } else if (g_ndl.apiVersion == 1) {
        NdlDirectVideoDataInfoV1 vid{};
        vid.width = w;
        vid.height = h;
        vid.source = 1;  // NDL_DIRECTVIDEO_SRC_TYPE_H264
        const int rc = g_ndl.videoOpenV1(&vid);
        if (rc != 0) {
            XC_LOGE("webos ndl v1: NDL_DirectVideoOpen(%dx%d) failed rc=%d err=%s",
                    w, h, rc, ndlErrLocked());
            return false;
        }
        st.audioOpened = false;
        if (g_ndl.audioOpenV1 && g_ndl.audioPlayV1) {
            NdlDirectAudioDataInfoV1 aud{};
            aud.number_of_channel = 2;
            aud.bit_per_sample = 16;
            aud.no_delay_mode = 1;
            aud.no_delay_upper_time = 48;
            aud.no_delay_lower_time = 16;
            aud.channel = 0;    // NDL_DIRECTAUDIO_CH_MAIN
            aud.source = 1;     // NDL_DIRECTAUDIO_SRC_TYPE_PCM
            aud.frequency = 10; // NDL_DIRECTAUDIO_SAMPLING_FREQ_48_KHZ
            const int arc = g_ndl.audioOpenV1(&aud);
            if (arc == 0) {
                st.audioOpened = true;
            } else {
                XC_LOGW("webos ndl v1: NDL_DirectAudioOpen failed rc=%d err=%s (falling back to SDL2 audio)",
                        arc, ndlErrLocked());
            }
        }
    } else {
        return false;
    }

    if (g_ndl.videoSetArea) {
        const int arc = g_ndl.videoSetArea(0, 0, 1920, 1080);
        if (arc != 0) {
            XC_LOGW("webos ndl: NDL_DirectVideoSetArea(0,0,1920,1080) rc=%d err=%s",
                    arc, ndlErrLocked());
        }
    }
    st.width = w;
    st.height = h;
    st.loaded = true;
    st.awaitingKey = true;
    g_ndlStartMs.store(monoMs(), std::memory_order_release);
    if (g_ndl.apiVersion == 2 && st.audioOpened && g_ndl.audioPlay) {
        int16_t primePcm[2] = {0, 0};
        g_ndl.audioPlay(primePcm, sizeof(primePcm), 0);
    }
    g_ndlAudioActive.store(st.audioOpened, std::memory_order_release);
    XC_LOGI("webos ndl v%d: loaded H264 %dx%d (directAudio=%d)",
            g_ndl.apiVersion, w, h, st.audioOpened ? 1 : 0);
    return true;
}

void unloadMediaLocked(NdlDecoderState& st) {
    g_ndlAudioActive.store(false, std::memory_order_release);
    if (!st.loaded) return;
    if (g_ndl.apiVersion == 2) {
        if (g_ndl.videoFlush) g_ndl.videoFlush();
        if (g_ndl.unload) g_ndl.unload();
    } else if (g_ndl.apiVersion == 1) {
        if (st.audioOpened && g_ndl.audioCloseV1) g_ndl.audioCloseV1();
        if (g_ndl.videoCloseV1) g_ndl.videoCloseV1();
    }
    st.audioOpened = false;
    st.loaded = false;
    st.awaitingKey = true;
}

}  // namespace

bool webosNdlAudioActive() {
    return g_ndlAudioActive.load(std::memory_order_acquire);
}

bool webosNdlPlayAudio(const float* interleavedStereo, size_t frames) {
    if (!interleavedStereo || frames == 0) return false;
    if (!g_ndlAudioActive.load(std::memory_order_acquire)) return false;
    std::lock_guard<std::mutex> lock(g_ndlMutex);
    if (!g_ndlAudioActive.load(std::memory_order_relaxed)) return false;
    const size_t samples = frames * 2;
    if (g_pcmScratch.size() < samples) g_pcmScratch.resize(samples);
    for (size_t i = 0; i < samples; ++i) {
        const float s = std::clamp(interleavedStereo[i], -1.0f, 1.0f);
        g_pcmScratch[i] = static_cast<int16_t>(s * 32767.0f);
    }
    const unsigned int bytes = static_cast<unsigned int>(samples * sizeof(int16_t));
    if (g_ndl.apiVersion == 2 && g_ndl.audioPlay) {
        const int64_t ptsMs = ndlPtsMsLocked();
        return g_ndl.audioPlay(g_pcmScratch.data(), bytes, ptsMs) == 0;
    }
    if (g_ndl.apiVersion == 1 && g_ndl.audioPlayV1) {
        return g_ndl.audioPlayV1(g_pcmScratch.data(), bytes) == 0;
    }
    return false;
}

void webosNdlSetForeground(bool fg) {
    std::lock_guard<std::mutex> lock(g_ndlMutex);
    if (!g_ndlSessionReady.load(std::memory_order_acquire) || !g_ndl.setAppState) return;
    g_ndl.setAppState(fg ? kAppStateForeground : kAppStateBackground);
}

HwDecoder::~HwDecoder() {
    auto* st = static_cast<NdlDecoderState*>(decoder_);
    if (!st) return;
    g_ndlAudioActive.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(g_ndlMutex);
        if (st->loaded) {
            unloadMediaLocked(*st);
            XC_LOGI("webos ndl: unloaded (%u frames submitted)", st->submittedFrames);
        }
        if (st->inited && g_ndl.quit) {
            g_ndl.quit();
            g_ndlSessionReady.store(false, std::memory_order_release);
            XC_LOGI("webos ndl: quit");
        }
    }
    delete st;
    decoder_ = nullptr;
}

bool HwDecoder::supportsQhd() { return true; }

bool HwDecoder::init(int maxWidth, int maxHeight) {
    if (decoder_) return true;
    std::lock_guard<std::mutex> lock(g_ndlMutex);
    if (!loadSymbolsLocked()) return false;
    const char* appId = std::getenv("APPID");
    if (!appId || !*appId) appId = "org.psbox.cloudgaming";
    const int rc = g_ndl.init(appId, onResourceReleased);
    if (rc != 0) {
        XC_LOGE("webos ndl: NDL_DirectMediaInit failed rc=%d err=%s", rc, ndlErrLocked());
        return false;
    }
    if (g_ndl.setAppState) {
        g_ndl.setAppState(kAppStateForeground);
    }
    auto* st = new NdlDecoderState();
    st->width = maxWidth > 0 ? maxWidth : 1920;
    st->height = normalizeHeight(maxHeight);
    st->inited = true;
    decoder_ = st;
    maxWidth_ = st->width;
    maxHeight_ = st->height;
    g_ndlSessionReady.store(true, std::memory_order_release);
    XC_LOGI("webos ndl: initialized (initial %dx%d)", st->width, st->height);
    return true;
}

bool HwDecoder::ensureConfig(int width, int height, uint32_t, uint32_t) {
    auto* st = static_cast<NdlDecoderState*>(decoder_);
    if (!st || !st->inited) return false;
    const int w = width > 0 ? width : st->width;
    const int h = normalizeHeight(height);
    std::lock_guard<std::mutex> lock(g_ndlMutex);
    if (st->loaded && st->width == w && st->height == h) return true;
    if (st->loaded) {
        XC_LOGI("webos ndl: reconfiguring %dx%d -> %dx%d", st->width, st->height, w, h);
        unloadMediaLocked(*st);
    }
    return loadMediaLocked(*st, w, h);
}

bool HwDecoder::decode(const uint8_t* data, size_t len, uint64_t pts, Picture& out) {
    out = {};
    timing_ = {};
    auto* st = static_cast<NdlDecoderState*>(decoder_);
    if (!st || !st->inited || !data || len == 0) {
        out.error = true;
        return false;
    }

    const int64_t t0 = monoUs();
    {
        std::lock_guard<std::mutex> lock(g_ndlMutex);
        if (!st->loaded && !loadMediaLocked(*st, st->width, st->height)) {
            out.error = true;
            return false;
        }
        if (st->awaitingKey) {
            if (!hasSpsOrIdr(data, len)) {
                out.pending = true;
                return false;
            }
            st->awaitingKey = false;
        }
        const int64_t ptsMs = ndlPtsMsLocked();
        const int rc = (g_ndl.apiVersion == 2)
                           ? g_ndl.videoPlay(const_cast<uint8_t*>(data), static_cast<unsigned int>(len), ptsMs)
                           : g_ndl.videoPlayV1(const_cast<uint8_t*>(data), static_cast<unsigned int>(len));
        if (rc != 0) {
            if (st->errorLogs++ < 15) {
                XC_LOGW("webos ndl: NDL_DirectVideoPlay(%zu B) failed rc=%d err=%s",
                        len, rc, ndlErrLocked());
            }
            out.error = true;
            return false;
        }
        ++st->submittedFrames;
    }
    const int64_t t1 = monoUs();
    timing_.decodeUs = static_cast<uint64_t>(std::max<int64_t>(0, t1 - t0));

    out.directPresent = true;
    out.width = static_cast<uint32_t>(st->width);
    out.height = static_cast<uint32_t>(st->height);
    out.visibleHeight = st->height;
    out.pts = pts;
    return true;
}

}  // namespace xc::media
