#include "cogitor/fs/sd_card.hpp"

#include <algorithm>
#include <cstring>

#include "cogitor/hal/system.hpp"

namespace cogitor::fs {

namespace {

constexpr uint32_t kSectorSize = 512;
constexpr uint32_t kEraseSize = kSectorSize * 8u;
constexpr uint32_t kR1ErrorMask = 0xFFF80000u;
constexpr uint32_t kR1ReadyForData = 1u << 8u;
constexpr uint32_t kR1StateMask = 0xFu << 9u;
constexpr uint32_t kR1StateTran = 4u << 9u;

bool deadline_passed(uint32_t now, uint32_t deadline) noexcept
{
    return static_cast<int32_t>(now - deadline) >= 0;
}

bool r1_failed(uint32_t word) noexcept
{
    return (word & kR1ErrorMask) != 0u;
}

} // namespace

SdCardBlockDevice::SdCardBlockDevice(hal::Sdio& sdio, const SdCardConfig& cfg) noexcept
    : sdio_(sdio), cfg_(cfg)
{
}

SdCardBlockDevice::~SdCardBlockDevice()
{
    deinit();
}

void SdCardBlockDevice::deinit() noexcept
{
    initialized_ = false;
    info_ = SdCardInfo{};
    capacity_ = 0;
}

Status SdCardBlockDevice::send(uint8_t index, uint32_t arg, hal::SdioResponseType type,
                               hal::SdioResponse* out)
{
    hal::SdioCommand cmd{};
    cmd.index = index;
    cmd.arg = arg;
    cmd.response = type;
    cmd.timeout_ms = cfg_.timeout_ms != 0u ? cfg_.timeout_ms : 1u;
    hal::SdioResponse resp{};
    const Status st = sdio_.send_command(cmd, resp);
    if (st != Status::Ok) {
        return st;
    }
    if (out != nullptr) {
        *out = resp;
    }
    if ((type == hal::SdioResponseType::R1 || type == hal::SdioResponseType::R1b) &&
        r1_failed(resp.words[0])) {
        return Status::IoError;
    }
    return Status::Ok;
}

Status SdCardBlockDevice::app_command(uint8_t index, uint32_t arg,
                                      hal::SdioResponseType type, hal::SdioResponse* out)
{
    const Status st = send(55, static_cast<uint32_t>(info_.rca) << 16u,
                           hal::SdioResponseType::R1);
    if (st != Status::Ok) {
        return st;
    }
    return send(index, arg, type, out);
}

Status SdCardBlockDevice::wait_ready()
{
    const uint32_t timeout = cfg_.timeout_ms != 0u ? cfg_.timeout_ms : 1u;
    const uint32_t start = hal::now_ms();
    for (;;) {
        hal::SdioResponse resp{};
        const Status st = send(13, static_cast<uint32_t>(info_.rca) << 16u,
                               hal::SdioResponseType::R1, &resp);
        if (st != Status::Ok) {
            return st;
        }
        const uint32_t status = resp.words[0];
        if ((status & kR1ReadyForData) != 0u &&
            (status & kR1StateMask) == kR1StateTran) {
            return Status::Ok;
        }
        if (deadline_passed(hal::now_ms(), start + timeout)) {
            return Status::Timeout;
        }
    }
}

Status SdCardBlockDevice::read_sector(uint32_t sector, uint8_t (&buf)[kSectorSize])
{
    const uint32_t arg = info_.high_capacity ? sector : sector * kSectorSize;
    hal::SdioCommand cmd{};
    cmd.index = 17;
    cmd.arg = arg;
    cmd.response = hal::SdioResponseType::R1;
    cmd.data = hal::SdioDataDirection::Read;
    cmd.read_buf = std::span<uint8_t>(buf, kSectorSize);
    cmd.block_size = kSectorSize;
    cmd.timeout_ms = cfg_.timeout_ms;
    hal::SdioResponse resp{};
    const Status st = sdio_.send_command(cmd, resp);
    if (st != Status::Ok) {
        return st;
    }
    return r1_failed(resp.words[0]) ? Status::IoError : Status::Ok;
}

Status SdCardBlockDevice::write_sector(uint32_t sector, const uint8_t (&buf)[kSectorSize])
{
    const uint32_t arg = info_.high_capacity ? sector : sector * kSectorSize;
    hal::SdioCommand cmd{};
    cmd.index = 24;
    cmd.arg = arg;
    cmd.response = hal::SdioResponseType::R1;
    cmd.data = hal::SdioDataDirection::Write;
    cmd.write_buf = std::span<const uint8_t>(buf, kSectorSize);
    cmd.block_size = kSectorSize;
    cmd.timeout_ms = cfg_.timeout_ms;
    hal::SdioResponse resp{};
    const Status st = sdio_.send_command(cmd, resp);
    if (st != Status::Ok) {
        return st;
    }
    if (r1_failed(resp.words[0])) {
        return Status::IoError;
    }
    return wait_ready();
}

Status SdCardBlockDevice::init()
{
    deinit();
    if (cfg_.init_clock_hz == 0u || cfg_.max_clock_hz == 0u ||
        (cfg_.bus_width != 1u && cfg_.bus_width != 4u) || cfg_.init_timeout_ms == 0u ||
        cfg_.timeout_ms == 0u) {
        return Status::InvalidArg;
    }

    Status st = sdio_.begin(hal::SdioConfig{cfg_.init_clock_hz, 1});
    if (st != Status::Ok) {
        return st;
    }
    st = send(0, 0, hal::SdioResponseType::None);
    if (st != Status::Ok) {
        return st;
    }

    bool v2 = false;
    hal::SdioResponse r7{};
    st = send(8, 0x1AAu, hal::SdioResponseType::R7, &r7);
    if (st == Status::Ok) {
        if ((r7.words[0] & 0xFFFu) != 0x1AAu) {
            return Status::IoError;
        }
        v2 = true;
    } else if (st != Status::Timeout && st != Status::Unsupported) {
        return st;
    }
    info_.version = v2 ? 2u : 1u;

    const uint32_t hcs = v2 ? 0x40000000u : 0u;
    uint32_t ocr = 0;
    const uint32_t init_start = hal::now_ms();
    for (;;) {
        hal::SdioResponse cmd55{};
        st = send(55, 0, hal::SdioResponseType::R1, &cmd55);
        if (st != Status::Ok) {
            return st;
        }
        hal::SdioResponse acmd41{};
        st = send(41, hcs | 0x00FF8000u, hal::SdioResponseType::R3, &acmd41);
        if (st != Status::Ok) {
            return st;
        }
        ocr = acmd41.words[0];
        if ((ocr & 0x80000000u) != 0u) {
            break;
        }
        if (deadline_passed(hal::now_ms(), init_start + cfg_.init_timeout_ms)) {
            return Status::Timeout;
        }
    }
    info_.high_capacity = (ocr & 0x40000000u) != 0u;

    st = send(2, 0, hal::SdioResponseType::R2);
    if (st != Status::Ok) {
        return st;
    }

    hal::SdioResponse r6{};
    st = send(3, 0, hal::SdioResponseType::R6, &r6);
    if (st != Status::Ok) {
        return st;
    }
    info_.rca = static_cast<uint16_t>(r6.words[0] >> 16u);

    hal::SdioResponse csd{};
    st = send(9, static_cast<uint32_t>(info_.rca) << 16u,
              hal::SdioResponseType::R2, &csd);
    if (st != Status::Ok) {
        return st;
    }
    const uint32_t w0 = csd.words[0];
    const uint32_t w1 = csd.words[1];
    const uint32_t w2 = csd.words[2];
    const uint32_t version = w0 >> 30u;
    uint64_t sectors = 0;
    if (version == 1u) {
        const uint32_t c_size = ((w1 & 0x3Fu) << 16u) | (w2 >> 16u);
        sectors = (static_cast<uint64_t>(c_size) + 1u) * 1024u;
    } else {
        const uint32_t read_bl_len = (w1 >> 16u) & 0xFu;
        const uint32_t c_size = ((w1 & 0x3FFu) << 2u) | (w2 >> 30u);
        const uint32_t c_size_mult = (w2 >> 15u) & 0x7u;
        const uint32_t shift = c_size_mult + 2u + read_bl_len;
        if (read_bl_len < 9u || shift < 9u || shift > 31u) {
            return Status::IoError;
        }
        sectors = (static_cast<uint64_t>(c_size) + 1u) << (shift - 9u);
    }
    if (sectors > UINT32_MAX) {
        return Status::IoError;
    }
    info_.sectors = static_cast<uint32_t>(sectors);

    st = send(7, static_cast<uint32_t>(info_.rca) << 16u, hal::SdioResponseType::R1b);
    if (st != Status::Ok) {
        return st;
    }

    const uint8_t width = cfg_.bus_width;
    if (width == 4u) {
        st = app_command(6, 2u, hal::SdioResponseType::R1);
        if (st != Status::Ok) {
            return st;
        }
    }
    st = sdio_.begin(hal::SdioConfig{cfg_.max_clock_hz, width});
    if (st != Status::Ok) {
        return st;
    }
    if (!info_.high_capacity) {
        st = send(16, kSectorSize, hal::SdioResponseType::R1);
        if (st != Status::Ok) {
            return st;
        }
    }

    const uint64_t bytes = info_.capacity_bytes();
    capacity_ = static_cast<uint32_t>(bytes - (bytes % kEraseSize));
    initialized_ = true;
    return Status::Ok;
}

hal::BlockDeviceInfo SdCardBlockDevice::info() const
{
    if (!initialized_) {
        return {};
    }
    hal::BlockDeviceInfo out{};
    out.capacity = capacity_;
    out.read_size = kSectorSize;
    out.program_size = kSectorSize;
    out.erase_size = kEraseSize;
    return out;
}

Status SdCardBlockDevice::read(uint64_t address, std::span<uint8_t> dst)
{
    if (!initialized_) {
        return Status::Closed;
    }
    if (dst.empty()) {
        return Status::Ok;
    }
    if (address > capacity_ || dst.size() > capacity_ - address) {
        return Status::InvalidArg;
    }
    uint8_t sector_buf[kSectorSize];
    size_t done = 0;
    while (done < dst.size()) {
        const uint64_t pos = address + done;
        const uint32_t sector = static_cast<uint32_t>(pos / kSectorSize);
        const uint32_t offset = static_cast<uint32_t>(pos % kSectorSize);
        const size_t chunk = std::min<size_t>(dst.size() - done, kSectorSize - offset);
        const Status st = read_sector(sector, sector_buf);
        if (st != Status::Ok) {
            return st;
        }
        std::memcpy(dst.data() + done, sector_buf + offset, chunk);
        done += chunk;
    }
    return Status::Ok;
}

Status SdCardBlockDevice::program(uint64_t address, std::span<const uint8_t> src)
{
    if (!initialized_) {
        return Status::Closed;
    }
    if (src.empty()) {
        return Status::Ok;
    }
    if (address > capacity_ || src.size() > capacity_ - address) {
        return Status::InvalidArg;
    }
    uint8_t sector_buf[kSectorSize];
    size_t done = 0;
    while (done < src.size()) {
        const uint64_t pos = address + done;
        const uint32_t sector = static_cast<uint32_t>(pos / kSectorSize);
        const uint32_t offset = static_cast<uint32_t>(pos % kSectorSize);
        const size_t chunk = std::min<size_t>(src.size() - done, kSectorSize - offset);
        if (offset == 0u && chunk == kSectorSize) {
            std::memcpy(sector_buf, src.data() + done, kSectorSize);
        } else {
            const Status st = read_sector(sector, sector_buf);
            if (st != Status::Ok) {
                return st;
            }
            std::memcpy(sector_buf + offset, src.data() + done, chunk);
        }
        const Status st = write_sector(sector, sector_buf);
        if (st != Status::Ok) {
            return st;
        }
        done += chunk;
    }
    return Status::Ok;
}

Status SdCardBlockDevice::erase(uint64_t address, uint64_t size)
{
    if (!initialized_) {
        return Status::Closed;
    }
    if ((address % kEraseSize) != 0u || (size % kEraseSize) != 0u ||
        address > capacity_ || size > capacity_ - address) {
        return Status::InvalidArg;
    }
    uint8_t erased[kSectorSize];
    std::memset(erased, 0xFF, sizeof(erased));
    for (uint64_t pos = address; pos < address + size; pos += kSectorSize) {
        const uint32_t sector = static_cast<uint32_t>(pos / kSectorSize);
        const Status st = write_sector(sector, erased);
        if (st != Status::Ok) {
            return st;
        }
    }
    return Status::Ok;
}

Status SdCardBlockDevice::sync()
{
    return initialized_ ? Status::Ok : Status::Closed;
}

} // namespace cogitor::fs
