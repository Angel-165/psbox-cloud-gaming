// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Raw USB pad transport for jailbroken LG webOS TVs (pad_usb.h).
// Uses runtime dlopen("libusb-1.0.so.0") so there is zero hard DT_NEEDED
// dependency and zero overhead/crash on non-jailbroken Dev Mode TVs where
// /dev/bus/usb is not mounted inside the app jail.
// Handles only vendor-specific non-HID protocols that LG's Linux 4.4 kernel
// lacks drivers for (XInput FF/5D/01, Xbox 360 wireless receiver FF/5D/81,
// Xbox One/Series GIP FF/47/D0) so we never contend with SDL 2.30.12 HIDAPI.
#include "input/pad_usb.h"
#include "input/pad_usb_common.h"
#include "util/log.h"

#include <dlfcn.h>
#include <libusb-1.0/libusb.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <type_traits>
#include <vector>

namespace xc::input {

namespace {

constexpr uint16_t kMediaTekVid = 0x0e8d;  // TV's own Wi-Fi/BT radio: never touch
constexpr int kMaxConsecutiveXferErrors = 10;

struct LibUsbApi {
    void* handle = nullptr;
    bool loaded = false;

    int (*init)(libusb_context**) = nullptr;
    void (*exit)(libusb_context*) = nullptr;
    ssize_t (*get_device_list)(libusb_context*, libusb_device***) = nullptr;
    void (*free_device_list)(libusb_device**, int) = nullptr;
    int (*get_device_descriptor)(libusb_device*, libusb_device_descriptor*) = nullptr;
    int (*get_active_config_descriptor)(libusb_device*, libusb_config_descriptor**) = nullptr;
    void (*free_config_descriptor)(libusb_config_descriptor*) = nullptr;
    uint8_t (*get_bus_number)(libusb_device*) = nullptr;
    uint8_t (*get_device_address)(libusb_device*) = nullptr;
    int (*open)(libusb_device*, libusb_device_handle**) = nullptr;
    void (*close)(libusb_device_handle*) = nullptr;
    int (*claim_interface)(libusb_device_handle*, int) = nullptr;
    int (*release_interface)(libusb_device_handle*, int) = nullptr;
    libusb_transfer* (*alloc_transfer)(int) = nullptr;
    void (*free_transfer)(libusb_transfer*) = nullptr;
    int (*submit_transfer)(libusb_transfer*) = nullptr;
    int (*cancel_transfer)(libusb_transfer*) = nullptr;
    int (*handle_events_timeout_completed)(libusb_context*, struct timeval*, int*) = nullptr;
    int (*interrupt_transfer)(libusb_device_handle*, unsigned char, unsigned char*, int, int*, unsigned int) = nullptr;
    int (*get_string_descriptor_ascii)(libusb_device_handle*, uint8_t, unsigned char*, int) = nullptr;

