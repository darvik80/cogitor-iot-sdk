#pragma once

#include <cstdint>
#include <span>

#include "cogitor/core/result.hpp"

namespace cogitor::hal {

/// Geometry of a byte-addressed block medium.
struct BlockDeviceInfo {
    uint64_t capacity = 0;     ///< Usable bytes; a multiple of erase_size.
    uint32_t read_size = 0;    ///< Native read granularity in bytes.
    uint32_t program_size = 0; ///< Native program granularity in bytes.
    uint32_t erase_size = 0;   ///< Erase block size in bytes.
};

/// Block medium (NOR/NAND flash, SD card). read() and program() accept any
/// byte range within capacity and let the medium handle partial native units;
/// program() only clears bits unless the medium is rewritable. erase()
/// requires address and size aligned to info().erase_size and leaves bytes 0xFF.
class BlockDevice {
public:
    virtual ~BlockDevice() = default;

    virtual BlockDeviceInfo info() const = 0;
    virtual Status read(uint64_t address, std::span<uint8_t> dst) = 0;
    virtual Status program(uint64_t address, std::span<const uint8_t> src) = 0;
    virtual Status erase(uint64_t address, uint64_t size) = 0;
    virtual Status sync() = 0;
};

} // namespace cogitor::hal
