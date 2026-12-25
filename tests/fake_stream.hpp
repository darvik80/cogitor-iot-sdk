#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cogitor/hal/stream.hpp"

namespace test {

using namespace cogitor;

inline uint32_t g_fake_now = 0;

inline uint32_t fake_now() noexcept
{
    return g_fake_now;
}

class FakeStream final : public hal::Stream {
public:
    Status open_status = Status::Ok;
    Status read_error = Status::Ok;
    bool write_ok = true;
    bool is_open_ = false;
    int open_count = 0;
    int close_count = 0;
    int write_count = 0;
    std::string opened_host;
    uint16_t opened_port = 0;
    std::vector<uint8_t> tx;
    std::deque<uint8_t> rx;

    Status open(std::string_view host, uint16_t port, uint32_t) override
    {
        ++open_count;
        opened_host.assign(host);
        opened_port = port;
        if (open_status != Status::Ok) {
            return open_status;
        }
        is_open_ = true;
        return Status::Ok;
    }

    void close() noexcept override
    {
        if (is_open_) {
            ++close_count;
        }
        is_open_ = false;
    }

    bool is_open() const noexcept override { return is_open_; }

    Result<size_t> read(std::span<uint8_t> dst, uint32_t) override
    {
        if (!is_open_) {
            return Status::Closed;
        }
        if (read_error != Status::Ok) {
            return read_error;
        }
        if (rx.empty()) {
            return size_t{0};
        }
        const size_t n = std::min(dst.size(), rx.size());
        for (size_t i = 0; i < n; ++i) {
            dst[i] = rx.front();
            rx.pop_front();
        }
        return n;
    }

    bool write(std::span<const uint8_t> head, std::span<const uint8_t> tail) override
    {
        if (!write_ok) {
            return false;
        }
        ++write_count;
        tx.insert(tx.end(), head.begin(), head.end());
        tx.insert(tx.end(), tail.begin(), tail.end());
        return true;
    }

    void feed(std::initializer_list<uint8_t> bytes)
    {
        rx.insert(rx.end(), bytes.begin(), bytes.end());
    }

    void feed(std::string_view text)
    {
        rx.insert(rx.end(), text.begin(), text.end());
    }

    void feed(std::span<const uint8_t> bytes)
    {
        rx.insert(rx.end(), bytes.begin(), bytes.end());
    }

