#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace cogitor_example::board {

/// Keeps the console log in RAM so a debug probe can read it back.
///
/// The board's console is USART1, which needs a USB-UART adapter that a bench
/// often does not have; the ring holds the same bytes, so `dump_image` or GDB
/// on `g_log_ring` shows what the firmware tried to say. Layout is
/// `data`, then `len`, then `written`, then `trimmed` at fixed offsets for that
/// reason: `written - (len - 15)` is the count of bytes the ring no longer holds.
struct LogRing {
    static constexpr std::size_t kCapacity = 8192u;
    /// Marks that the oldest lines are gone, so a reader knows the first
    /// fragment is not the start of the boot log.
    static constexpr std::string_view kTrimMarker = "[log trimmed]\r\n";

    char data[kCapacity];
    /// Bytes currently held; always within capacity.
    std::size_t len = 0u;
    /// Bytes ever appended, so `written - (len - marker)` is what was evicted.
    std::uint32_t written = 0u;
    /// Appends that evicted the oldest bytes.
    std::uint32_t trimmed = 0u;
};

/// Appends one line, evicting the oldest bytes when the ring is full.
///
/// A line longer than the space left after the trim marker is cut from its
/// head, because the tail of a line is the newest information in it.
inline void log_ring_append(LogRing& ring, std::string_view line) noexcept
{
    constexpr std::size_t kMarker = LogRing::kTrimMarker.size();
    constexpr std::size_t kKeep = LogRing::kCapacity - kMarker;

    ring.written += static_cast<std::uint32_t>(line.size());

    if (ring.len + line.size() <= LogRing::kCapacity) {
        std::memcpy(ring.data + ring.len, line.data(), line.size());
        ring.len += line.size();
        return;
    }

    // Newest bytes of what is already there, then the new line, after the marker.
    const std::size_t take = line.size() < kKeep ? line.size() : kKeep;
    std::size_t carry = kKeep - take;
    if (carry > ring.len) {
        carry = ring.len;
    }

    std::memmove(ring.data + kMarker, ring.data + (ring.len - carry), carry);
    std::memcpy(ring.data, LogRing::kTrimMarker.data(), kMarker);
    std::memcpy(ring.data + kMarker + carry, line.data() + (line.size() - take), take);

    ring.len = kMarker + carry + take;
    ++ring.trimmed;
}

}  // namespace cogitor_example::board
