#include "cogitor/hal/esp32.hpp"

#include <cstring>

#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "soc/soc_caps.h"

namespace cogitor::hal::esp32 {

#if SOC_SDMMC_HOST_SUPPORTED

namespace {

Status map_sd_error(esp_err_t err) noexcept
{
    switch (err) {
    case ESP_OK:                   return Status::Ok;
    case ESP_ERR_TIMEOUT:          return Status::Timeout;
    case ESP_ERR_INVALID_ARG:      return Status::InvalidArg;
    case ESP_ERR_INVALID_SIZE:     return Status::Unsupported;
    case ESP_ERR_NO_MEM:           return Status::NoMem;
    case ESP_ERR_NOT_SUPPORTED:    return Status::Unsupported;
    case ESP_ERR_INVALID_CRC:      return Status::IoError;
    case ESP_ERR_INVALID_RESPONSE: return Status::IoError;
    default:                       return Status::IoError;
    }
}

bool pin_valid(int pin) noexcept
{
    return pin >= 0 && pin < GPIO_PIN_COUNT && GPIO_IS_VALID_GPIO(pin);
}

bool optional_pin_valid(int pin) noexcept
{
    return pin == -1 || pin_valid(pin);
}

int response_flags(SdioResponseType type) noexcept
{
    switch (type) {
    case SdioResponseType::None: return SCF_RSP_R0;
    case SdioResponseType::R1:   return SCF_RSP_R1;
    case SdioResponseType::R1b:  return SCF_RSP_R1B | SCF_WAIT_BUSY;
    case SdioResponseType::R2:   return SCF_RSP_R2;
    case SdioResponseType::R3:   return SCF_RSP_R3;
    case SdioResponseType::R4:   return SCF_RSP_R4;
    case SdioResponseType::R5:   return SCF_RSP_R5;
    case SdioResponseType::R6:   return SCF_RSP_R6;
    case SdioResponseType::R7:   return SCF_RSP_R7;
    }
    return 0;
}

} // namespace

Sdio::~Sdio()
{
    close();
}

void Sdio::close() noexcept
{
    if (slot_ready_) {
        (void)sdmmc_host_deinit_slot(pins_.slot);
        slot_ready_ = false;
    }
    started_ = false;
}

Status Sdio::begin(const SdioConfig& cfg)
{
    close();
    if (cfg.clock_hz == 0u) {
        return Status::InvalidArg;
    }
    if (cfg.bus_width != 1u && cfg.bus_width != 4u && cfg.bus_width != 8u) {
        return Status::InvalidArg;
    }
    if (pins_.slot != SDMMC_HOST_SLOT_0 && pins_.slot != SDMMC_HOST_SLOT_1) {
        return Status::InvalidArg;
    }
    if (!pin_valid(pins_.clk) || !pin_valid(pins_.cmd) || !pin_valid(pins_.d0)) {
        return Status::InvalidArg;
    }
    if (!optional_pin_valid(pins_.d1) || !optional_pin_valid(pins_.d2) ||
        !optional_pin_valid(pins_.d3) || !optional_pin_valid(pins_.d4) ||
        !optional_pin_valid(pins_.d5) || !optional_pin_valid(pins_.d6) ||
        !optional_pin_valid(pins_.d7)) {
        return Status::InvalidArg;
    }
    if (cfg.bus_width >= 4u && (pins_.d1 < 0 || pins_.d2 < 0 || pins_.d3 < 0)) {
        return Status::InvalidArg;
    }
    if (cfg.bus_width == 8u &&
        (pins_.d4 < 0 || pins_.d5 < 0 || pins_.d6 < 0 || pins_.d7 < 0)) {
        return Status::InvalidArg;
    }

    esp_err_t err = sdmmc_host_init();
    if (err != ESP_OK) {
        return map_sd_error(err);
    }

    sdmmc_slot_config_t slot{};
    slot.clk = static_cast<gpio_num_t>(pins_.clk);
    slot.cmd = static_cast<gpio_num_t>(pins_.cmd);
    slot.d0 = static_cast<gpio_num_t>(pins_.d0);
    slot.d1 = static_cast<gpio_num_t>(pins_.d1);
    slot.d2 = static_cast<gpio_num_t>(pins_.d2);
    slot.d3 = static_cast<gpio_num_t>(pins_.d3);
    slot.d4 = static_cast<gpio_num_t>(pins_.d4);
    slot.d5 = static_cast<gpio_num_t>(pins_.d5);
    slot.d6 = static_cast<gpio_num_t>(pins_.d6);
    slot.d7 = static_cast<gpio_num_t>(pins_.d7);
    slot.cd = GPIO_NUM_NC;
    slot.wp = GPIO_NUM_NC;
    slot.width = cfg.bus_width;
    slot.flags = 0;

    err = sdmmc_host_init_slot(pins_.slot, &slot);
    if (err != ESP_OK) {
        return map_sd_error(err);
    }
    slot_ready_ = true;

    uint32_t khz = cfg.clock_hz / 1000u;
    if (khz == 0u) {
        khz = 1u;
    }
    err = sdmmc_host_set_card_clk(pins_.slot, khz);
    if (err == ESP_OK) {
        err = sdmmc_host_set_bus_width(pins_.slot, cfg.bus_width);
    }
    if (err != ESP_OK) {
        close();
        return map_sd_error(err);
    }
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

    const bool has_data = cmd.data != SdioDataDirection::None;
    const bool is_read = cmd.data == SdioDataDirection::Read;
    const size_t total = has_data
        ? (is_read ? cmd.read_buf.size() : cmd.write_buf.size())
        : 0u;
    if (has_data && total >= 4u && (total % 4u) != 0u) {
        return Status::Unsupported;
    }

    uint8_t* bounce = nullptr;
    size_t aligned_total = 0;
    if (has_data) {
        aligned_total = (total + 3u) & ~static_cast<size_t>(3u);
        bounce = static_cast<uint8_t*>(heap_caps_aligned_alloc(
            4u, aligned_total, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
        if (bounce == nullptr) {
            return Status::NoMem;
        }
        if (is_read) {
            std::memset(bounce, 0, aligned_total);
        } else {
            std::memcpy(bounce, cmd.write_buf.data(), total);
            if (aligned_total > total) {
                std::memset(bounce + total, 0, aligned_total - total);
            }
        }
    }

    sdmmc_command_t ocmd{};
    ocmd.opcode = cmd.index;
    ocmd.arg = cmd.arg;
    ocmd.data = bounce;
    ocmd.datalen = total;
    ocmd.buflen = aligned_total;
    ocmd.blklen = cmd.block_size;
    ocmd.timeout_ms = cmd.timeout_ms;
    ocmd.error = ESP_OK;
    int flags = response_flags(cmd.response);
    if (has_data) {
        flags |= SCF_CMD_ADTC;
        if (is_read) {
            flags |= SCF_CMD_READ;
        }
    } else {
        flags |= SCF_CMD_AC;
    }
    ocmd.flags = flags;

    esp_err_t err = sdmmc_host_do_transaction(pins_.slot, &ocmd);
    if (err == ESP_OK) {
        err = ocmd.error;
    }
    if (err == ESP_OK) {
        resp.length = detail::sdio_response_words(cmd.response);
        if (resp.length == 4) {
            resp.words[0] = ocmd.response[0];
            resp.words[1] = ocmd.response[1];
            resp.words[2] = ocmd.response[2];
            resp.words[3] = ocmd.response[3];
        } else if (resp.length == 1) {
            resp.words[0] = ocmd.response[0];
        }
        if (has_data && is_read) {
            std::memcpy(cmd.read_buf.data(), bounce, total);
        }
    }
    if (bounce != nullptr) {
        heap_caps_free(bounce);
    }
    return map_sd_error(err);
}

#else

Sdio::~Sdio() = default;
void Sdio::close() noexcept { started_ = false; }
Status Sdio::begin(const SdioConfig&) { started_ = false; return Status::Unsupported; }
Status Sdio::send_command(const SdioCommand&, SdioResponse& resp)
{
    resp = SdioResponse{};
    return Status::Unsupported;
}

#endif

} // namespace cogitor::hal::esp32
