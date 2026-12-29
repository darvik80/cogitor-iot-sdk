#pragma once

#include <cstdint>
#include <span>

#include "cogitor/core/result.hpp"

namespace cogitor::hal {

enum class SdioResponseType : uint8_t { None, R1, R1b, R2, R3, R4, R5, R6, R7 };

enum class SdioDataDirection : uint8_t { None, Read, Write };

struct SdioConfig {
    uint32_t clock_hz = 400000;
    uint8_t bus_width = 1; ///< 1, 4 or 8 data lines
};

/// One raw SD/SDIO host-controller command. Card initialization and the
/// command protocol stay with the caller.
struct SdioCommand {
    uint8_t index = 0;
    uint32_t arg = 0;
    SdioResponseType response = SdioResponseType::None;
    SdioDataDirection data = SdioDataDirection::None;
    std::span<uint8_t> read_buf{};
    std::span<const uint8_t> write_buf{};
    uint32_t block_size = 512;
    uint32_t timeout_ms = 1000;
};

struct SdioResponse {
    uint32_t words[4] = {};
    uint8_t length = 0; ///< valid words: 0 (None), 1 (short), 4 (R2)
};

namespace detail {

constexpr uint8_t sdio_response_words(SdioResponseType type) noexcept
{
    if (type == SdioResponseType::None) {
        return 0;
    }
    return type == SdioResponseType::R2 ? 4 : 1;
}

inline bool sdio_command_valid(const SdioCommand& cmd) noexcept
{
    if (cmd.index > 63 || cmd.block_size == 0 || cmd.timeout_ms == 0) {
        return false;
    }
    switch (cmd.data) {
    case SdioDataDirection::None:
        return cmd.read_buf.empty() && cmd.write_buf.empty();
    case SdioDataDirection::Read:
        return cmd.write_buf.empty() && !cmd.read_buf.empty() &&
               (cmd.read_buf.size() % cmd.block_size) == 0;
    case SdioDataDirection::Write:
        return cmd.read_buf.empty() && !cmd.write_buf.empty() &&
               (cmd.write_buf.size() % cmd.block_size) == 0;
    }
    return false;
}

} // namespace detail

/// SD/SDIO host bus. Clock, bus width and command/response framing follow the
/// SD Physical Layer; CCB/CMD52/CMD53 interpretation is caller code.
class Sdio {
public:
    virtual ~Sdio() = default;

    virtual Status begin(const SdioConfig& cfg) = 0;

    /// Executes one command, optional data block phase and fills the response.
    /// R1b waits for the card to release the bus until timeout_ms.
    virtual Status send_command(const SdioCommand& cmd, SdioResponse& resp) = 0;
};

} // namespace cogitor::hal
