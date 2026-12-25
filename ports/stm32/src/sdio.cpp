#include "cogitor/hal/stm32.hpp"

#include "chip.hpp"

namespace cogitor::hal::stm32 {

namespace {

constexpr uint32_t kSdioSpinLimit = 2000000u;

#if defined(STM32H743xx)

using SdioRegs = SDMMC_TypeDef;

constexpr uint32_t kStaClearAll = 0x1FFFFFFFu;
constexpr uint32_t kCmdTrans = SDMMC_CMD_CMDTRANS;
constexpr uint32_t kCmdCpsmen = SDMMC_CMD_CPSMEN;
constexpr uint32_t kCmdWaitShort = SDMMC_CMD_WAITRESP_0;
constexpr uint32_t kCmdWaitLong = SDMMC_CMD_WAITRESP_0 | SDMMC_CMD_WAITRESP_1;
constexpr uint32_t kClkcrWide4 = SDMMC_CLKCR_WIDBUS_0;
constexpr uint32_t kClkcrWide8 = SDMMC_CLKCR_WIDBUS_1;
constexpr uint32_t kDctrlDtdir = SDMMC_DCTRL_DTDIR;

#define COG_STA(name) SDMMC_STA_##name

#else

using SdioRegs = SDIO_TypeDef;

constexpr uint32_t kStaClearAllF4 = 0x00C007FFu;
constexpr uint32_t kCmdCpsmen = SDIO_CMD_CPSMEN;
constexpr uint32_t kCmdWaitShort = SDIO_CMD_WAITRESP_0;
constexpr uint32_t kCmdWaitLong = SDIO_CMD_WAITRESP_0 | SDIO_CMD_WAITRESP_1;
constexpr uint32_t kClkcrWide4 = SDIO_CLKCR_WIDBUS_0;
constexpr uint32_t kClkcrWide8 = SDIO_CLKCR_WIDBUS_1;
constexpr uint32_t kDctrlDten = SDIO_DCTRL_DTEN;
constexpr uint32_t kDctrlDtdir = SDIO_DCTRL_DTDIR;

#define COG_STA(name) SDIO_STA_##name

#endif

SdioRegs* resolve_sdio(Sdio::Instance inst) noexcept
{
#if defined(STM32H743xx)
    switch (inst) {
    case Sdio::Instance::Sdio1:
        RCC->AHB3ENR |= RCC_AHB3ENR_SDMMC1EN;
        (void)RCC->AHB3ENR;
        return SDMMC1;
    case Sdio::Instance::Sdio2:
        RCC->AHB2ENR |= RCC_AHB2ENR_SDMMC2EN;
        (void)RCC->AHB2ENR;
        return SDMMC2;
    }
    return nullptr;
#else
    if (inst == Sdio::Instance::Sdio1) {
        RCC->APB2ENR |= RCC_APB2ENR_SDIOEN;
        (void)RCC->APB2ENR;
        return SDIO;
    }
    return nullptr;
#endif
}

uint32_t clear_mask() noexcept
{
#if defined(STM32H743xx)
    return kStaClearAll;
#else
    return kStaClearAllF4;
#endif
}

bool block_log2(uint32_t block_size, uint32_t& out) noexcept
{
    if (block_size == 0u || block_size > 16384u ||
        (block_size & (block_size - 1u)) != 0u) {
        return false;
    }
    uint32_t log = 0u;
    while ((1u << log) < block_size) {
        ++log;
    }
    out = log;
    return true;
}

uint32_t data_timer_ticks(uint32_t clock_hz, uint32_t timeout_ms) noexcept
{
    if (clock_hz == 0u || timeout_ms == 0u) {
        return 1u;
    }
    uint64_t ticks = (static_cast<uint64_t>(clock_hz) * timeout_ms) / 1000u;
    if (ticks == 0u) {
        ticks = 1u;
    }
    if (ticks > 0xFFFFFFFFu) {
        ticks = 0xFFFFFFFFu;
    }
    return static_cast<uint32_t>(ticks);
}

bool rx_word_ready(uint32_t sta) noexcept
{
#if defined(STM32H743xx)
    return (sta & COG_STA(RXFIFOE)) == 0u;
#else
    return (sta & COG_STA(RXDAVL)) != 0u;
#endif
}

Status data_error(uint32_t sta) noexcept
{
    if ((sta & COG_STA(DTIMEOUT)) != 0u) {
        return Status::Timeout;
    }
    if ((sta & (COG_STA(DCRCFAIL) | COG_STA(TXUNDERR) | COG_STA(RXOVERR))) != 0u) {
        return Status::IoError;
    }
#if !defined(STM32H743xx)
    if ((sta & SDIO_STA_STBITERR) != 0u) {
        return Status::IoError;
    }
#endif
    return Status::Ok;
}

bool expired(uint32_t deadline) noexcept
{
    return static_cast<int32_t>(clock_now_ms() - deadline) >= 0;
}

Status wait_command(SdioRegs* regs, SdioResponseType type, uint32_t timeout_ms,
                    SdioResponse& resp) noexcept
{
    const bool none = type == SdioResponseType::None;
    const bool forgive_crc = type == SdioResponseType::R3 || type == SdioResponseType::R4;
    const uint32_t deadline = clock_now_ms() + timeout_ms;
    uint32_t spins = kSdioSpinLimit;
    for (;;) {
        const uint32_t sta = regs->STA;
        if (none) {
            if ((sta & COG_STA(CMDSENT)) != 0u) {
                regs->ICR = COG_STA(CMDSENT);
                return Status::Ok;
            }
        } else if ((sta & COG_STA(CMDREND)) != 0u) {
            if (type == SdioResponseType::R2) {
                resp.words[0] = regs->RESP1;
                resp.words[1] = regs->RESP2;
                resp.words[2] = regs->RESP3;
                resp.words[3] = regs->RESP4;
                resp.length = 4;
            } else {
                resp.words[0] = regs->RESP1;
                resp.length = 1;
            }
            regs->ICR = COG_STA(CMDREND);
            return Status::Ok;
        } else if ((sta & COG_STA(CCRCFAIL)) != 0u) {
            if (forgive_crc) {
                regs->ICR = COG_STA(CCRCFAIL) | COG_STA(CMDREND);
                resp.words[0] = regs->RESP1;
                resp.length = 1;
                return Status::Ok;
            }
            regs->ICR = COG_STA(CCRCFAIL);
            return Status::IoError;
        }

        if ((sta & COG_STA(CTIMEOUT)) != 0u) {
            regs->ICR = COG_STA(CTIMEOUT);
            return Status::Timeout;
        }
        if (expired(deadline) || --spins == 0u) {
            regs->ICR = clear_mask();
            return Status::Timeout;
        }
    }
}

Status transfer_data(SdioRegs* regs, SdioDataDirection dir,
                     std::span<uint8_t> read_buf,
                     std::span<const uint8_t> write_buf) noexcept
{
    const size_t total = dir == SdioDataDirection::Read ? read_buf.size()
                                                        : write_buf.size();
    const size_t words = (total + 3u) / 4u;
    size_t done = 0;
    Status st = Status::Ok;

    if (dir == SdioDataDirection::Write) {
        while (done < words) {
            uint32_t spins = kSdioSpinLimit;
            uint32_t sta = 0;
            for (;;) {
                sta = regs->STA;
                st = data_error(sta);
                if (st != Status::Ok) {
                    break;
                }
                if ((sta & COG_STA(TXFIFOHE)) != 0u) {
                    break;
                }
                if (--spins == 0u) {
                    st = Status::Timeout;
                    break;
                }
            }
            if (st != Status::Ok) {
                break;
            }
            size_t batch = words - done;
            if (batch > 8u) {
                batch = 8u;
            }
            for (size_t i = 0; i < batch; ++i) {
                const size_t off = (done + i) * 4u;
                uint32_t word = 0;
                for (size_t b = 0; b < 4u; ++b) {
                    if (off + b < total) {
                        word |= static_cast<uint32_t>(write_buf[off + b]) << (8u * b);
                    }
                }
                regs->FIFO = word;
            }
            done += batch;
            if ((sta & COG_STA(DBCKEND)) != 0u) {
                regs->ICR = COG_STA(DBCKEND);
            }
        }
    } else {
        while (done < words) {
            uint32_t spins = kSdioSpinLimit;
            uint32_t sta = 0;
            for (;;) {
                sta = regs->STA;
                st = data_error(sta);
                if (st != Status::Ok) {
                    break;
                }
                if (rx_word_ready(sta)) {
                    break;
                }
                if (--spins == 0u) {
                    st = Status::Timeout;
                    break;
                }
            }
            if (st != Status::Ok) {
                break;
            }
            const uint32_t word = regs->FIFO;
            const size_t off = done * 4u;
            for (size_t b = 0; b < 4u; ++b) {
                if (off + b < total) {
                    read_buf[off + b] = static_cast<uint8_t>(word >> (8u * b));
                }
            }
            ++done;
            if ((sta & COG_STA(DBCKEND)) != 0u) {
                regs->ICR = COG_STA(DBCKEND);
            }
        }
    }

    if (st == Status::Ok) {
        uint32_t spins = kSdioSpinLimit;
        for (;;) {
            const uint32_t sta = regs->STA;
            st = data_error(sta);
            if (st != Status::Ok) {
                break;
            }
            if ((sta & COG_STA(DATAEND)) != 0u) {
                regs->ICR = COG_STA(DATAEND) | COG_STA(DBCKEND);
                break;
            }
            if (--spins == 0u) {
                // All payload words moved; late end-of-transfer flags are harmless.
                break;
            }
        }
    }
    return st;
}

void reset_data_path(SdioRegs* regs) noexcept
{
    regs->DCTRL = 0u;
#if defined(STM32H743xx)
    regs->CMD &= ~kCmdTrans;
#endif
    regs->ICR = clear_mask();
}

} // namespace

Status Sdio::begin(const SdioConfig& cfg)
{
    started_ = false;
    clock_hz_ = 0u;
    if (kernel_hz_ == 0u || cfg.clock_hz == 0u) {
        return Status::InvalidArg;
    }
    uint32_t width = 0u;
    if (cfg.bus_width == 1u) {
        width = 0u;
    } else if (cfg.bus_width == 4u) {
        width = kClkcrWide4;
    } else if (cfg.bus_width == 8u) {
        width = kClkcrWide8;
    } else {
        return Status::InvalidArg;
    }

    SdioRegs* regs = resolve_sdio(instance_);
    if (regs == nullptr) {
        return Status::Unsupported;
    }

    uint32_t clkcr = width;
#if defined(STM32H743xx)
    const uint64_t denom = static_cast<uint64_t>(cfg.clock_hz) * 2u;
    uint64_t div = (static_cast<uint64_t>(kernel_hz_) + denom - 1u) / denom;
    if (div == 0u) {
        div = 1u;
    }
    if (div > 0x3FFu) {
        return Status::Unsupported;
    }
    clkcr |= static_cast<uint32_t>(div) | SDMMC_CLKCR_HWFC_EN;
#else
    const uint64_t want = (static_cast<uint64_t>(kernel_hz_) + cfg.clock_hz - 1u) /
                          cfg.clock_hz;
    const uint64_t div = want > 2u ? want - 2u : 0u;
    if (div > 255u) {
        return Status::Unsupported;
    }
    clkcr |= static_cast<uint32_t>(div) | SDIO_CLKCR_CLKEN;
#endif

    regs->POWER = 3u;
    regs->CLKCR = clkcr;
    regs->ICR = clear_mask();
    regs->DCTRL = 0u;
#if defined(STM32H743xx)
    regs->IDMACTRL = 0u;
    regs->CMD &= ~kCmdTrans;
#endif
    clock_hz_ = cfg.clock_hz;
    started_ = true;
    return Status::Ok;
}

Status Sdio::send_command(const SdioCommand& cmd, SdioResponse& resp)
{
    resp = SdioResponse{};
    if (!started_) {
        return Status::Closed;
    }
    if (!detail::sdio_command_valid(cmd)) {
        return Status::InvalidArg;
    }

    SdioRegs* regs = resolve_sdio(instance_);
    if (regs == nullptr) {
        return Status::Unsupported;
    }

    const bool has_data = cmd.data != SdioDataDirection::None;
    uint32_t block_log = 0u;
    size_t total = 0;
    if (has_data) {
        if (!block_log2(cmd.block_size, block_log)) {
            return Status::Unsupported;
        }
        total = cmd.data == SdioDataDirection::Read ? cmd.read_buf.size()
                                                    : cmd.write_buf.size();
        if (total == 0u || total > 0x01FFFFFFu) {
            return Status::Unsupported;
        }
    }

#if defined(STM32H743xx)
    {
        uint32_t spins = kSdioSpinLimit;
        while ((regs->STA & SDMMC_STA_CPSMACT) != 0u) {
            if (--spins == 0u) {
                return Status::Busy;
            }
        }
    }
#endif

    regs->ICR = clear_mask();
    regs->ARG = cmd.arg;

    uint32_t cmd_reg = static_cast<uint32_t>(cmd.index) & 0x3Fu;
    if (cmd.response != SdioResponseType::None) {
        cmd_reg |= cmd.response == SdioResponseType::R2 ? kCmdWaitLong : kCmdWaitShort;
    }
    cmd_reg |= kCmdCpsmen;

    if (has_data) {
        regs->DTIMER = data_timer_ticks(clock_hz_, cmd.timeout_ms);
        regs->DLEN = static_cast<uint32_t>(total);
        regs->DCTRL = (block_log << 4u) |
                      (cmd.data == SdioDataDirection::Read ? kDctrlDtdir : 0u);
#if defined(STM32H743xx)
        regs->IDMACTRL = 0u;
        cmd_reg |= kCmdTrans;
#else
        if (cmd.data == SdioDataDirection::Read) {
            regs->DCTRL = (block_log << 4u) | kDctrlDtdir | kDctrlDten;
        }
#endif
    }

    regs->CMD = cmd_reg;
    Status st = wait_command(regs, cmd.response, cmd.timeout_ms, resp);
    if (st != Status::Ok) {
        if (has_data) {
            reset_data_path(regs);
        }
        return st;
    }

    if (has_data) {
#if !defined(STM32H743xx)
        if (cmd.data == SdioDataDirection::Write) {
            regs->DTIMER = data_timer_ticks(clock_hz_, cmd.timeout_ms);
            regs->DLEN = static_cast<uint32_t>(total);
            regs->DCTRL = (block_log << 4u) | kDctrlDten;
        }
#endif
        st = transfer_data(regs, cmd.data, cmd.read_buf, cmd.write_buf);
        reset_data_path(regs);
    }
    return st;
}

} // namespace cogitor::hal::stm32

#undef COG_STA
