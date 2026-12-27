/* Host tests for the STM32 example's RAM log ring.
 *
 * The ring exists because a bench usually has a debug probe and no USB-UART, and
 * it is read with `dump_image`, which cannot run code: every invariant that a
 * reader relies on - the bytes are always within capacity, the visible bytes are
 * exactly the newest tail of the stream, a trimmed ring announces itself, and the
 * counters explain the missing head - is checked here instead of on hardware.
 */

#include "harness.hpp"

#include <cstring>
#include <string>
#include <string_view>

#include "board/log_ring.hpp"

namespace {

using cogitor_example::board::LogRing;
using cogitor_example::board::log_ring_append;

constexpr std::size_t kCap = LogRing::kCapacity;
constexpr std::string_view kMarker = LogRing::kTrimMarker;

std::string_view held(const LogRing& ring)
{
    return std::string_view{ring.data, ring.len};
}

/* What the ring promises a reader: content starts after the marker. */
std::string_view visible(const LogRing& ring)
{
    return held(ring).substr(ring.trimmed != 0u ? kMarker.size() : 0u);
}

void test_empty_and_fast_path()
{
    LogRing ring{};
    log_ring_append(ring, "hello\r\n");
    CHECK(held(ring) == "hello\r\n");
    CHECK_EQ_INT(ring.trimmed, 0);
    CHECK_EQ_INT(ring.written, 7);

    log_ring_append(ring, "world\r\n");
    CHECK(held(ring) == "hello\r\nworld\r\n");
    CHECK_EQ_INT(ring.trimmed, 0);
    CHECK_EQ_INT(ring.written, 14);
}

void test_append_until_exactly_full()
{
    LogRing ring{};
    const std::string line(kCap, 'a');
    log_ring_append(ring, line);
    CHECK_EQ_INT(ring.len, kCap);
    CHECK_EQ_INT(ring.trimmed, 0);
    CHECK(visible(ring) == std::string_view{line});

    /* The next byte has nowhere to go, so this is the first trimming append: the
     * marker takes 15 bytes and displaces the oldest content. */
    log_ring_append(ring, "b");
    CHECK(ring.len <= kCap);
    CHECK_EQ_INT(ring.trimmed, 1);
    CHECK(held(ring).substr(0, kMarker.size()) == kMarker);
    CHECK(held(ring).back() == 'b');
    CHECK_EQ_INT(ring.written, kCap + 1u);
    CHECK_EQ_INT(ring.written - visible(ring).size(), 15u + 1u);
}

void test_trim_keeps_the_newest_tail()
{
    LogRing ring{};
    for (int i = 0; i < 60; ++i) {
        log_ring_append(ring, "line\r\n");
    }
    CHECK(ring.len <= kCap);
    /* 60 * 6 = 360 bytes fit without trimming, so the head is still intact. */
    CHECK(held(ring).substr(0, kMarker.size()) != kMarker);
    CHECK_EQ_INT(ring.len, 360u);
    CHECK_EQ_INT(ring.trimmed, 0);

    const std::string filler(kCap - 8u, 'x');
    log_ring_append(ring, filler);
    log_ring_append(ring, "tail\r\n");
    std::string_view text = held(ring);
    CHECK(text.substr(0, kMarker.size()) == kMarker);
    CHECK(text.substr(text.size() - 6u) == "tail\r\n");
    CHECK(text.find('x') != std::string_view::npos);
    CHECK_EQ_INT(ring.trimmed, 2);
}

void test_single_line_larger_than_the_ring()
{
    LogRing ring{};
    std::string huge(kCap * 2u, 'z');
    huge[huge.size() - 1u] = '!';
    log_ring_append(ring, huge);

    CHECK(ring.len <= kCap);
    CHECK(held(ring).back() == '!');
    /* Only the newest bytes survive, so the head is the trim marker. */
    CHECK(held(ring).substr(0, kMarker.size()) == kMarker);
    CHECK_EQ_INT(visible(ring).size(), kCap - kMarker.size());
    CHECK(visible(ring) == std::string_view{huge}.substr(huge.size() - (kCap - kMarker.size())));
    CHECK_EQ_INT(ring.written - visible(ring).size(),
                 static_cast<std::uint32_t>(huge.size() - (kCap - kMarker.size())));
}

void test_never_writes_past_capacity()
{
    LogRing ring{};
    std::memset(ring.data, 0, kCap);
    std::string line(64u, 'q');
    for (int i = 0; i < 500; ++i) {
        line[0] = static_cast<char>('a' + (i % 26));
        log_ring_append(ring, line);
        CHECK(ring.len <= kCap);
        /* The last byte written must be the last byte of the line, wherever it landed. */
        CHECK_EQ_INT(ring.data[ring.len - 1u], line[63u]);
    }
    CHECK(held(ring).substr(0, kMarker.size()) == kMarker);
    CHECK_EQ_INT(ring.written, 500 * 64);
}

/* The one property a probe reader actually needs: the ring holds a contiguous
 * suffix of everything logged, so the lines around a failure stay intact and the
 * lost amount is derivable rather than guessed. */
void test_visible_bytes_are_the_newest_suffix_of_the_stream()
{
    LogRing ring{};
    std::string stream;
    std::string line(97u, '-');
    for (int i = 0; i < 200; ++i) {
        line.resize(static_cast<std::size_t>(1u + static_cast<std::size_t>(i) % 300u));
        for (std::size_t j = 0; j < line.size(); ++j) {
            line[j] = static_cast<char>('A' + ((i + static_cast<int>(j)) % 26));
        }
        log_ring_append(ring, line);
        stream += line;
        CHECK(ring.len <= kCap);
        std::string_view tail = visible(ring);
        CHECK(tail == std::string_view{stream}.substr(stream.size() - tail.size()));
        CHECK_EQ_INT(ring.written, stream.size());
    }
    CHECK(ring.trimmed > 0u);
    CHECK_EQ_INT(ring.written - visible(ring).size(),
                 static_cast<std::uint32_t>(stream.size() - visible(ring).size()));
}

}  // namespace

namespace tests {

void stm32_log_ring()
{
    test_empty_and_fast_path();
    test_append_until_exactly_full();
    test_trim_keeps_the_newest_tail();
    test_single_line_larger_than_the_ring();
    test_never_writes_past_capacity();
    test_visible_bytes_are_the_newest_suffix_of_the_stream();
}

}  // namespace tests
