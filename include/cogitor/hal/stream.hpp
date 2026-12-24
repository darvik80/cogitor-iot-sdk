#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/result.hpp"

namespace cogitor::hal {

/// Byte-oriented TCP-like link. Blocking calls take a bounded timeout and may be
/// implemented by the port on a worker task; only the Loop thread calls them.
class Stream {
public:
    virtual ~Stream() = default;

    virtual Status open(std::string_view host, uint16_t port, uint32_t timeout_ms) = 0;
    virtual void close() noexcept = 0;
    virtual bool is_open() const noexcept = 0;

    /// Value >0: bytes stored; 0: timeout with no data; Closed/IoError: link lost.
    virtual Result<size_t> read(std::span<uint8_t> dst, uint32_t timeout_ms) = 0;

    /// Writes head then tail as one unit; scatter lets a PUBLISH avoid a copy.
    virtual bool write(std::span<const uint8_t> head,
                       std::span<const uint8_t> tail = {}) = 0;
};

} // namespace cogitor::hal