    // Optional helpers
    int (*set_auto_detach_kernel_driver)(libusb_device_handle*, int) = nullptr;
    int (*detach_kernel_driver)(libusb_device_handle*, int) = nullptr;
    int (*clear_halt)(libusb_device_handle*, unsigned char) = nullptr;
};

LibUsbApi g_usb;
std::mutex g_usbLoadMutex;

bool ensureLibUsb() {
    std::lock_guard<std::mutex> lock(g_usbLoadMutex);
    if (g_usb.loaded) return true;
    void* h = dlopen("libusb-1.0.so.0", RTLD_LAZY);
    if (!h) h = dlopen("/lib/libusb-1.0.so.0", RTLD_LAZY);
    if (!h) {
        XC_LOGW("webos usb pad: dlopen(libusb-1.0.so.0) failed: %s", dlerror());
        return false;
    }

    auto loadReq = [&](auto& fn, const char* sym) -> bool {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(h, sym));
        if (!fn) {
            XC_LOGW("webos usb pad: missing libusb symbol %s", sym);
            return false;
        }
        return true;
    };
    auto loadOpt = [&](auto& fn, const char* sym) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(h, sym));
    };

    const bool ok =
        loadReq(g_usb.init, "libusb_init") &&
        loadReq(g_usb.exit, "libusb_exit") &&
        loadReq(g_usb.get_device_list, "libusb_get_device_list") &&
        loadReq(g_usb.free_device_list, "libusb_free_device_list") &&
        loadReq(g_usb.get_device_descriptor, "libusb_get_device_descriptor") &&
        loadReq(g_usb.get_active_config_descriptor, "libusb_get_active_config_descriptor") &&
        loadReq(g_usb.free_config_descriptor, "libusb_free_config_descriptor") &&
        loadReq(g_usb.get_bus_number, "libusb_get_bus_number") &&
        loadReq(g_usb.get_device_address, "libusb_get_device_address") &&
        loadReq(g_usb.open, "libusb_open") &&
        loadReq(g_usb.close, "libusb_close") &&
        loadReq(g_usb.claim_interface, "libusb_claim_interface") &&
        loadReq(g_usb.release_interface, "libusb_release_interface") &&
        loadReq(g_usb.alloc_transfer, "libusb_alloc_transfer") &&
        loadReq(g_usb.free_transfer, "libusb_free_transfer") &&
        loadReq(g_usb.submit_transfer, "libusb_submit_transfer") &&
        loadReq(g_usb.cancel_transfer, "libusb_cancel_transfer") &&
        loadReq(g_usb.handle_events_timeout_completed, "libusb_handle_events_timeout_completed") &&
        loadReq(g_usb.interrupt_transfer, "libusb_interrupt_transfer") &&
        loadReq(g_usb.get_string_descriptor_ascii, "libusb_get_string_descriptor_ascii");

    if (!ok) {
        dlclose(h);
        g_usb = {};
        return false;
    }

    loadOpt(g_usb.set_auto_detach_kernel_driver, "libusb_set_auto_detach_kernel_driver");
    loadOpt(g_usb.detach_kernel_driver, "libusb_detach_kernel_driver");
    loadOpt(g_usb.clear_halt, "libusb_clear_halt");

    g_usb.handle = h;
    g_usb.loaded = true;
    XC_LOGI("webos usb pad: loaded libusb-1.0.so.0 via dlopen");
    return true;
}

uint64_t msNow() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

using DevKey = std::tuple<uint8_t, uint8_t, uint16_t, uint16_t>;  // bus, addr, vid, pid

struct Device;

struct Link {
    Device* dev = nullptr;
    UsbPadInterface iface;
    int channel = 0;
    bool claimed = false;
    bool active = false;  // async IN transfer currently submitted
    libusb_transfer* inXfer = nullptr;
    uint8_t rx[128]{};
    int slot = -1;
    int subtype = -1;
    int errStreak = 0;
    std::atomic<uint32_t> rumble{0};
    std::atomic<bool> rumbleAsked{false};
    uint32_t lastSentRumble = 0;
    uint8_t rumbleSequence = 0;
    int lightPlayer = -1;
    UsbPadLinkReportState report;
};

struct Device {
    DevKey key{};
    uint8_t bus = 0, addr = 0;
    uint16_t vid = 0, pid = 0;
    std::string path;
    std::string name;
    bool receiver = false;
    std::vector<UsbPadInterface> probedIfaces;
    std::vector<std::unique_ptr<Link>> links;
    libusb_context* ctx = nullptr;
    libusb_device_handle* devHandle = nullptr;
    std::atomic<bool> stop{false};
    std::atomic<bool> dead{false};
    std::atomic<bool> failed{false};
    std::thread thread;
};

UsbPadSlotPool g_slots;
std::mutex g_mutex;
std::vector<std::unique_ptr<Device>> g_devices;
std::set<DevKey> g_ignored;
std::thread g_scanner;
std::atomic<bool> g_running{false};
std::atomic<bool> g_sandboxLogged{false};