    void clear_tx() { tx.clear(); }
    std::string tx_text() const
    {
        return std::string(tx.begin(), tx.end());
    }
};

inline void put_varint(std::vector<uint8_t>& out, uint32_t value)
{
    do {
        uint8_t byte = static_cast<uint8_t>(value % 128u);
        value /= 128u;
        if (value > 0u) {
            byte = static_cast<uint8_t>(byte | 0x80u);
        }
        out.push_back(byte);
    } while (value > 0u);
}

inline void put_u16(std::vector<uint8_t>& out, uint16_t value)
{
    out.push_back(static_cast<uint8_t>(value >> 8u));
    out.push_back(static_cast<uint8_t>(value & 0xFFu));
}

inline void put_str(std::vector<uint8_t>& out, std::string_view s)
{
    put_u16(out, static_cast<uint16_t>(s.size()));
    out.insert(out.end(), s.begin(), s.end());
}

inline void feed_connack(FakeStream& s, uint8_t reason = 0)
{
    s.feed({0x20u, 0x03u, 0x00u, reason, 0x00u});
}

inline void feed_suback(FakeStream& s, uint16_t pid, size_t count, uint8_t reason = 0)
{
    std::vector<uint8_t> p;
    p.push_back(0x90u);
    put_varint(p, static_cast<uint32_t>(2u + 1u + count));
    put_u16(p, pid);
    p.push_back(0x00u);
    for (size_t i = 0; i < count; ++i) {
        p.push_back(reason);
    }
    s.feed(p);
}

inline void feed_unsuback(FakeStream& s, uint16_t pid, size_t count, uint8_t reason = 0)
{
    std::vector<uint8_t> p;
    p.push_back(0xB0u);
    put_varint(p, static_cast<uint32_t>(2u + 1u + count));
    put_u16(p, pid);
    p.push_back(0x00u);
    for (size_t i = 0; i < count; ++i) {
        p.push_back(reason);
    }
    s.feed(p);
}

inline void feed_puback(FakeStream& s, uint16_t pid, bool rejected = false)
{
    if (!rejected) {
        s.feed({0x40u, 0x02u, static_cast<uint8_t>(pid >> 8u),
                static_cast<uint8_t>(pid & 0xFFu)});
        return;
    }
    std::vector<uint8_t> p;
    p.push_back(0x40u);
    put_varint(p, 3u);
    put_u16(p, pid);
    p.push_back(0x80u);
    s.feed(p);
}

inline void feed_pingresp(FakeStream& s)
{
    s.feed({0xD0u, 0x00u});
}

inline void feed_publish(FakeStream& s, std::string_view topic, std::string_view payload,
                         uint8_t qos = 0, uint16_t pid = 0, bool retain = false)
{
    std::vector<uint8_t> p;
    const size_t remaining = 2u + topic.size() + (qos == 1 ? 2u : 0u) + 1u + payload.size();
    p.push_back(static_cast<uint8_t>(0x30u | (qos == 1 ? 0x02u : 0u) | (retain ? 0x01u : 0u)));
    put_varint(p, static_cast<uint32_t>(remaining));
    put_str(p, topic);
    if (qos == 1) {
        put_u16(p, pid);
    }
    p.push_back(0x00u);
    p.insert(p.end(), payload.begin(), payload.end());
    s.feed(p);
}

inline bool tx_contains(const FakeStream& s, std::string_view needle)
{
    if (needle.empty()) {
        return true;
    }
    return std::search(s.tx.begin(), s.tx.end(), needle.begin(), needle.end(),
                       [](uint8_t a, char b) { return a == static_cast<uint8_t>(b); }) !=
           s.tx.end();
}

struct TxFrame {
    uint8_t type = 0;
    uint8_t flags = 0;
    size_t offset = 0;
    size_t total = 0;
};

inline std::vector<TxFrame> parse_tx(const FakeStream& s)
{
    std::vector<TxFrame> frames;
    size_t pos = 0;
    while (pos + 2u <= s.tx.size()) {
        const size_t start = pos;
        const uint8_t first = s.tx[pos++];
        uint32_t remaining = 0;
        uint32_t mult = 1;
        bool complete = false;
        for (int i = 0; i < 4 && pos < s.tx.size(); ++i) {
            const uint8_t b = s.tx[pos++];
            remaining += static_cast<uint32_t>(b & 0x7Fu) * mult;
            if ((b & 0x80u) == 0u) {
                complete = true;
                break;
            }
            mult *= 128u;
        }
        if (!complete || pos + remaining > s.tx.size()) {
            break;
        }
        frames.push_back(TxFrame{static_cast<uint8_t>(first >> 4u),
                                 static_cast<uint8_t>(first & 0x0Fu), start,
                                 pos + remaining - start});
        pos += remaining;
    }
    return frames;
}

inline size_t count_tx_type(const FakeStream& s, uint8_t type)
{
    size_t n = 0;
    for (const TxFrame& f : parse_tx(s)) {
        if (f.type == type) {
            ++n;
        }
    }
    return n;
}

struct TxPublish {
    std::string topic;
    std::string payload;
    uint8_t qos = 0;
    bool retain = false;
};

inline std::vector<TxPublish> parse_tx_publishes(const FakeStream& s)
{
    std::vector<TxPublish> out;
    size_t pos = 0;
    while (pos + 2u <= s.tx.size()) {
        const uint8_t first = s.tx[pos++];
        uint32_t remaining = 0;
        uint32_t mult = 1;
        bool complete = false;
        for (int i = 0; i < 4 && pos < s.tx.size(); ++i) {
            const uint8_t b = s.tx[pos++];
            remaining += static_cast<uint32_t>(b & 0x7Fu) * mult;
            if ((b & 0x80u) == 0u) {
                complete = true;
                break;
            }
            mult *= 128u;
        }
        if (!complete || pos + remaining > s.tx.size()) {
            break;
        }
        const size_t body = pos;
        const size_t end = pos + remaining;
        pos = end;
        if ((first >> 4u) != 3u) {
            continue;
        }
        const uint8_t flags = static_cast<uint8_t>(first & 0x0Fu);
        const uint8_t qos = static_cast<uint8_t>((flags >> 1u) & 0x03u);
        size_t p = body;
        if (end - p < 2u) {
            continue;
        }
        const size_t topic_len = (static_cast<size_t>(s.tx[p]) << 8u) |
                                 static_cast<size_t>(s.tx[p + 1u]);
        p += 2u;
        if (topic_len > end - p) {
            continue;
        }
        TxPublish pub;
        pub.topic.assign(reinterpret_cast<const char*>(s.tx.data() + p), topic_len);
        p += topic_len;
        pub.qos = qos;
        pub.retain = (flags & 0x01u) != 0u;
        if (qos == 1u) {
            if (end - p < 2u) {
                continue;
            }
            p += 2u;
        }
        uint32_t props = 0;
        uint32_t pmult = 1;
        bool props_done = false;
        for (int i = 0; i < 4 && p < end; ++i) {
            const uint8_t b = s.tx[p++];
            props += static_cast<uint32_t>(b & 0x7Fu) * pmult;
            if ((b & 0x80u) == 0u) {
                props_done = true;
                break;
            }
            pmult *= 128u;
        }
        if (!props_done || props > end - p) {
            continue;
        }
        p += props;
        pub.payload.assign(reinterpret_cast<const char*>(s.tx.data() + p), end - p);
        out.push_back(std::move(pub));
    }
    return out;
}

inline const TxPublish* find_last_tx_publish(const std::vector<TxPublish>& pubs,
                                             std::string_view topic)
{
    for (size_t i = pubs.size(); i-- > 0;) {
        if (pubs[i].topic == topic) {
            return &pubs[i];
        }
    }
    return nullptr;
}

inline std::string_view tx_payload_or_empty(const TxPublish* pub)
{
    return pub != nullptr ? std::string_view(pub->payload)
                          : std::string_view{};
}

} // namespace test
