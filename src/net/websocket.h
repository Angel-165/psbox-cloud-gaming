// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Portable RFC 6455 WebSocket client (ws:// and wss://) over xc::net::Socket + mbedTLS.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace xc::net {

struct WebSocketFrame {
    enum class Type : uint8_t {
        Text   = 0x1,
        Binary = 0x2,
        Close  = 0x8,
        Ping   = 0x9,
        Pong   = 0xA,
    };

    Type type = Type::Text;
    std::string text;
    std::vector<uint8_t> data;
    uint16_t closeCode = 0;
};

// Abstract byte-stream transport seam so offline tests can verify RFC 6455
// framing, handshake validation, and signaling without real sockets or TLS.
class IWebSocketTransport {
public:
    virtual ~IWebSocketTransport() = default;
    virtual bool connect(const std::string& host, int port, bool useTls, int timeoutMs, std::string& err) = 0;
    // Returns >0 bytes written, 0 on would-block, -1 on error/closed.
    virtual int write(const uint8_t* data, size_t len, std::string& err) = 0;
    // Waits up to timeoutMs; returns >0 bytes read, 0 on timeout, -1 on EOF/error.
    virtual int read(uint8_t* out, size_t cap, int timeoutMs, std::string& err) = 0;
    virtual void close() = 0;
    virtual bool isConnected() const = 0;
};

struct WebSocketOptions {
    int connectTimeoutMs = 10000;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string extraCaPath;
    bool verifyTls = true;
};

class WebSocketClient {
public:
    using TransportFactory = std::function<std::unique_ptr<IWebSocketTransport>()>;

    WebSocketClient();
    explicit WebSocketClient(std::unique_ptr<IWebSocketTransport> transport);
    ~WebSocketClient();

    WebSocketClient(const WebSocketClient&) = delete;
    WebSocketClient& operator=(const WebSocketClient&) = delete;

    bool connect(const std::string& url, const WebSocketOptions& opts, std::string& err);
    bool connect(const std::string& url, std::string& err) {
        return connect(url, WebSocketOptions{}, err);
    }

    bool isOpen() const;
    bool sendText(const std::string& text, std::string& err);
    bool sendBinary(const uint8_t* data, size_t len, std::string& err);
    bool sendBinary(const std::vector<uint8_t>& data, std::string& err) {
        return sendBinary(data.data(), data.size(), err);
    }
    bool sendPing(const std::vector<uint8_t>& payload, std::string& err);

    // Polls for the next complete Text, Binary, or Close frame.
    // Ping frames are automatically answered with masked Pong frames.
    // Returns true if a frame was placed in `out`.
    // Returns false with empty `err` on timeout, or non-empty `err` on failure/EOF.
    bool poll(WebSocketFrame& out, int timeoutMs, std::string& err);

    void close(uint16_t code = 1000, const std::string& reason = {});

    // RFC 6455 utilities
    static std::string computeAcceptKey(const std::string& clientKey);
    static bool parseWsUrl(const std::string& url, bool& outTls, std::string& outHost, int& outPort, std::string& outPath);
    static std::vector<uint8_t> encodeClientFrame(uint8_t opcode, const uint8_t* payload, size_t len,
                                                  const uint8_t maskKey[4], bool fin = true);

private:
    bool sendFrame(uint8_t opcode, const uint8_t* payload, size_t len, std::string& err);
    bool writeAll(const uint8_t* data, size_t len, std::string& err);
    bool tryDecodeFrame(std::vector<uint8_t>& buf, uint8_t& outOpcode, bool& outFin,
                        std::vector<uint8_t>& outPayload, std::string& err);

    std::unique_ptr<IWebSocketTransport> transport_;
    std::atomic<bool> open_{false};
    std::atomic<bool> closeSent_{false};
    mutable std::mutex sendMutex_;
    mutable std::mutex recvMutex_;
    std::vector<uint8_t> rxBuf_;
    bool hasFragment_ = false;
    uint8_t fragmentOpcode_ = 0;
    std::vector<uint8_t> fragmentBuf_;
};

using WssClient = WebSocketClient;

}  // namespace xc::net