bool isVendorGamepadProtocol(uint8_t cls, uint8_t sub, uint8_t proto, UsbPadProtocol& outProto, bool& outWireless) {
    outProto = UsbPadProtocol::None;
    outWireless = false;
    if (cls != 0xFF) return false;
    if (sub == 0x5D && proto == 0x01) {
        outProto = UsbPadProtocol::XInput;
        return true;
    }
    if (sub == 0x5D && proto == 0x81) {
        outProto = UsbPadProtocol::XInput;
        outWireless = true;
        return true;
    }
    if (sub == 0x47 && proto == 0xD0) {
        outProto = UsbPadProtocol::Gip;
        return true;
    }
    return false;
}

std::vector<UsbPadInterface> probeVendorGamepadInterfaces(libusb_config_descriptor* cfg, bool& outReceiver) {
    outReceiver = false;
    std::vector<UsbPadInterface> wireless;
    std::vector<UsbPadInterface> wired;
    if (!cfg) return wired;

    for (uint8_t i = 0; i < cfg->bNumInterfaces; ++i) {
        const libusb_interface& iface = cfg->interface[i];
        if (iface.num_altsetting <= 0) continue;
        const libusb_interface_descriptor& alt = iface.altsetting[0];
        UsbPadProtocol proto = UsbPadProtocol::None;
        bool isWireless = false;
        if (!isVendorGamepadProtocol(alt.bInterfaceClass, alt.bInterfaceSubClass, alt.bInterfaceProtocol,
                                     proto, isWireless)) {
            continue;
        }
        UsbPadInterface info{};
        info.protocol = proto;
        info.number = alt.bInterfaceNumber;
        info.wireless = isWireless;
        for (uint8_t e = 0; e < alt.bNumEndpoints; ++e) {
            const libusb_endpoint_descriptor& ep = alt.endpoint[e];
            if ((ep.bmAttributes & 0x03) != LIBUSB_TRANSFER_TYPE_INTERRUPT) continue;
            if ((ep.bEndpointAddress & 0x80) != 0 && info.epIn == 0) info.epIn = ep.bEndpointAddress;
            if ((ep.bEndpointAddress & 0x80) == 0 && info.epOut == 0) info.epOut = ep.bEndpointAddress;
        }
        if (info.epIn == 0) continue;
        if (isWireless) wireless.push_back(info);
        else wired.push_back(info);
    }

    if (!wireless.empty()) {
        outReceiver = true;
        if (wireless.size() > 4) wireless.resize(4);
        return wireless;
    }
    if (!wired.empty()) {
        return {wired.front()};
    }
    return {};
}

bool sendOut(Device& d, Link& l, const uint8_t* data, size_t len, unsigned int timeoutMs = 80) {
    if (!d.devHandle || l.iface.epOut == 0 || !data || len == 0) return false;
    int transferred = 0;
    const int rc = g_usb.interrupt_transfer(
        d.devHandle, l.iface.epOut, const_cast<unsigned char*>(data),
        static_cast<int>(len), &transferred, timeoutMs);
    return rc == 0;
}

