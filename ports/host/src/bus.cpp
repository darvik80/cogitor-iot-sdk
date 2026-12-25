#include "cogitor/hal/host.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>

namespace cogitor::hal::host {

Status FakePwm::begin(const PwmConfig& cfg)
{
    ++begin_count_;
    begun_ = false;
    if (cfg.frequency_hz == 0 || cfg.duty_bp > kPwmDutyMax) {
        return Status::InvalidArg;
    }
    if (error_ != Status::Ok) {
        return error_;
    }
    cfg_ = cfg;
    frequency_hz_ = cfg.frequency_hz;
    duty_bp_ = cfg.duty_bp;
    enabled_ = false;
    begun_ = true;
    return Status::Ok;
}

Status FakePwm::set_frequency(uint32_t frequency_hz)
{
    if (!begun_) {
        return Status::Closed;
    }
    if (frequency_hz == 0) {
        return Status::InvalidArg;
    }
    if (error_ != Status::Ok) {
        return error_;
    }
    frequency_hz_ = frequency_hz;
    ++frequency_writes_;
    return Status::Ok;
}

Status FakePwm::set_duty(uint16_t duty_bp)
{
    if (!begun_) {
        return Status::Closed;
    }
    if (duty_bp > kPwmDutyMax) {
        return Status::InvalidArg;
    }
    if (error_ != Status::Ok) {
        return error_;
    }
    duty_bp_ = duty_bp;
    ++duty_writes_;
    return Status::Ok;
}

Status FakePwm::set_enabled(bool enabled)
{
    if (!begun_) {
        return Status::Closed;
    }
    if (error_ != Status::Ok) {
        return error_;
    }
    enabled_ = enabled;
    ++enable_writes_;
    return Status::Ok;
}

void FakePwm::reset()
{
    cfg_ = PwmConfig{};
    begun_ = false;
    frequency_hz_ = 0;
    duty_bp_ = 0;
    enabled_ = false;
    error_ = Status::Ok;
    begin_count_ = 0;
    frequency_writes_ = 0;
    duty_writes_ = 0;
    enable_writes_ = 0;
}

Status FakeEncoder::begin(const EncoderConfig& cfg)
{
    ++begin_count_;
    begun_ = false;
    if (cfg.counts_per_rev == 0) {
        return Status::InvalidArg;
    }
    if (error_ != Status::Ok) {
        return error_;
    }
    cfg_ = cfg;
    counts_ = 0;
    begun_ = true;
    return Status::Ok;
}

Result<int32_t> FakeEncoder::position()
{
    if (!begun_) {
        return Status::Closed;
    }
    if (error_ != Status::Ok) {
        return error_;
    }
    if (!cfg_.inverted) {
        return counts_;
    }
    const int64_t negated = -static_cast<int64_t>(counts_);
    if (negated > std::numeric_limits<int32_t>::max()) {
        return std::numeric_limits<int32_t>::max();
    }
    if (negated < std::numeric_limits<int32_t>::min()) {
        return std::numeric_limits<int32_t>::min();
    }
    return static_cast<int32_t>(negated);
}

Status FakeEncoder::reset()
{
    if (!begun_) {
        return Status::Closed;
    }
    if (error_ != Status::Ok) {
        return error_;
    }
    counts_ = 0;
    ++reset_count_;
    return Status::Ok;
}

void FakeEncoder::add_counts(int32_t delta) noexcept
{
    const int64_t sum = static_cast<int64_t>(counts_) + delta;
    if (sum > std::numeric_limits<int32_t>::max()) {
        counts_ = std::numeric_limits<int32_t>::max();
    } else if (sum < std::numeric_limits<int32_t>::min()) {
        counts_ = std::numeric_limits<int32_t>::min();
    } else {
        counts_ = static_cast<int32_t>(sum);
    }
}

Status FakeSpi::begin(const SpiConfig& cfg)
{
    ++begin_count_;
    begun_ = false;
    if (cfg.clock_hz == 0 || static_cast<uint8_t>(cfg.mode) > 3) {
        return Status::InvalidArg;
    }
    cfg_ = cfg;
    begun_ = true;
    return Status::Ok;
}

Status FakeSpi::transfer(std::span<const uint8_t> tx, std::span<uint8_t> rx)
{
    if (!begun_) {
        return Status::Closed;
    }
    if (tx.empty() && rx.empty()) {
        return Status::Ok;
    }
    if (!tx.empty() && !rx.empty() && tx.size() != rx.size()) {
        return Status::InvalidArg;
    }
    tx_log_.insert(tx_log_.end(), tx.begin(), tx.end());
    if (rx.empty()) {
        return Status::Ok;
    }
    for (size_t i = 0; i < rx.size(); ++i) {
        uint8_t value = read_fill_;
        if (rx_pos_ < rx_queue_.size()) {
            value = rx_queue_[rx_pos_++];
        } else if (loopback_ && i < tx.size()) {
            value = tx[i];
        }
        rx[i] = value;
        rx_consumed_.push_back(value);
    }
    if (rx_pos_ == rx_queue_.size()) {
        rx_queue_.clear();
        rx_pos_ = 0;
    }
    return Status::Ok;
}

void FakeSpi::queue_rx(std::span<const uint8_t> data)
{
    rx_queue_.insert(rx_queue_.end(), data.begin(), data.end());
}

void FakeSpi::reset()
{
    cfg_ = SpiConfig{};
    begun_ = false;
    begin_count_ = 0;
    loopback_ = false;
    read_fill_ = 0xFF;
    rx_queue_.clear();
    rx_pos_ = 0;
    tx_log_.clear();
    rx_consumed_.clear();
}

Status FakeI2c::begin(const I2cConfig& cfg)
{
    ++begin_count_;
    begun_ = false;
    if (cfg.clock_hz == 0) {
        return Status::InvalidArg;
    }
    cfg_ = cfg;
    begun_ = true;
    return Status::Ok;
}

Status FakeI2c::check_ready(uint8_t address) const noexcept
{
    if (!begun_) {
        return Status::Closed;
    }
    if (address > 0x7F) {
        return Status::InvalidArg;
    }
    if (error_ != Status::Ok) {
        return error_;
    }
    return Status::Ok;
}

bool FakeI2c::present(uint8_t address) const noexcept
{
    return std::find(absent_.begin(), absent_.end(), address) == absent_.end();
}

Status FakeI2c::write(uint8_t address, std::span<const uint8_t> data)
{
    const Status ready = check_ready(address);
    if (ready != Status::Ok) {
        return ready;
    }
    last_address_ = address;
    writes_.push_back(std::vector<uint8_t>(data.begin(), data.end()));
    return present(address) ? Status::Ok : Status::NotFound;
}

Status FakeI2c::read(uint8_t address, std::span<uint8_t> dst)
{
    if (!begun_) {
        return Status::Closed;
    }
    if (address > 0x7F) {
        return Status::InvalidArg;
    }
    if (error_ != Status::Ok) {
        return error_;
    }
    last_address_ = address;
    if (dst.empty()) {
        return Status::Ok;
    }
    if (!present(address)) {
        return Status::NotFound;
    }
    for (uint8_t& byte : dst) {
        uint8_t value = read_fill_;
        if (rx_pos_ < rx_queue_.size()) {
            value = rx_queue_[rx_pos_++];
        }
        byte = value;
        rx_consumed_.push_back(value);
    }
    if (rx_pos_ == rx_queue_.size()) {
        rx_queue_.clear();
        rx_pos_ = 0;
    }
    return Status::Ok;
}

Status FakeI2c::write_read(uint8_t address, std::span<const uint8_t> tx,
                           std::span<uint8_t> rx)
{
    if (tx.empty() && rx.empty()) {
        return write(address, {});
    }
    if (rx.empty()) {
        return write(address, tx);
    }
    if (tx.empty()) {
        return read(address, rx);
    }
    const Status ready = check_ready(address);
    if (ready != Status::Ok) {
        return ready;
    }
    last_address_ = address;
    writes_.push_back(std::vector<uint8_t>(tx.begin(), tx.end()));
    if (!present(address)) {
        return Status::NotFound;
    }
    for (uint8_t& byte : rx) {
        uint8_t value = read_fill_;
        if (rx_pos_ < rx_queue_.size()) {
            value = rx_queue_[rx_pos_++];
        }
        byte = value;
        rx_consumed_.push_back(value);
    }
    if (rx_pos_ == rx_queue_.size()) {
        rx_queue_.clear();
        rx_pos_ = 0;
    }
    return Status::Ok;
}

void FakeI2c::set_present(uint8_t address, bool is_present)
{
    if (is_present) {
        absent_.erase(std::remove(absent_.begin(), absent_.end(), address), absent_.end());
    } else if (std::find(absent_.begin(), absent_.end(), address) == absent_.end()) {
        absent_.push_back(address);
    }
}

void FakeI2c::queue_rx(std::span<const uint8_t> data)
{
    rx_queue_.insert(rx_queue_.end(), data.begin(), data.end());
}

void FakeI2c::reset()
{
    cfg_ = I2cConfig{};
    begun_ = false;
    begin_count_ = 0;
    error_ = Status::Ok;
    read_fill_ = 0xFF;
    last_address_ = 0;
    absent_.clear();
    rx_queue_.clear();
    rx_pos_ = 0;
    writes_.clear();
    rx_consumed_.clear();
}

Status FakeSdio::begin(const SdioConfig& cfg)
{
    ++begin_count_;
    begun_ = false;
    if (cfg.clock_hz == 0 ||
        (cfg.bus_width != 1 && cfg.bus_width != 4 && cfg.bus_width != 8)) {
        return Status::InvalidArg;
    }
    cfg_ = cfg;
    begun_ = true;
    return Status::Ok;
}

Status FakeSdio::send_command(const SdioCommand& cmd, SdioResponse& resp)
{
    if (!begun_) {
        return Status::Closed;
    }
    if (!detail::sdio_command_valid(cmd)) {
        return Status::InvalidArg;
    }
    if (next_error_ != Status::Ok) {
        const Status err = next_error_;
        next_error_ = Status::Ok;
        return err;
    }
    const uint8_t words = detail::sdio_response_words(cmd.response);
    if (cmd.response == SdioResponseType::R1b && busy_) {
        return Status::Timeout;
    }
    FakeSdioCall call{};
    call.index = cmd.index;
    call.arg = cmd.arg;
    call.response = cmd.response;
    call.data = cmd.data;
    call.block_size = cmd.block_size;
    call.timeout_ms = cmd.timeout_ms;
    call.data_len = cmd.data == SdioDataDirection::Read
        ? cmd.read_buf.size()
        : (cmd.data == SdioDataDirection::Write ? cmd.write_buf.size() : 0);
    calls_.push_back(call);

    resp = SdioResponse{};
    if (response_pos_ < responses_.size()) {
        resp = responses_[response_pos_++];
    }
    resp.length = words;
    if (cmd.data == SdioDataDirection::Read) {
        for (size_t i = 0; i < cmd.read_buf.size(); ++i) {
            cmd.read_buf[i] = static_cast<uint8_t>((cmd.arg + i) & 0xFFu);
        }
    } else if (cmd.data == SdioDataDirection::Write) {
        write_log_.insert(write_log_.end(), cmd.write_buf.begin(), cmd.write_buf.end());
    }
    return Status::Ok;
}

void FakeSdio::push_response(const SdioResponse& resp)
{
    responses_.push_back(resp);
}

void FakeSdio::reset()
{
    cfg_ = SdioConfig{};
    begun_ = false;
    begin_count_ = 0;
    busy_ = false;
    next_error_ = Status::Ok;
    responses_.clear();
    response_pos_ = 0;
    calls_.clear();
    write_log_.clear();
}

} // namespace cogitor::hal::host