void wakeUp(Device& d, Link& l) {
    if (l.iface.protocol == UsbPadProtocol::Gip) {
        static const uint8_t powerOn[] = {0x05, 0x20, 0x00, 0x01, 0x00};
        static const uint8_t sInit[] = {0x05, 0x20, 0x00, 0x0f, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00,
                                        0x00, 0x55, 0x53, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
        static const uint8_t ledOn[] = {0x0a, 0x20, 0x00, 0x03, 0x00, 0x01, 0x14};
        static const uint8_t pdpInit[] = {0x06, 0x20, 0x00, 0x02, 0x01, 0x00};
        const bool a = sendOut(d, l, powerOn, sizeof powerOn);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const bool b = sendOut(d, l, sInit, sizeof sInit);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const bool c = sendOut(d, l, ledOn, sizeof ledOn);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        sendOut(d, l, pdpInit, sizeof pdpInit);
        XC_LOGI("webos usb pad %d: GIP power on %s, init %s, light %s",
                l.slot, a ? "ok" : "failed", b ? "ok" : "failed", c ? "ok" : "failed");
    } else if (l.iface.wireless) {
        const auto query = xinputWirelessPresenceQuery();
        sendOut(d, l, query.data(), query.size());
    } else if (l.iface.protocol == UsbPadProtocol::XInput) {
        // Critical for 8BitDo Ultimate 2.4G dongle (2dc8:3106): stays silent and
        // drops off USB after ~10 s unless player 1 LED packet is sent.
        static const uint8_t led[] = {0x01, 0x03, 0x02};
        const bool ok = sendOut(d, l, led, sizeof led);
        XC_LOGI("webos usb pad %d: XInput light %s", l.slot, ok ? "sent" : "not sent");
    }
}

void sendRumble(Device& d, Link& l, uint8_t large, uint8_t small) {
    bool ok = false;
    if (l.iface.protocol == UsbPadProtocol::XInput && l.iface.wireless) {
        const auto pkt = buildXbox360WirelessRumblePacket(large, small);
        ok = sendOut(d, l, pkt.data(), pkt.size(), 40);
    } else if (l.iface.protocol == UsbPadProtocol::XInput) {
        const auto pkt = buildXInputRumblePacket(large, small);
        ok = sendOut(d, l, pkt.data(), pkt.size(), 40);
    } else if (l.iface.protocol == UsbPadProtocol::Gip) {
        uint8_t packet[32]{};
        const size_t n = usbPadRumblePacket(UsbPadProtocol::Gip, large, small,
                                            l.rumbleSequence, packet, sizeof packet);
        ok = n > 0 && sendOut(d, l, packet, n, 40);
    }
    static std::atomic<int> logged{0};
    if (logged.load() < 6 && ++logged) {
        XC_LOGI("webos usb pad %d: motors %u / %u %s", l.slot, large, small, ok ? "sent" : "not sent");
    }
}

void linkAttach(Device& d, Link& l) {
    if (l.slot >= 0) return;
    l.slot = g_slots.take();
    if (l.slot < 0) {
        XC_LOGW("webos usb pad: %s ch%d: no free player slot", d.path.c_str(), l.channel);
        return;
    }
    l.lightPlayer = -1;
    const std::string name = d.receiver ? usbPadReceiverDeviceName(l.subtype) : d.name;
    usbPadAttached(l.slot, name, usbPadKindForSubtype(l.subtype));
    XC_LOGI("webos usb pad %d: attached %s (%s ch%d)", l.slot, name.c_str(), d.path.c_str(), l.channel);
}

void linkDetach(Link& l) {
    if (l.slot < 0) return;
    const int slot = l.slot;
    l.slot = -1;
    l.subtype = -1;
    l.lightPlayer = -1;
    l.report.state = {};
    l.report.buttons = 0;
    usbPadDetached(slot);
    g_slots.release(slot);
    XC_LOGI("webos usb pad %d: detached", slot);
}

void LIBUSB_CALL onInterruptIn(libusb_transfer* xfer) {
    auto* l = static_cast<Link*>(xfer->user_data);
    Device* d = l ? l->dev : nullptr;
    if (!l || !d) return;

    if (xfer->status == LIBUSB_TRANSFER_COMPLETED && xfer->actual_length > 0) {
        l->errStreak = 0;
        UsbPadReportContext ctx{};
        ctx.where = d->path;
        ctx.channel = l->channel;
        ctx.protocol = l->iface.protocol;
        ctx.wireless = l->iface.wireless;
        ctx.nowMs = msNow();
        ctx.subtype = &l->subtype;
        ctx.link = &l->report;
        ctx.getSlot = [&]() { return l->slot; };
        ctx.sendAck = [&](const uint8_t* data, size_t len) { sendOut(*d, *l, data, len, 40); };
        ctx.onAttach = [&]() { linkAttach(*d, *l); };
        ctx.onDetach = [&]() { linkDetach(*l); };
        usbPadHandleReport(ctx, xfer->buffer, xfer->actual_length);
    } else if (xfer->status == LIBUSB_TRANSFER_NO_DEVICE) {
        l->active = false;
        d->dead = true;
        return;
    } else if (xfer->status == LIBUSB_TRANSFER_CANCELLED) {
        l->active = false;
        return;
    } else if (xfer->status == LIBUSB_TRANSFER_STALL) {
        ++l->errStreak;
        if (g_usb.clear_halt && d->devHandle) {
            g_usb.clear_halt(d->devHandle, l->iface.epIn);
        }
        if (l->errStreak >= kMaxConsecutiveXferErrors) {
            l->active = false;
            d->dead = true;
            return;
        }
    } else if (xfer->status != LIBUSB_TRANSFER_TIMED_OUT) {
        ++l->errStreak;
        if (l->errStreak >= kMaxConsecutiveXferErrors) {
            l->active = false;
            d->dead = true;
            return;
        }
    }

    if (d->stop || d->dead) {
        l->active = false;
        return;
    }
    const int rc = g_usb.submit_transfer(xfer);
    if (rc != 0) {
        XC_LOGW("webos usb pad: %s ch%d: resubmit failed (%d)", d->path.c_str(), l->channel, rc);
        l->active = false;
        d->dead = true;
    }
}

std::string readProductName(libusb_device_handle* h, uint8_t iProduct, uint16_t vid, uint16_t pid) {
    if (iProduct != 0) {
        unsigned char buf[128]{};
        const int n = g_usb.get_string_descriptor_ascii(h, iProduct, buf, sizeof(buf) - 1);
        if (n > 0) return std::string(reinterpret_cast<char*>(buf), static_cast<size_t>(n));
    }
    char fallback[32];
    std::snprintf(fallback, sizeof fallback, "USB Pad %04x:%04x", vid, pid);
    return fallback;
}

void runDevice(Device& d) {
    if (g_usb.init(&d.ctx) != 0 || !d.ctx) {
        XC_LOGW("webos usb pad: %s: libusb_init failed", d.path.c_str());
        d.failed = true;
        d.dead = true;
        return;
    }

    libusb_device** list = nullptr;
    const ssize_t count = g_usb.get_device_list(d.ctx, &list);
    libusb_device* match = nullptr;
    libusb_device_descriptor desc{};
    for (ssize_t i = 0; i < count; ++i) {
        libusb_device* dev = list[i];
        const uint8_t bus = g_usb.get_bus_number(dev);
        const uint8_t addr = g_usb.get_device_address(dev);
        if (bus != d.bus || addr != d.addr) continue;
        if (g_usb.get_device_descriptor(dev, &desc) != 0) continue;
        if (desc.idVendor == d.vid && desc.idProduct == d.pid) {
            match = dev;
            break;
        }
    }

    if (!match || g_usb.open(match, &d.devHandle) != 0 || !d.devHandle) {
        XC_LOGW("webos usb pad: %s: libusb_open failed (check /dev/bus/usb permissions)", d.path.c_str());
        if (list) g_usb.free_device_list(list, 1);
        g_usb.exit(d.ctx);
        d.ctx = nullptr;
        d.failed = true;
        d.dead = true;
        return;
    }
    if (list) g_usb.free_device_list(list, 1);

    if (g_usb.set_auto_detach_kernel_driver) {
        g_usb.set_auto_detach_kernel_driver(d.devHandle, 1);
    }

    d.name = readProductName(d.devHandle, desc.iProduct, d.vid, d.pid);
    XC_LOGI("webos usb pad: opened %s '%s' (%zu iface%s, receiver=%d)",
            d.path.c_str(), d.name.c_str(), d.probedIfaces.size(),
            d.probedIfaces.size() == 1 ? "" : "s", d.receiver ? 1 : 0);

    int claimedCount = 0;
    for (size_t i = 0; i < d.probedIfaces.size(); ++i) {
        auto l = std::make_unique<Link>();
        l->dev = &d;
        l->iface = d.probedIfaces[i];
        l->channel = static_cast<int>(i);
        const int ifNum = l->iface.number;
        if (g_usb.detach_kernel_driver && !g_usb.set_auto_detach_kernel_driver) {
            g_usb.detach_kernel_driver(d.devHandle, ifNum);
        }
        if (g_usb.claim_interface(d.devHandle, ifNum) != 0) {
            XC_LOGW("webos usb pad: %s: claim_interface(%d) failed", d.path.c_str(), ifNum);
            continue;
        }
        l->claimed = true;
        if (!d.receiver) {
            linkAttach(d, *l);
            if (l->slot < 0) {
                g_usb.release_interface(d.devHandle, ifNum);
                continue;
            }
        }
        wakeUp(d, *l);
        l->inXfer = g_usb.alloc_transfer(0);
        if (!l->inXfer) {
            linkDetach(*l);
            g_usb.release_interface(d.devHandle, ifNum);
            continue;
        }
        libusb_fill_interrupt_transfer(
            l->inXfer, d.devHandle, l->iface.epIn,
            l->rx, static_cast<int>(sizeof(l->rx)),
            onInterruptIn, l.get(), 0);
        if (g_usb.submit_transfer(l->inXfer) != 0) {
            XC_LOGW("webos usb pad: %s ch%d: submit interrupt IN failed", d.path.c_str(), l->channel);
            g_usb.free_transfer(l->inXfer);
            l->inXfer = nullptr;
            linkDetach(*l);
            g_usb.release_interface(d.devHandle, ifNum);
            continue;
        }
        l->active = true;
        d.links.push_back(std::move(l));
        ++claimedCount;
    }

    if (claimedCount == 0) {
        g_usb.close(d.devHandle);
        d.devHandle = nullptr;
        g_usb.exit(d.ctx);
        d.ctx = nullptr;
        d.failed = true;
        d.dead = true;
        return;
    }

    while (!d.stop && !d.dead) {
        struct timeval tv{0, 20000};
        g_usb.handle_events_timeout_completed(d.ctx, &tv, nullptr);

        for (auto& lp : d.links) {
            Link& l = *lp;
            if (l.slot >= 0 && d.receiver) {
                const int player = usbPadPlayer(l.slot);
                if (player >= 0 && player != l.lightPlayer) {
                    l.lightPlayer = player;
                    const auto ledPkt = xinputWirelessLedPacket(player);
                    sendOut(d, l, ledPkt.data(), ledPkt.size(), 40);
                }
            }
            if (l.rumbleAsked.exchange(false)) {
                const uint32_t v = l.rumble.load();
                if (v != l.lastSentRumble || v != 0) {
                    l.lastSentRumble = v;
                    sendRumble(d, l, static_cast<uint8_t>((v >> 8) & 0xFF), static_cast<uint8_t>(v & 0xFF));
                }
            }
        }
    }

    for (auto& lp : d.links) {
        if (lp->active && lp->inXfer) {
            g_usb.cancel_transfer(lp->inXfer);
        }
    }
    for (int drain = 0; drain < 25; ++drain) {
        bool anyActive = false;
        for (auto& lp : d.links) anyActive |= lp->active;
        if (!anyActive) break;
        struct timeval tv{0, 10000};
        g_usb.handle_events_timeout_completed(d.ctx, &tv, nullptr);
    }
    for (auto& lp : d.links) {
        if (lp->inXfer) {
            g_usb.free_transfer(lp->inXfer);
            lp->inXfer = nullptr;
        }
        linkDetach(*lp);
        if (lp->claimed) {
            g_usb.release_interface(d.devHandle, lp->iface.number);
            lp->claimed = false;
        }
    }
    d.links.clear();
    g_usb.close(d.devHandle);
    d.devHandle = nullptr;
    g_usb.exit(d.ctx);
    d.ctx = nullptr;
    d.dead = true;
}

void scanOnce() {
    if (!usbPadsEnabled()) return;
    libusb_context* scanCtx = nullptr;
    if (g_usb.init(&scanCtx) != 0 || !scanCtx) return;

    libusb_device** list = nullptr;
    const ssize_t count = g_usb.get_device_list(scanCtx, &list);
    std::set<DevKey> seen;

    for (ssize_t i = 0; i < count; ++i) {
        libusb_device* dev = list[i];
        libusb_device_descriptor desc{};
        if (g_usb.get_device_descriptor(dev, &desc) != 0) continue;
        if (desc.idVendor == kMediaTekVid) continue;

        const uint8_t bus = g_usb.get_bus_number(dev);
        const uint8_t addr = g_usb.get_device_address(dev);
        const DevKey key{bus, addr, desc.idVendor, desc.idProduct};
        seen.insert(key);

        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_ignored.count(key)) continue;
            bool alreadyOpen = false;
            for (const auto& d : g_devices) {
                if (d->key == key) {
                    alreadyOpen = true;
                    break;
                }
            }
            if (alreadyOpen) continue;
        }

        libusb_config_descriptor* cfg = nullptr;
        if (g_usb.get_active_config_descriptor(dev, &cfg) != 0 || !cfg) {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_ignored.insert(key);
            continue;
        }
        bool isReceiver = false;
        std::vector<UsbPadInterface> ifaces = probeVendorGamepadInterfaces(cfg, isReceiver);
        g_usb.free_config_descriptor(cfg);

        if (ifaces.empty()) {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_ignored.insert(key);
            continue;
        }

        auto d = std::make_unique<Device>();
        d->key = key;
        d->bus = bus;
        d->addr = addr;
        d->vid = desc.idVendor;
        d->pid = desc.idProduct;
        d->receiver = isReceiver;
        d->probedIfaces = std::move(ifaces);
        char pathBuf[64];
        std::snprintf(pathBuf, sizeof pathBuf, "usb:%u.%u (%04x:%04x)",
                      bus, addr, desc.idVendor, desc.idProduct);
        d->path = pathBuf;

        XC_LOGI("webos usb pad: found %s %s (%zu iface%s)",
                d->path.c_str(), usbPadProtocolName(d->probedIfaces[0].protocol),
                d->probedIfaces.size(), d->probedIfaces.size() == 1 ? "" : "s");

        Device* raw = d.get();
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_devices.push_back(std::move(d));
        }
        raw->thread = std::thread([raw]() { runDevice(*raw); });
    }

    if (list) g_usb.free_device_list(list, 1);
    g_usb.exit(scanCtx);

    std::vector<std::unique_ptr<Device>> reaped;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (auto it = g_ignored.begin(); it != g_ignored.end(); ) {
            if (!seen.count(*it)) it = g_ignored.erase(it);
            else ++it;
        }
        for (auto it = g_devices.begin(); it != g_devices.end(); ) {
            if ((*it)->dead) {
                if ((*it)->failed && seen.count((*it)->key)) {
                    g_ignored.insert((*it)->key);
                }
                reaped.push_back(std::move(*it));
                it = g_devices.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto& d : reaped) {
        if (d->thread.joinable()) d->thread.join();
    }
}

void scannerLoop() {
    while (g_running) {
        scanOnce();
        for (int i = 0; i < 15 && g_running; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

}  // namespace

void usbPadsStart() {
    if (g_running.load()) return;
    if (!usbPadsEnabled()) return;
    if (access("/dev/bus/usb", R_OK | X_OK) != 0) {
        if (!g_sandboxLogged.exchange(true)) {
            XC_LOGI("webos usb pad: /dev/bus/usb unavailable (Dev Mode sandbox); raw USB driver active only on jailbroken TVs");
        }
        return;
    }
    if (!ensureLibUsb()) return;
    g_running = true;
    g_scanner = std::thread(scannerLoop);
    XC_LOGI("webos usb pad: raw USB scanner started");
}

void usbPadsStop() {
    if (!g_running.exchange(false)) return;
    if (g_scanner.joinable()) g_scanner.join();

    std::vector<std::unique_ptr<Device>> devs;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        devs = std::move(g_devices);
        g_ignored.clear();
    }
    for (auto& d : devs) d->stop = true;
    for (auto& d : devs) {
        if (d->thread.joinable()) d->thread.join();
    }
    XC_LOGI("webos usb pad: raw USB scanner stopped");
}

void setUsbPadSlotRumble(int slot, uint8_t large, uint8_t small) {
    if (slot < 0 || slot >= kMaxUsbPads) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (auto& d : g_devices) {
        if (d->dead) continue;
        for (auto& lp : d->links) {
            if (lp->slot == slot) {
                lp->rumble.store((static_cast<uint32_t>(large) << 8) | small);
                lp->rumbleAsked.store(true);
                return;
            }
        }
    }
}

}  // namespace xc::input
