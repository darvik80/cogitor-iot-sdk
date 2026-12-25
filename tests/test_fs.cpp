#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "cogitor/core/function_ref.hpp"
#include "cogitor/fs/filesystem.hpp"
#include "cogitor/fs/sd_card.hpp"
#include "cogitor/hal/block_device.hpp"
#include "cogitor/hal/host.hpp"
#include "cogitor/hal/sdio.hpp"
#include "harness.hpp"

#ifdef COGITOR_FS_HAVE_LITTLEFS
#include "cogitor/fs/littlefs_volume.hpp"
#endif
#ifdef COGITOR_FS_HAVE_SPIFFS
#include "cogitor/fs/spiffs_volume.hpp"
#endif

namespace tests {

namespace {

using namespace cogitor;
using namespace cogitor::fs;
using namespace cogitor::hal;
using namespace cogitor::hal::host;

struct DirCollector {
    std::vector<DirEntry> entries;
    size_t limit = static_cast<size_t>(-1);

    bool on_entry(const DirEntry& entry)
    {
        entries.push_back(entry);
        return entries.size() < limit;
    }

    const DirEntry* find(const char* name) const
    {
        for (const DirEntry& entry : entries) {
            if (std::strcmp(entry.name, name) == 0) {
                return &entry;
            }
        }
        return nullptr;
    }
};

[[maybe_unused]] Status list_dir(FileSystem& fs, std::string_view path, DirCollector& out)
{
    out.entries.clear();
    return fs.list_dir(path, cogitor::bind<&DirCollector::on_entry>(&out));
}

[[maybe_unused]] bool bytes_equal(std::span<const uint8_t> a, std::string_view b)
{
    return a.size() == b.size() &&
           (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
}

[[maybe_unused]] std::vector<uint8_t> read_file_bytes(FileSystem& fs, std::string_view path,
                                                      Status& st)
{
    std::vector<uint8_t> out;
    FileInfo info{};
    st = fs.stat(path, info);
    if (st != Status::Ok) {
        return out;
    }
    OpenOptions opts{};
    opts.access = FileAccess::Read;
    FileId id = kInvalidFile;
    st = fs.open(path, opts, id);
    if (st != Status::Ok) {
        return out;
    }
    uint8_t buf[128];
    for (;;) {
        const Result<size_t> r = fs.read(id, std::span<uint8_t>(buf, sizeof(buf)));
        if (!r) {
            st = r.status();
            break;
        }
        if (r.value() == 0u) {
            break;
        }
        out.insert(out.end(), buf, buf + r.value());
    }
    const Status close_st = fs.close(id);
    if (st == Status::Ok) {
        st = close_st;
    }
    return out;
}

[[maybe_unused]] Status write_file_bytes(FileSystem& fs, std::string_view path,
                                         std::span<const uint8_t> data)
{
    OpenOptions opts{};
    opts.access = FileAccess::Write;
    opts.create = true;
    opts.truncate = true;
    FileId id = kInvalidFile;
    Status st = fs.open(path, opts, id);
    if (st != Status::Ok) {
        return st;
    }
    size_t done = 0;
    while (done < data.size()) {
        const Result<size_t> w = fs.write(id, data.subspan(done));
        if (!w) {
            st = w.status();
            break;
        }
        if (w.value() == 0u) {
            st = Status::Full;
            break;
        }
        done += w.value();
    }
    const Status close_st = fs.close(id);
    if (st == Status::Ok) {
        st = close_st;
    }
    return st;
}

// ---- MemoryBlockDevice --------------------------------------------------

void test_memory_block_device()
{
    MemoryBlockDevice dev(10000, 4096, 4, 2);
    const BlockDeviceInfo info = dev.info();
    CHECK_EQ_INT(info.capacity, 8192);
    CHECK_EQ_INT(info.erase_size, 4096);
    CHECK_EQ_INT(info.read_size, 4);
    CHECK_EQ_INT(info.program_size, 2);
    CHECK_EQ_INT(dev.data().size(), 8192);
    CHECK(dev.read_calls() == 0 && dev.program_calls() == 0 &&
          dev.erase_calls() == 0 && dev.sync_calls() == 0);

    for (size_t i = 0; i < dev.data().size(); ++i) {
        if (dev.data()[i] != 0xFFu) {
            CHECK(false);
            break;
        }
    }

    const uint8_t pattern[6] = {1, 2, 3, 4, 5, 6};
    CHECK(dev.program(10, std::span<const uint8_t>(pattern, 6)) == Status::Ok);
    CHECK_EQ_INT(dev.program_calls(), 1);
    uint8_t out[8] = {};
    CHECK(dev.read(9, std::span<uint8_t>(out, 8)) == Status::Ok);
    CHECK_EQ_INT(dev.read_calls(), 1);
    CHECK(out[0] == 0xFF);
    CHECK(out[1] == 1 && out[2] == 2 && out[3] == 3 && out[4] == 4 &&
          out[5] == 5 && out[6] == 6 && out[7] == 0xFF);

    CHECK(dev.read(0, std::span<uint8_t>()) == Status::Ok);
    CHECK(dev.program(0, std::span<const uint8_t>()) == Status::Ok);
    CHECK_EQ_INT(dev.read_calls(), 1);
    CHECK_EQ_INT(dev.program_calls(), 1);
    CHECK(dev.program(8191, std::span<const uint8_t>(pattern, 2)) == Status::InvalidArg);
    CHECK(dev.read(8192, std::span<uint8_t>(out, 1)) == Status::InvalidArg);
    CHECK(dev.read(UINT64_MAX, std::span<uint8_t>(out, 1)) == Status::InvalidArg);
    CHECK(dev.program(UINT64_MAX, std::span<const uint8_t>(pattern, 1)) == Status::InvalidArg);
    CHECK_EQ_INT(dev.read_calls(), 1);
    CHECK_EQ_INT(dev.program_calls(), 1);

    CHECK(dev.erase(10, 4096) == Status::InvalidArg);
    CHECK(dev.erase(4096, 4096) == Status::Ok);
    CHECK_EQ_INT(dev.erase_calls(), 1);
    for (uint64_t i = 0; i < 8192; ++i) {
        const uint8_t want = (i < 4096) ? 0xFFu : 0xFFu;
        if (i >= 10 && i < 16) {
            continue;
        }
        if (dev.data()[static_cast<size_t>(i)] != want) {
            CHECK(false);
            break;
        }
    }
    for (uint64_t i = 10; i < 16; ++i) {
        CHECK(dev.data()[static_cast<size_t>(i)] == static_cast<uint8_t>(i - 9));
    }
    CHECK(dev.erase(4096, 0) == Status::Ok);
    CHECK(dev.erase(8192, 4096) == Status::InvalidArg);
    CHECK(dev.erase(4096, 8192) == Status::InvalidArg);
    CHECK(dev.erase(4096, 4095) == Status::InvalidArg);

    CHECK(dev.sync() == Status::Ok);
    CHECK_EQ_INT(dev.sync_calls(), 1);
    dev.set_error(Status::IoError);
    CHECK(dev.read(0, std::span<uint8_t>(out, 1)) == Status::IoError);
    CHECK(dev.program(0, std::span<const uint8_t>(pattern, 1)) == Status::IoError);
    CHECK(dev.erase(0, 4096) == Status::IoError);
    CHECK(dev.sync() == Status::IoError);
    CHECK_EQ_INT(dev.read_calls(), 1);
    CHECK_EQ_INT(dev.program_calls(), 1);
    CHECK_EQ_INT(dev.erase_calls(), 1);
    CHECK_EQ_INT(dev.sync_calls(), 2);
    dev.set_error(Status::Ok);

    dev.fill(0x11);
    bool filled = true;
    for (uint8_t b : dev.data()) {
        if (b != 0x11u) {
            filled = false;
            break;
        }
    }
    CHECK(filled);
    dev.clear_counters();
    CHECK(dev.read_calls() == 0 && dev.program_calls() == 0 &&
          dev.erase_calls() == 0 && dev.sync_calls() == 0);

    MemoryBlockDevice normalized(0, 0, 0, 0);
    CHECK_EQ_INT(normalized.info().capacity, 0);
    CHECK_EQ_INT(normalized.info().read_size, 1);
    CHECK_EQ_INT(normalized.info().program_size, 1);
    CHECK_EQ_INT(normalized.info().erase_size, 1);
}

// ---- Simulated SD card --------------------------------------------------

class SimulatedSdio final : public Sdio {
public:
    struct Call {
        uint8_t index = 0;
        uint32_t arg = 0;
        SdioResponseType response = SdioResponseType::None;
        SdioDataDirection data = SdioDataDirection::None;
        uint32_t block_size = 0;
        size_t data_len = 0;
    };

    SimulatedSdio()
    {
        configure_card(true, true, 1024);
    }

    void configure_card(bool v2, bool high_capacity, uint32_t sectors)
    {
        v2_support_ = v2;
        high_capacity_ = v2 && high_capacity;
        sectors_ = sectors;
        storage_.assign(static_cast<size_t>(sectors) * 512u, 0xFFu);
        build_csd();
        begun_ = false;
        app_expected_ = false;
        rca_ = 0x1234;
    }

    void clear_log()
    {
        calls_.clear();
        begins_.clear();
        counts_.fill(0);
        total_commands_ = 0;
    }

    void fail_next_r1() noexcept { fail_r1_next_ = true; }

    Status begin(const SdioConfig& cfg) override
    {
        begins_.push_back(cfg);
        if (cfg.clock_hz == 0 ||
            (cfg.bus_width != 1 && cfg.bus_width != 4 && cfg.bus_width != 8)) {
            return Status::InvalidArg;
        }
        if (next_begin_error_ != Status::Ok) {
            const Status err = next_begin_error_;
            next_begin_error_ = Status::Ok;
            return err;
        }
        cfg_ = cfg;
        begun_ = true;
        return Status::Ok;
    }

    Status send_command(const SdioCommand& cmd, SdioResponse& resp) override
    {
        ++total_commands_;
        ++counts_[cmd.index];
        if (!begun_) {
            return Status::Closed;
        }
        if (!hal::detail::sdio_command_valid(cmd)) {
            return Status::InvalidArg;
        }
        if (next_error_ != Status::Ok &&
            (error_index_ == 0xFF || error_index_ == cmd.index)) {
            const Status err = next_error_;
            next_error_ = Status::Ok;
            return err;
        }
        if (record_) {
            Call call{};
            call.index = cmd.index;
            call.arg = cmd.arg;
            call.response = cmd.response;
            call.data = cmd.data;
            call.block_size = cmd.block_size;
            call.data_len = cmd.data == SdioDataDirection::Read
                                ? cmd.read_buf.size()
                                : (cmd.data == SdioDataDirection::Write
                                       ? cmd.write_buf.size()
                                       : 0u);
            calls_.push_back(call);
        }

        resp = SdioResponse{};
        resp.length = hal::detail::sdio_response_words(cmd.response);
        if (fail_r1_next_ &&
            (cmd.response == SdioResponseType::R1 || cmd.response == SdioResponseType::R1b)) {
            fail_r1_next_ = false;
            resp.words[0] = 0x80000000u;
            return Status::Ok;
        }

        switch (cmd.index) {
        case 0:
            app_expected_ = false;
            return Status::Ok;
        case 8:
            if (!v2_support_) {
                return cmd8_status_;
            }
            resp.words[0] = cmd8_echo_;
            return Status::Ok;
        case 55:
            if (cmd.arg != 0u && cmd.arg != (static_cast<uint32_t>(rca_) << 16u)) {
                return Status::IoError;
            }
            app_expected_ = true;
            resp.words[0] = 0x900u;
            return Status::Ok;
        case 41:
            if (!app_expected_) {
                resp.words[0] = 0x80000000u;
                return Status::Ok;
            }
            app_expected_ = false;
            if (never_ready_acmd41_) {
                resp.words[0] = 0u;
                return Status::Ok;
            }
            if (acmd41_busy_ > 0u) {
                --acmd41_busy_;
                resp.words[0] = 0u;
                return Status::Ok;
            }
            resp.words[0] = 0x80000000u | (high_capacity_ ? 0x40000000u : 0u);
            if ((cmd.arg & 0x40000000u) != 0u && !high_capacity_) {
                resp.words[0] = static_cast<uint32_t>(cmd.arg & 0x00FF8000u);
            }
            return Status::Ok;
        case 2:
            resp.words[0] = 0x11223344u;
            resp.words[1] = 0x55667788u;
            resp.words[2] = 0x99AABBCCu;
            resp.words[3] = 0xDDEEFF00u;
            return Status::Ok;
        case 3:
            if (cmd.response != SdioResponseType::R6) {
                return Status::InvalidArg;
            }
            resp.words[0] = (static_cast<uint32_t>(rca_) << 16u) | 0x0500u;
            return Status::Ok;
        case 9:
            if (cmd.arg != (static_cast<uint32_t>(rca_) << 16u)) {
                return Status::IoError;
            }
            resp.words[0] = csd_[0];
            resp.words[1] = csd_[1];
            resp.words[2] = csd_[2];
            resp.words[3] = csd_[3];
            return Status::Ok;
        case 7:
            if (cmd.arg != (static_cast<uint32_t>(rca_) << 16u)) {
                return Status::IoError;
            }
            if (cmd7_timeout_) {
                return Status::Timeout;
            }
            resp.words[0] = 0x900u;
            return Status::Ok;
        case 6:
            if (!app_expected_) {
                resp.words[0] = 0x80000000u;
                return Status::Ok;
            }
            app_expected_ = false;
            acmd6_arg_ = cmd.arg;
            resp.words[0] = 0x900u;
            return Status::Ok;
        case 16:
            cmd16_arg_ = cmd.arg;
            resp.words[0] = 0x900u;
            return Status::Ok;
        case 13:
            if (never_ready_ || ready_polls_ > 0u) {
                if (ready_polls_ > 0u) {
                    --ready_polls_;
                }
                resp.words[0] = 0xE00u;
                return Status::Ok;
            }
            resp.words[0] = 0x900u;
            return Status::Ok;
        case 17: {
            app_expected_ = false;
            uint32_t sector = 0;
            if (cmd.data != SdioDataDirection::Read ||
                cmd.read_buf.size() != 512u || cmd.block_size != 512u ||
                !locate(cmd.arg, sector)) {
                resp.words[0] = 0x80000000u;
                return Status::Ok;
            }
            if (fail_reads_) {
                return Status::IoError;
            }
            std::memcpy(cmd.read_buf.data(),
                        storage_.data() + static_cast<size_t>(sector) * 512u, 512u);
            resp.words[0] = 0x900u;
            return Status::Ok;
        }
        case 24: {
            app_expected_ = false;
            uint32_t sector = 0;
            if (cmd.data != SdioDataDirection::Write ||
                cmd.write_buf.size() != 512u || cmd.block_size != 512u ||
                !locate(cmd.arg, sector)) {
                resp.words[0] = 0x80000000u;
                return Status::Ok;
            }
            if (fail_writes_) {
                return Status::IoError;
            }
            std::memcpy(storage_.data() + static_cast<size_t>(sector) * 512u,
                        cmd.write_buf.data(), 512u);
            ready_polls_ = write_busy_polls_;
            resp.words[0] = 0x900u;
            return Status::Ok;
        }
        default:
            resp.words[0] = 0x80000000u;
            return Status::Ok;
        }
    }

    uint32_t count(uint8_t index) const noexcept { return counts_[index]; }
    uint32_t total_commands() const noexcept { return total_commands_; }
    const std::vector<Call>& calls() const noexcept { return calls_; }
    const std::vector<SdioConfig>& begins() const noexcept { return begins_; }
    const std::vector<uint8_t>& storage() const noexcept { return storage_; }

    int find(uint8_t index, uint32_t arg, bool check_arg = true) const
    {
        for (size_t i = 0; i < calls_.size(); ++i) {
            if (calls_[i].index == index &&
                (!check_arg || calls_[i].arg == arg)) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    int last(uint8_t index) const
    {
        for (size_t i = calls_.size(); i > 0; --i) {
            if (calls_[i - 1].index == index) {
                return static_cast<int>(i - 1);
            }
        }
        return -1;
    }

    bool record_ = true;
    Status next_begin_error_ = Status::Ok;
    Status next_error_ = Status::Ok;
    uint8_t error_index_ = 0xFF;
    Status cmd8_status_ = Status::Timeout;
    uint32_t cmd8_echo_ = 0x1AAu;
    uint32_t acmd41_busy_ = 0;
    bool never_ready_acmd41_ = false;
    bool cmd7_timeout_ = false;
    uint32_t write_busy_polls_ = 0;
    bool never_ready_ = false;
    bool fail_reads_ = false;
    bool fail_writes_ = false;
    uint32_t acmd6_arg_ = 0xFFFFFFFFu;
    uint32_t cmd16_arg_ = 0xFFFFFFFFu;

private:
    void build_csd()
    {
        csd_.fill(0u);
        if (high_capacity_) {
            const uint32_t units = sectors_ / 1024u;
            const uint32_t c_size = units > 0u ? units - 1u : 0u;
            csd_[0] = 0x40000000u;
            csd_[1] = (c_size >> 16u) & 0x3Fu;
            csd_[2] = (c_size & 0xFFFFu) << 16u;
        } else {
            const uint32_t units = sectors_ / 4u;
            const uint32_t c_size = units > 0u ? units - 1u : 0u;
            csd_[0] = 0u;
            csd_[1] = (9u << 16u) | ((c_size >> 2u) & 0x3FFu);
            csd_[2] = ((c_size & 3u) << 30u) | (0u << 15u);
            csd_[3] = 1u << 29u;
        }
    }

    bool locate(uint32_t arg, uint32_t& sector) const
    {
        if (high_capacity_) {
            sector = arg;
        } else {
            if ((arg % 512u) != 0u) {
                return false;
            }
            sector = arg / 512u;
        }
        return sector < sectors_;
    }

    SdioConfig cfg_{};
    bool begun_ = false;
    bool v2_support_ = true;
    bool high_capacity_ = true;
    uint32_t sectors_ = 0;
    uint16_t rca_ = 0x1234;
    bool app_expected_ = false;
    std::array<uint32_t, 4> csd_{};
    std::vector<uint8_t> storage_;
    std::vector<Call> calls_;
    std::vector<SdioConfig> begins_;
    std::array<uint32_t, 64> counts_{};
    uint32_t total_commands_ = 0;
    bool fail_r1_next_ = false;
    uint32_t ready_polls_ = 0;
};

SdCardConfig sd_cfg(uint8_t width = 4)
{
    SdCardConfig cfg{};
    cfg.init_clock_hz = 400000;
    cfg.max_clock_hz = 20000000;
    cfg.bus_width = width;
    cfg.init_timeout_ms = 1000;
    cfg.timeout_ms = 1000;
    return cfg;
}

[[maybe_unused]] bool bytes_equal(const std::vector<uint8_t>& a, std::string_view b)
{
    return bytes_equal(std::span<const uint8_t>(a.data(), a.size()), b);
}

void test_sd_init_sdhc()
{
    SimulatedSdio card;
    SdCardBlockDevice dev(card, sd_cfg());
    CHECK(!dev.initialized());
    CHECK_EQ_INT(dev.info().capacity, 0);
    uint8_t tmp[4] = {};
    CHECK(dev.read(0, std::span<uint8_t>(tmp, 4)) == Status::Closed);
    CHECK(dev.program(0, std::span<const uint8_t>(tmp, 4)) == Status::Closed);
    CHECK(dev.erase(0, 4096) == Status::Closed);
    CHECK(dev.sync() == Status::Closed);

    CHECK(dev.init() == Status::Ok);
    CHECK(dev.initialized());
    CHECK_EQ_INT(card.begins().size(), 2);
    CHECK_EQ_INT(card.begins()[0].clock_hz, 400000);
    CHECK_EQ_INT(card.begins()[0].bus_width, 1);
    CHECK_EQ_INT(card.begins()[1].clock_hz, 20000000);
    CHECK_EQ_INT(card.begins()[1].bus_width, 4);

    const SdCardInfo& ci = dev.card_info();
    CHECK(ci.high_capacity);
    CHECK_EQ_INT(ci.version, 2);
    CHECK_EQ_INT(ci.rca, 0x1234);
    CHECK_EQ_INT(ci.sectors, 1024);
    CHECK_EQ_INT(ci.capacity_bytes(), 524288);
    const BlockDeviceInfo bi = dev.info();
    CHECK_EQ_INT(bi.capacity, 16384ull * 32ull);
    CHECK_EQ_INT(bi.read_size, 512);
    CHECK_EQ_INT(bi.program_size, 512);
    CHECK_EQ_INT(bi.erase_size, 4096);

    const int c0 = card.find(0, 0);
    const int c8 = card.find(8, 0x1AAu);
    const int c55 = card.find(55, 0);
    const int c41 = card.find(41, 0x40000000u | 0x00FF8000u);
    const int c2 = card.find(2, 0);
    const int c3 = card.find(3, 0);
    const int c9 = card.find(9, 0x1234u << 16u);
    const int c7 = card.find(7, 0x1234u << 16u);
    CHECK(c0 >= 0);
    CHECK(c8 > c0);
    CHECK(card.calls()[c8].response == SdioResponseType::R7);
    CHECK(c55 > c8);
    CHECK(c41 > c55);
    CHECK(card.calls()[c41].response == SdioResponseType::R3);
    CHECK(c2 > c41);
    CHECK(c3 > c2);
    CHECK(c9 > c3);
    CHECK(card.calls()[c9].response == SdioResponseType::R2);
    CHECK(c7 > c9);
    CHECK(card.calls()[c7].response == SdioResponseType::R1b);
    const int c55b = card.find(55, 0x1234u << 16u);
    const int c6 = card.find(6, 2);
    CHECK(c55b > c7);
    CHECK(c6 > c55b);
    CHECK_EQ_INT(card.acmd6_arg_, 2);
    CHECK_EQ_INT(card.count(16), 0);
}

void test_sd_data_sdhc()
{
    SimulatedSdio card;
    SdCardBlockDevice dev(card, sd_cfg());
    CHECK(dev.init() == Status::Ok);
    card.clear_log();

    const uint8_t p[4] = {1, 2, 3, 4};
    CHECK(dev.program(510, std::span<const uint8_t>(p, 4)) == Status::Ok);
    CHECK_EQ_INT(card.count(17), 2);
    CHECK_EQ_INT(card.count(24), 2);
    CHECK_EQ_INT(card.count(13), 2);
    uint8_t out[8] = {};
    CHECK(dev.read(508, std::span<uint8_t>(out, 8)) == Status::Ok);
    CHECK(out[0] == 0xFF && out[1] == 0xFF);
    CHECK(out[2] == 1 && out[3] == 2 && out[4] == 3 && out[5] == 4);
    CHECK(out[6] == 0xFF && out[7] == 0xFF);
    CHECK_EQ_INT(card.count(17), 4);
    CHECK(card.storage()[510] == 1 && card.storage()[511] == 2);
    CHECK(card.storage()[512] == 3 && card.storage()[513] == 4);

    uint8_t block[512];
    for (size_t i = 0; i < sizeof(block); ++i) {
        block[i] = static_cast<uint8_t>(i & 0xFFu);
    }
    card.clear_log();
    CHECK(dev.program(512, std::span<const uint8_t>(block, sizeof(block))) == Status::Ok);
    CHECK_EQ_INT(card.count(17), 0);
    CHECK_EQ_INT(card.count(24), 1);
    CHECK_EQ_INT(card.count(13), 1);
    CHECK_EQ_INT(card.count(7), 0);
    CHECK(card.calls()[0].index == 24);
    card.clear_log();

    uint8_t rb[512] = {};
    CHECK(dev.read(512, std::span<uint8_t>(rb, sizeof(rb))) == Status::Ok);
    CHECK_EQ_INT(card.count(17), 1);
    CHECK(std::memcmp(rb, block, sizeof(rb)) == 0);
    card.clear_log();

    uint8_t cross[5] = {};
    CHECK(dev.read(509, std::span<uint8_t>(cross, sizeof(cross))) == Status::Ok);
    CHECK_EQ_INT(card.count(17), 2);
    CHECK(card.calls()[0].arg == 0);
    CHECK(card.calls()[1].arg == 1);

    card.clear_log();
    const uint32_t capacity = static_cast<uint32_t>(dev.info().capacity);
    uint8_t one = 0;
    CHECK(dev.read(0, std::span<uint8_t>()) == Status::Ok);
    CHECK(dev.program(0, std::span<const uint8_t>()) == Status::Ok);
    CHECK(dev.read(capacity, std::span<uint8_t>(&one, 1)) == Status::InvalidArg);
    CHECK(dev.program(capacity - 1, std::span<const uint8_t>(p, 2)) == Status::InvalidArg);
    CHECK(dev.read(UINT64_MAX, std::span<uint8_t>(&one, 1)) == Status::InvalidArg);
    CHECK_EQ_INT(card.total_commands(), 0);

    CHECK(dev.program(7u * 512u, std::span<const uint8_t>(block, sizeof(block))) == Status::Ok);
    CHECK(dev.program(8u * 512u, std::span<const uint8_t>(block, sizeof(block))) == Status::Ok);
    CHECK(dev.program(16u * 512u, std::span<const uint8_t>(block, sizeof(block))) == Status::Ok);
    card.clear_log();
    CHECK(dev.erase(4096, 4096) == Status::Ok);
    CHECK_EQ_INT(card.count(24), 8);
    CHECK_EQ_INT(card.count(13), 8);
    CHECK_EQ_INT(card.count(17), 0);

    uint8_t check[512] = {};
    CHECK(dev.read(8u * 512u, std::span<uint8_t>(check, sizeof(check))) == Status::Ok);
    bool all_ff = true;
    for (uint8_t b : check) {
        if (b != 0xFFu) {
            all_ff = false;
            break;
        }
    }
    CHECK(all_ff);
    CHECK(dev.read(7u * 512u, std::span<uint8_t>(check, sizeof(check))) == Status::Ok);
    CHECK(std::memcmp(check, block, sizeof(check)) == 0);
    CHECK(dev.read(16u * 512u, std::span<uint8_t>(check, sizeof(check))) == Status::Ok);
    CHECK(std::memcmp(check, block, sizeof(check)) == 0);

    card.clear_log();
    CHECK(dev.erase(256, 4096) == Status::InvalidArg);
    CHECK(dev.erase(4096, 2048) == Status::InvalidArg);
    CHECK(dev.erase(capacity - 4096, 8192) == Status::InvalidArg);
    CHECK(dev.erase(capacity, 0) == Status::Ok);
    CHECK_EQ_INT(card.total_commands(), 0);

    card.clear_log();
    card.next_error_ = Status::IoError;
    card.error_index_ = 17;
    CHECK(dev.read(0, std::span<uint8_t>(&one, 1)) == Status::IoError);
    CHECK_EQ_INT(card.count(17), 1);

    card.fail_next_r1();
    CHECK(dev.read(0, std::span<uint8_t>(&one, 1)) == Status::IoError);

    const uint8_t before_byte = card.storage()[2048];
    card.fail_next_r1();
    CHECK(dev.program(2048, std::span<const uint8_t>(block, sizeof(block))) == Status::IoError);
    CHECK(card.storage()[2048] == before_byte);

    card.next_error_ = Status::Timeout;
    card.error_index_ = 24;
    CHECK(dev.program(2048, std::span<const uint8_t>(block, sizeof(block))) == Status::Timeout);

    card.write_busy_polls_ = 2;
    card.clear_log();
    CHECK(dev.program(1024, std::span<const uint8_t>(block, sizeof(block))) == Status::Ok);
    CHECK_EQ_INT(card.count(13), 3);
    card.write_busy_polls_ = 0;

    card.clear_log();
    card.write_busy_polls_ = 0;
    card.never_ready_ = true;
    card.record_ = false;
    SdCardConfig tcfg = sd_cfg();
    tcfg.timeout_ms = 1;
    SdCardBlockDevice slow(card, tcfg);
    CHECK(slow.init() == Status::Ok);
    CHECK(slow.program(0, std::span<const uint8_t>(block, sizeof(block))) == Status::Timeout);
    card.never_ready_ = false;
    card.record_ = true;
}

void test_sd_sc()
{
    SimulatedSdio card;
    card.configure_card(false, false, 128);
    SdCardBlockDevice dev(card, sd_cfg());
    CHECK(dev.init() == Status::Ok);
    CHECK(dev.initialized());
    CHECK_EQ_INT(dev.card_info().version, 1);
    CHECK(!dev.card_info().high_capacity);
    CHECK_EQ_INT(dev.card_info().sectors, 128);
    CHECK_EQ_INT(dev.card_info().capacity_bytes(), 65536);
    CHECK_EQ_INT(dev.info().capacity, 65536);
    CHECK_EQ_INT(card.count(8), 1);
    CHECK_EQ_INT(card.count(16), 1);
    CHECK_EQ_INT(card.cmd16_arg_, 512);
    const int c6 = card.last(6);
    const int c16 = card.last(16);
    CHECK(c6 >= 0);
    CHECK(c16 > c6);

    uint8_t block[512];
    for (size_t i = 0; i < sizeof(block); ++i) {
        block[i] = static_cast<uint8_t>((i * 3u) & 0xFFu);
    }
    card.clear_log();
    CHECK(dev.program(1024, std::span<const uint8_t>(block, sizeof(block))) == Status::Ok);
    const int c24 = card.last(24);
    CHECK(c24 >= 0);
    CHECK_EQ_INT(card.calls()[c24].arg, 1024);
    CHECK_EQ_INT(card.calls()[c24].data_len, 512);
    CHECK(std::memcmp(card.storage().data() + 1024, block, 512) == 0);

    card.clear_log();
    uint8_t rb[512] = {};
    CHECK(dev.read(1024, std::span<uint8_t>(rb, sizeof(rb))) == Status::Ok);
    const int c17 = card.last(17);
    CHECK(c17 >= 0);
    CHECK_EQ_INT(card.calls()[c17].arg, 1024);
    CHECK(std::memcmp(rb, block, 512) == 0);

    card.clear_log();
    uint8_t cross[20] = {};
    CHECK(dev.read(500, std::span<uint8_t>(cross, sizeof(cross))) == Status::Ok);
    CHECK_EQ_INT(card.count(17), 2);
    CHECK_EQ_INT(card.calls()[0].arg, 0);
    CHECK_EQ_INT(card.calls()[1].arg, 512);

    card.clear_log();
    CHECK(dev.erase(4096, 4096) == Status::Ok);
    CHECK_EQ_INT(card.count(24), 8);
    const int c24e = card.last(24);
    CHECK(c24e >= 0);
    CHECK_EQ_INT(card.calls()[c24e].arg, 7680);
}

void test_sd_init_edge_cases()
{
    {
        SimulatedSdio card;
        card.configure_card(false, false, 128);
        card.cmd8_status_ = Status::Unsupported;
        SdCardBlockDevice dev(card, sd_cfg());
        CHECK(dev.init() == Status::Ok);
        CHECK_EQ_INT(dev.card_info().version, 1);
    }
    {
        SimulatedSdio card;
        card.cmd8_echo_ = 0x1ABu;
        SdCardBlockDevice dev(card, sd_cfg());
        CHECK(dev.init() == Status::IoError);
        CHECK(!dev.initialized());
    }
    {
        SimulatedSdio card;
        card.acmd41_busy_ = 2;
        SdCardBlockDevice dev(card, sd_cfg());
        CHECK(dev.init() == Status::Ok);
        CHECK_EQ_INT(card.count(41), 3);
    }
    {
        SimulatedSdio card;
        card.never_ready_acmd41_ = true;
        card.record_ = false;
        SdCardConfig cfg = sd_cfg();
        cfg.init_timeout_ms = 1;
        SdCardBlockDevice dev(card, cfg);
        CHECK(dev.init() == Status::Timeout);
        CHECK(!dev.initialized());
    }
    {
        SimulatedSdio card;
        card.cmd7_timeout_ = true;
        SdCardBlockDevice dev(card, sd_cfg());
        CHECK(dev.init() == Status::Timeout);
        CHECK(!dev.initialized());
    }
    {
        SimulatedSdio card;
        card.next_begin_error_ = Status::IoError;
        SdCardBlockDevice dev(card, sd_cfg());
        CHECK(dev.init() == Status::IoError);
        CHECK(!dev.initialized());
    }
    {
        SimulatedSdio card;
        card.next_error_ = Status::Timeout;
        card.error_index_ = 3;
        SdCardBlockDevice dev(card, sd_cfg());
        CHECK(dev.init() == Status::Timeout);
        CHECK(!dev.initialized());
    }
    {
        SimulatedSdio card;
        SdCardBlockDevice dev(card, sd_cfg(1));
        CHECK(dev.init() == Status::Ok);
        CHECK_EQ_INT(card.count(6), 0);
        CHECK_EQ_INT(card.begins().size(), 2);
        CHECK_EQ_INT(card.begins()[1].bus_width, 1);
        CHECK_EQ_INT(card.begins()[1].clock_hz, 20000000);
        CHECK_EQ_INT(dev.info().capacity, 524288);

        card.clear_log();
        dev.deinit();
        CHECK(!dev.initialized());
        CHECK_EQ_INT(dev.info().capacity, 0);
        uint8_t tmp[4] = {};
        CHECK(dev.read(0, std::span<uint8_t>(tmp, 4)) == Status::Closed);
        CHECK(dev.init() == Status::Ok);
        CHECK(dev.initialized());
        CHECK(card.find(0, 0) >= 0);
    }
}

void test_sd_config_validation()
{
    SimulatedSdio card;
    SdCardConfig bad = sd_cfg();
    bad.init_clock_hz = 0;
    SdCardBlockDevice d1(card, bad);
    CHECK(d1.init() == Status::InvalidArg);

    bad = sd_cfg();
    bad.max_clock_hz = 0;
    SdCardBlockDevice d2(card, bad);
    CHECK(d2.init() == Status::InvalidArg);

    bad = sd_cfg();
    bad.bus_width = 2;
    SdCardBlockDevice d3(card, bad);
    CHECK(d3.init() == Status::InvalidArg);

    bad = sd_cfg();
    bad.init_timeout_ms = 0;
    SdCardBlockDevice d4(card, bad);
    CHECK(d4.init() == Status::InvalidArg);

    bad = sd_cfg();
    bad.timeout_ms = 0;
    SdCardBlockDevice d5(card, bad);
    CHECK(d5.init() == Status::InvalidArg);

    CHECK(card.begins().empty());
    CHECK_EQ_INT(card.total_commands(), 0);
}

// ---- Filesystem API suites ----------------------------------------------

template <typename Volume>
void common_volume_suite(bool virtual_dirs)
{
    MemoryBlockDevice medium(64u * 1024u, 4096u);
    Volume vol(medium);
    CHECK(!vol.mounted());

    FileInfo fi{};
    FileId fid = kInvalidFile;
    OpenOptions ro{};
    DirCollector dc;
    CHECK(vol.stat("/", fi) == Status::Closed);
    CHECK(vol.open("/x", ro, fid) == Status::Closed);
    CHECK(vol.read(kInvalidFile, std::span<uint8_t>()).status() == Status::Closed);
    CHECK(vol.remove("/x") == Status::Closed);
    CHECK(vol.mkdir("/x") == Status::Closed);
    CHECK(vol.list_dir("/", cogitor::bind<&DirCollector::on_entry>(&dc)) == Status::Closed);
    CHECK(vol.info().status() == Status::Closed);
    CHECK(vol.rename("/x", "/y") == Status::Closed);
    CHECK(vol.unmount() == Status::Ok);

    CHECK(vol.mount(false) != Status::Ok);
    CHECK(!vol.mounted());
    bool blank = true;
    for (uint8_t b : medium.data()) {
        if (b != 0xFFu) {
            blank = false;
            break;
        }
    }
    CHECK(blank);
    CHECK(vol.mount(true) == Status::Ok);
    CHECK(vol.mounted());
    CHECK(vol.mount(false) == Status::Ok);
    CHECK(vol.mount(true) == Status::Ok);

    CHECK(vol.stat("/", fi) == Status::Ok);
    CHECK(fi.is_dir);
    const char* bad_paths[] = {"",      "a",       "/a/",      "//a",
                               "/a//b", "/./a",    "/a/./b",   "/a/../b",
                               "/..",   "/.",      "/a/b/.."};
    for (const char* p : bad_paths) {
        CHECK(vol.stat(p, fi) == Status::InvalidArg);
        CHECK(vol.open(p, ro, fid) == Status::InvalidArg);
        CHECK(vol.remove(p) == Status::InvalidArg);
        CHECK(vol.mkdir(p) == Status::InvalidArg);
        CHECK(vol.list_dir(p, cogitor::bind<&DirCollector::on_entry>(&dc)) ==
              Status::InvalidArg);
    }
    CHECK(vol.remove("/") == Status::InvalidArg);
    CHECK(vol.open("/", ro, fid) == Status::InvalidArg);
    CHECK(vol.rename("/", "/x") == Status::InvalidArg);
    CHECK(vol.rename("/x", "/") == Status::InvalidArg);
    CHECK(vol.mkdir("/") == Status::AlreadyExists);
    CHECK(vol.stat("/missing", fi) == Status::NotFound);
    CHECK(list_dir(vol, "/", dc) == Status::Ok);
    CHECK(dc.entries.empty());

    std::string max_ok = "/";
    max_ok.append(126, 'n');
    CHECK_EQ_INT(max_ok.size(), 127);
    std::string too_long = "/";
    too_long.append(127, 'x');
    CHECK_EQ_INT(too_long.size(), 128);
    CHECK(vol.stat(too_long, fi) == Status::InvalidArg);
    CHECK(vol.open(too_long, ro, fid) == Status::InvalidArg);
    const uint8_t one = 0x42;
    CHECK(write_file_bytes(vol, max_ok, std::span<const uint8_t>(&one, 1)) == Status::Ok);
    CHECK(vol.stat(max_ok, fi) == Status::Ok);
    CHECK(!fi.is_dir);
    CHECK_EQ_INT(fi.size, 1);
    CHECK(vol.remove(max_ok) == Status::Ok);
    CHECK(vol.stat(max_ok, fi) == Status::NotFound);

    CHECK(vol.open("/missing", ro, fid) == Status::NotFound);
    OpenOptions bad_ro{};
    bad_ro.access = FileAccess::Read;
    bad_ro.create = true;
    CHECK(vol.open("/x", bad_ro, fid) == Status::InvalidArg);
    bad_ro.create = false;
    bad_ro.truncate = true;
    CHECK(vol.open("/x", bad_ro, fid) == Status::InvalidArg);
    OpenOptions w{};
    w.access = FileAccess::Write;
    CHECK(vol.open("/missing", w, fid) == Status::NotFound);
    w.create = true;
    w.truncate = true;

    FileId hf = kInvalidFile;
    CHECK(vol.open("/hello.txt", w, hf) == Status::Ok);
    CHECK(hf != kInvalidFile);
    const uint8_t hello[] = {'h', 'e', 'l', 'l', 'o'};
    auto wr = vol.write(hf, std::span<const uint8_t>(hello, 5));
    CHECK(wr.ok());
    CHECK_EQ_INT(wr.value(), 5);
    auto tl = vol.tell(hf);
    CHECK(tl.ok());
    CHECK_EQ_INT(tl.value(), 5);
    CHECK(vol.flush(hf) == Status::Ok);
    uint8_t tmp[8] = {};
    CHECK(vol.read(hf, std::span<uint8_t>(tmp, sizeof(tmp))).status() == Status::InvalidArg);
    auto s = vol.seek(hf, 0, SeekOrigin::Start);
    CHECK(s.ok());
    CHECK_EQ_INT(s.value(), 0);
    auto ew = vol.write(hf, std::span<const uint8_t>());
    CHECK(ew.ok());
    CHECK_EQ_INT(ew.value(), 0);
    CHECK_EQ_INT(vol.tell(hf).value(), 0);
    CHECK(vol.close(hf) == Status::Ok);
    CHECK(vol.close(hf) == Status::InvalidArg);
    CHECK(vol.close(kInvalidFile) == Status::InvalidArg);
    CHECK(vol.read(hf, std::span<uint8_t>(tmp, sizeof(tmp))).status() == Status::InvalidArg);
    CHECK(vol.write(hf, std::span<const uint8_t>(hello, 5)).status() == Status::InvalidArg);
    CHECK(vol.seek(hf, 0, SeekOrigin::Start).status() == Status::InvalidArg);
    CHECK(vol.tell(hf).status() == Status::InvalidArg);
    CHECK(vol.flush(hf) == Status::InvalidArg);

    CHECK(vol.stat("/hello.txt", fi) == Status::Ok);
    CHECK(!fi.is_dir);
    CHECK_EQ_INT(fi.size, 5);

    OpenOptions r{};
    r.access = FileAccess::Read;
    FileId rf = kInvalidFile;
    CHECK(vol.open("/hello.txt", r, rf) == Status::Ok);
    auto rd = vol.read(rf, std::span<uint8_t>(tmp, sizeof(tmp)));
    CHECK(rd.ok());
    CHECK_EQ_INT(rd.value(), 5);
    CHECK(std::memcmp(tmp, "hello", 5) == 0);
    auto eof = vol.read(rf, std::span<uint8_t>(tmp, sizeof(tmp)));
    CHECK(eof.ok());
    CHECK_EQ_INT(eof.value(), 0);
    s = vol.seek(rf, 2, SeekOrigin::Start);
    CHECK(s.ok());
    CHECK_EQ_INT(s.value(), 2);
    uint8_t c = 0;
    auto r1 = vol.read(rf, std::span<uint8_t>(&c, 1));
    CHECK(r1.ok());
    CHECK_EQ_INT(r1.value(), 1);
    CHECK(c == 'l');
    auto tr = vol.tell(rf);
    CHECK(tr.ok());
    CHECK_EQ_INT(tr.value(), 3);
    s = vol.seek(rf, -1, SeekOrigin::Current);
    CHECK(s.ok());
    CHECK_EQ_INT(s.value(), 2);
    s = vol.seek(rf, -1, SeekOrigin::End);
    CHECK(s.ok());
    CHECK_EQ_INT(s.value(), 4);
    auto r2 = vol.read(rf, std::span<uint8_t>(&c, 1));
    CHECK(r2.ok());
    CHECK_EQ_INT(r2.value(), 1);
    CHECK(c == 'o');
    s = vol.seek(rf, 0, SeekOrigin::End);
    CHECK(s.ok());
    CHECK_EQ_INT(s.value(), 5);
    eof = vol.read(rf, std::span<uint8_t>(tmp, sizeof(tmp)));
    CHECK(eof.ok());
    CHECK_EQ_INT(eof.value(), 0);
    CHECK(vol.seek(rf, -1, SeekOrigin::Start).status() == Status::InvalidArg);
    CHECK(vol.tell(rf).ok());
    CHECK(vol.write(rf, std::span<const uint8_t>(hello, 5)).status() == Status::InvalidArg);
    CHECK(vol.flush(rf) == Status::Ok);
    CHECK(vol.close(rf) == Status::Ok);

    const uint8_t bang = '!';
    OpenOptions ap{};
    ap.access = FileAccess::Append;
    ap.create = true;
    FileId af = kInvalidFile;
    CHECK(vol.open("/hello.txt", ap, af) == Status::Ok);
    wr = vol.write(af, std::span<const uint8_t>(&bang, 1));
    CHECK(wr.ok());
    CHECK_EQ_INT(wr.value(), 1);
    CHECK(vol.close(af) == Status::Ok);
    Status st = Status::Ok;
    std::vector<uint8_t> content = read_file_bytes(vol, "/hello.txt", st);
    CHECK(st == Status::Ok);
    CHECK(bytes_equal(content, "hello!"));

    FileId anf = kInvalidFile;
    CHECK(vol.open("/appnew.bin", ap, anf) == Status::Ok);
    const uint8_t two[2] = {9, 8};
    wr = vol.write(anf, std::span<const uint8_t>(two, 2));
    CHECK(wr.ok());
    CHECK_EQ_INT(wr.value(), 2);
    CHECK(vol.close(anf) == Status::Ok);
    content = read_file_bytes(vol, "/appnew.bin", st);
    CHECK(st == Status::Ok);
    CHECK_EQ_INT(content.size(), 2);
    CHECK(content.size() == 2 && content[0] == 9 && content[1] == 8);

    OpenOptions wt{};
    wt.access = FileAccess::Write;
    wt.truncate = true;
    FileId tf = kInvalidFile;
    CHECK(vol.open("/hello.txt", wt, tf) == Status::Ok);
    CHECK(vol.close(tf) == Status::Ok);
    CHECK(vol.stat("/hello.txt", fi) == Status::Ok);
    CHECK_EQ_INT(fi.size, 0);

    FileId sf = kInvalidFile;
    CHECK(vol.open("/sub/deep.txt", w, sf) == Status::Ok);
    const uint8_t x = 'x';
    wr = vol.write(sf, std::span<const uint8_t>(&x, 1));
    CHECK(wr.ok());
    CHECK_EQ_INT(wr.value(), 1);
    CHECK(vol.close(sf) == Status::Ok);
    CHECK(vol.stat("/sub", fi) == Status::Ok);
    CHECK(fi.is_dir);
    CHECK(vol.stat("/sub/deep.txt", fi) == Status::Ok);
    CHECK(!fi.is_dir);
    CHECK_EQ_INT(fi.size, 1);

    DirCollector sub;
    CHECK(list_dir(vol, "/sub", sub) == Status::Ok);
    const DirEntry* de = sub.find("deep.txt");
    CHECK(de != nullptr);
    if (de != nullptr) {
        CHECK(!de->is_dir);
        CHECK_EQ_INT(de->size, 1);
    }
    CHECK(sub.find(".") == nullptr);
    CHECK(sub.find("..") == nullptr);
    for (const DirEntry& entry : sub.entries) {
        CHECK(std::strchr(entry.name, '/') == nullptr);
    }
    CHECK(list_dir(vol, "/missing", sub) == Status::NotFound);
    CHECK(list_dir(vol, "/sub/deep.txt", sub) == Status::InvalidArg);

    DirCollector root;
    CHECK(list_dir(vol, "/", root) == Status::Ok);
    de = root.find("sub");
    CHECK(de != nullptr);
    if (de != nullptr) {
        CHECK(de->is_dir);
    }
    de = root.find("appnew.bin");
    CHECK(de != nullptr);
    if (de != nullptr) {
        CHECK(!de->is_dir);
        CHECK_EQ_INT(de->size, 2);
    }
    CHECK(root.find("hello.txt") != nullptr);
    for (const DirEntry& entry : root.entries) {
        CHECK(entry.name[0] != '\0');
        CHECK(std::strchr(entry.name, '/') == nullptr);
    }

    FileId z1 = kInvalidFile;
    FileId z2 = kInvalidFile;
    CHECK(vol.open("/z1", w, z1) == Status::Ok);
    CHECK(vol.close(z1) == Status::Ok);
    CHECK(vol.open("/z2", w, z2) == Status::Ok);
    CHECK(vol.close(z2) == Status::Ok);
    DirCollector one_only;
    one_only.limit = 1;
    CHECK(list_dir(vol, "/", one_only) == Status::Ok);
    CHECK_EQ_INT(one_only.entries.size(), 1);

    FileId r1f = kInvalidFile;
    CHECK(vol.open("/r1", w, r1f) == Status::Ok);
    const uint8_t rv[3] = {7, 8, 9};
    wr = vol.write(r1f, std::span<const uint8_t>(rv, 3));
    CHECK(wr.ok());
    CHECK(vol.close(r1f) == Status::Ok);
    CHECK(vol.rename("/r1", "/r2") == Status::Ok);
    CHECK(vol.stat("/r1", fi) == Status::NotFound);
    content = read_file_bytes(vol, "/r2", st);
    CHECK(st == Status::Ok);
    CHECK_EQ_INT(content.size(), 3);
    CHECK(content.size() == 3 && content[0] == 7 && content[1] == 8 && content[2] == 9);
    CHECK(vol.rename("/r1", "/r3") == Status::NotFound);
    CHECK(vol.rename("/r2", "/r1") == Status::Ok);
    CHECK(vol.remove("/r1") == Status::Ok);
    CHECK(vol.stat("/r1", fi) == Status::NotFound);
    CHECK(vol.remove("/r1") == Status::NotFound);

    if (virtual_dirs) {
        CHECK(vol.mkdir("/dir") == Status::Unsupported);
        CHECK(vol.mkdir("/dir/child") == Status::Unsupported);
        CHECK(vol.mkdir("/") == Status::AlreadyExists);

        const uint8_t vv[2] = {1, 2};
        CHECK(write_file_bytes(vol, "/v/w/a.txt",
                               std::span<const uint8_t>(vv, 2)) == Status::Ok);
        CHECK(write_file_bytes(vol, "/v/w/b.txt",
                               std::span<const uint8_t>(vv, 1)) == Status::Ok);
        CHECK(write_file_bytes(vol, "/v/root.txt",
                               std::span<const uint8_t>(vv, 1)) == Status::Ok);
        CHECK(vol.stat("/v", fi) == Status::Ok);
        CHECK(fi.is_dir);
        CHECK(vol.stat("/v/w", fi) == Status::Ok);
        CHECK(fi.is_dir);
        CHECK(vol.stat("/v/root.txt", fi) == Status::Ok);
        CHECK(!fi.is_dir);
        CHECK_EQ_INT(fi.size, 1);
        DirCollector vd;
        CHECK(list_dir(vol, "/v", vd) == Status::Ok);
        int wcount = 0;
        for (const DirEntry& entry : vd.entries) {
            if (std::strcmp(entry.name, "w") == 0) {
                ++wcount;
                CHECK(entry.is_dir);
            }
        }
        CHECK_EQ_INT(wcount, 1);
        de = vd.find("root.txt");
        CHECK(de != nullptr);
        if (de != nullptr) {
            CHECK(!de->is_dir);
            CHECK_EQ_INT(de->size, 1);
        }
        DirCollector vw;
        CHECK(list_dir(vol, "/v/w", vw) == Status::Ok);
        CHECK_EQ_INT(vw.entries.size(), 2);
        CHECK(vw.find("a.txt") != nullptr);
        CHECK(vw.find("b.txt") != nullptr);
        CHECK(list_dir(vol, "/v/missing", vw) == Status::NotFound);
        CHECK(vol.remove("/v/w/a.txt") == Status::Ok);
        CHECK(vol.remove("/v/w/b.txt") == Status::Ok);
        CHECK(vol.stat("/v/w", fi) == Status::NotFound);
        CHECK(list_dir(vol, "/v/w", vw) == Status::NotFound);
        CHECK(vol.stat("/v", fi) == Status::Ok);
        CHECK(vol.remove("/v/root.txt") == Status::Ok);
        CHECK(vol.stat("/v", fi) == Status::NotFound);
        CHECK(list_dir(vol, "/v", vw) == Status::NotFound);
        CHECK(vol.rename("/sub/deep.txt", "/sub/deep2.txt") == Status::Ok);
        CHECK(vol.stat("/sub/deep2.txt", fi) == Status::Ok);
        CHECK_EQ_INT(fi.size, 1);
        CHECK(vol.rename("/sub/deep2.txt", "/sub/deep.txt") == Status::Ok);
    } else {
        CHECK(vol.mkdir("/d") == Status::Ok);
        CHECK(vol.mkdir("/d") == Status::AlreadyExists);
        CHECK(vol.stat("/d", fi) == Status::Ok);
        CHECK(fi.is_dir);
        CHECK(vol.mkdir("/d/e") == Status::Ok);
        FileId df = kInvalidFile;
        CHECK(vol.open("/d/file", w, df) == Status::Ok);
        const uint8_t abc[3] = {'a', 'b', 'c'};
        wr = vol.write(df, std::span<const uint8_t>(abc, 3));
        CHECK(wr.ok());
        CHECK(vol.close(df) == Status::Ok);
        DirCollector dd;
        CHECK(list_dir(vol, "/d", dd) == Status::Ok);
        de = dd.find("e");
        CHECK(de != nullptr);
        if (de != nullptr) {
            CHECK(de->is_dir);
        }
        de = dd.find("file");
        CHECK(de != nullptr);
        if (de != nullptr) {
            CHECK(!de->is_dir);
            CHECK_EQ_INT(de->size, 3);
        }
        CHECK(vol.remove("/d") == Status::NotEmpty);
        CHECK(vol.remove("/d/file") == Status::Ok);
        CHECK(vol.remove("/d/e") == Status::Ok);
        CHECK(vol.remove("/d") == Status::Ok);
        CHECK(vol.stat("/d", fi) == Status::NotFound);

        CHECK(vol.mkdir("/rd") == Status::Ok);
        CHECK(vol.mkdir("/rd/child") == Status::Ok);
        FileId rdf = kInvalidFile;
        CHECK(vol.open("/rd/child/f", w, rdf) == Status::Ok);
        wr = vol.write(rdf, std::span<const uint8_t>(&x, 1));
        CHECK(wr.ok());
        CHECK(vol.close(rdf) == Status::Ok);
        CHECK(vol.rename("/rd", "/rd2") == Status::Ok);
        CHECK(vol.stat("/rd", fi) == Status::NotFound);
        CHECK(vol.stat("/rd2/child/f", fi) == Status::Ok);
        CHECK_EQ_INT(fi.size, 1);
        CHECK(vol.remove("/rd2/child/f") == Status::Ok);
        CHECK(vol.remove("/rd2/child") == Status::Ok);
        CHECK(vol.remove("/rd2") == Status::Ok);
    }

    FileId ids[COGITOR_FS_MAX_OPEN_FILES] = {};
    for (size_t i = 0; i < COGITOR_FS_MAX_OPEN_FILES; ++i) {
        CHECK(vol.open("/sub/deep.txt", r, ids[i]) == Status::Ok);
    }
    FileId extra = kInvalidFile;
    CHECK(vol.open("/sub/deep.txt", r, extra) == Status::NoMem);
    CHECK(vol.close(ids[0]) == Status::Ok);
    CHECK(vol.open("/sub/deep.txt", r, ids[0]) == Status::Ok);
    for (size_t i = 0; i < COGITOR_FS_MAX_OPEN_FILES; ++i) {
        CHECK(vol.close(ids[i]) == Status::Ok);
    }

    auto inf = vol.info();
    CHECK(inf.ok());
    const uint64_t expected_total = inf.value().total_bytes;
    CHECK(expected_total > 0 && expected_total <= 64u * 1024u);
    CHECK(inf.value().used_bytes > 0);
    CHECK(inf.value().used_bytes <= inf.value().total_bytes);
    const uint64_t used_before = inf.value().used_bytes;
    std::vector<uint8_t> blob(4096, 0x77);
    CHECK(write_file_bytes(vol, "/blob.bin",
                           std::span<const uint8_t>(blob.data(), blob.size())) == Status::Ok);
    inf = vol.info();
    CHECK(inf.ok());
    CHECK(inf.value().used_bytes > used_before);
    CHECK_EQ_INT(inf.value().total_bytes, expected_total);
    CHECK(vol.remove("/blob.bin") == Status::Ok);

    const uint8_t keep[4] = {0xCA, 0xFE, 0xBA, 0xBE};
    CHECK(write_file_bytes(vol, "/persist.bin",
                           std::span<const uint8_t>(keep, sizeof(keep))) == Status::Ok);
    FileId oh = kInvalidFile;
    CHECK(vol.open("/persist.bin", r, oh) == Status::Ok);
    CHECK(vol.unmount() == Status::Ok);
    CHECK(!vol.mounted());
    CHECK(vol.stat("/persist.bin", fi) == Status::Closed);
    CHECK(vol.open("/persist.bin", r, fid) == Status::Closed);
    CHECK(vol.read(oh, std::span<uint8_t>(tmp, sizeof(tmp))).status() == Status::Closed);
    CHECK(vol.close(oh) == Status::Closed);
    CHECK(vol.list_dir("/", cogitor::bind<&DirCollector::on_entry>(&dc)) == Status::Closed);
    CHECK(vol.remove("/persist.bin") == Status::Closed);
    CHECK(vol.rename("/a", "/b") == Status::Closed);
    CHECK(vol.mkdir("/a") == Status::Closed);
    CHECK(vol.flush(oh) == Status::Closed);
    CHECK(vol.seek(oh, 0, SeekOrigin::Start).status() == Status::Closed);
    CHECK(vol.tell(oh).status() == Status::Closed);
    CHECK(vol.info().status() == Status::Closed);
    CHECK(vol.unmount() == Status::Ok);

    {
        Volume vol2(medium);
        CHECK(vol2.mount(false) == Status::Ok);
        content = read_file_bytes(vol2, "/persist.bin", st);
        CHECK(st == Status::Ok);
        CHECK_EQ_INT(content.size(), 4);
        CHECK(content.size() == 4 && content[0] == 0xCA && content[1] == 0xFE &&
              content[2] == 0xBA && content[3] == 0xBE);
        uint8_t t2[4] = {};
        CHECK(vol2.read(oh, std::span<uint8_t>(t2, sizeof(t2))).status() ==
              Status::InvalidArg);

        FileId ff = kInvalidFile;
        CHECK(vol2.open("/fmt.bin", w, ff) == Status::Ok);
        wr = vol2.write(ff, std::span<const uint8_t>(hello, 5));
        CHECK(wr.ok());
        CHECK(vol2.format() == Status::Ok);
        CHECK(vol2.mounted());
        CHECK(vol2.read(ff, std::span<uint8_t>(t2, sizeof(t2))).status() ==
              Status::InvalidArg);
        CHECK(vol2.stat("/persist.bin", fi) == Status::NotFound);
        CHECK(vol2.stat("/fmt.bin", fi) == Status::NotFound);
        DirCollector empty;
        CHECK(list_dir(vol2, "/", empty) == Status::Ok);
        CHECK(empty.entries.empty());
        inf = vol2.info();
        CHECK(inf.ok());
        CHECK_EQ_INT(inf.value().total_bytes, expected_total);
    }
}

template <typename Volume>
void error_volume_suite()
{
    MemoryBlockDevice medium(64u * 1024u, 4096u);
    Volume vol(medium);
    CHECK(vol.mount(true) == Status::Ok);
    const uint8_t data[3] = {1, 2, 3};
    CHECK(write_file_bytes(vol, "/keep.bin",
                           std::span<const uint8_t>(data, sizeof(data))) == Status::Ok);
    CHECK(vol.unmount() == Status::Ok);

    medium.set_error(Status::IoError);
    CHECK(vol.mount(false) != Status::Ok);
    CHECK(!vol.mounted());
    medium.set_error(Status::Ok);
    CHECK(vol.mount(false) == Status::Ok);
    Status st = Status::Ok;
    std::vector<uint8_t> bytes = read_file_bytes(vol, "/keep.bin", st);
    CHECK(st == Status::Ok);
    CHECK_EQ_INT(bytes.size(), 3);
    CHECK(vol.unmount() == Status::Ok);

    medium.set_error(Status::IoError);
    CHECK(vol.format() != Status::Ok);
    CHECK(!vol.mounted());
    medium.set_error(Status::Ok);
    CHECK(vol.format() == Status::Ok);
    CHECK(vol.mounted());
    FileInfo fi{};
    CHECK(vol.stat("/keep.bin", fi) == Status::NotFound);

    OpenOptions w{};
    w.access = FileAccess::Write;
    w.create = true;
    w.truncate = true;
    FileId f = kInvalidFile;
    CHECK(vol.open("/err.bin", w, f) == Status::Ok);
    medium.set_error(Status::IoError);
    std::vector<uint8_t> big(2048, 0x55);
    auto wr = vol.write(f, std::span<const uint8_t>(big.data(), big.size()));
    CHECK(!wr.ok());
    CHECK(wr.status() == Status::IoError);
    medium.set_error(Status::Ok);
    vol.close(f);
    CHECK(vol.format() == Status::Ok);
}

template <typename Volume>
void full_volume_suite()
{
    MemoryBlockDevice medium(64u * 1024u, 4096u);
    Volume vol(medium);
    CHECK(vol.mount(true) == Status::Ok);
    OpenOptions w{};
    w.access = FileAccess::Write;
    w.create = true;
    w.truncate = true;
    FileId f = kInvalidFile;
    CHECK(vol.open("/big.bin", w, f) == Status::Ok);
    std::vector<uint8_t> chunk(512, 0x5A);
    Status fail = Status::Ok;
    uint64_t written = 0;
    for (uint32_t i = 0; i < 400; ++i) {
        const auto wr = vol.write(f, std::span<const uint8_t>(chunk.data(), chunk.size()));
        if (!wr.ok()) {
            fail = wr.status();
            break;
        }
        if (wr.value() == 0u) {
            fail = Status::IoError;
            break;
        }
        written += wr.value();
    }
    CHECK(fail == Status::Full);
    CHECK(written > 0);
    CHECK(written < 64u * 1024u);
    vol.close(f);
    CHECK(vol.format() == Status::Ok);
    FileInfo fi{};
    CHECK(vol.stat("/big.bin", fi) == Status::NotFound);
}

template <typename Volume>
void foreign_volume_suite()
{
    MemoryBlockDevice medium(32u * 1024u, 4096u);
    medium.fill(0xA5);
    const std::vector<uint8_t> snapshot = medium.data();
    Volume vol(medium);
    CHECK(vol.mount(false) != Status::Ok);
    CHECK(!vol.mounted());
    CHECK(vol.mount(true) != Status::Ok);
    CHECK(!vol.mounted());
    CHECK(medium.data() == snapshot);
    CHECK(vol.mount(false) != Status::Ok);
    CHECK(medium.data() == snapshot);
    CHECK(vol.format() == Status::Ok);
    CHECK(vol.mounted());
    FileInfo fi{};
    CHECK(vol.stat("/", fi) == Status::Ok);
    CHECK(fi.is_dir);
}

template <typename Volume>
void sd_volume_suite()
{
    SimulatedSdio card;
    SdCardBlockDevice dev(card, sd_cfg());
    CHECK(dev.init() == Status::Ok);
    card.record_ = false;
    Volume vol(dev);
    CHECK(vol.mount(true) == Status::Ok);
    const uint8_t msg[8] = {'s', 'd', '-', 's', 't', 'o', 'r', 'e'};
    CHECK(write_file_bytes(vol, "/sd.txt",
                           std::span<const uint8_t>(msg, sizeof(msg))) == Status::Ok);
    FileInfo fi{};
    CHECK(vol.stat("/sd.txt", fi) == Status::Ok);
    CHECK(!fi.is_dir);
    CHECK_EQ_INT(fi.size, 8);
    Status st = Status::Ok;
    std::vector<uint8_t> bytes = read_file_bytes(vol, "/sd.txt", st);
    CHECK(st == Status::Ok);
    CHECK(bytes_equal(bytes, "sd-store"));
    CHECK(vol.unmount() == Status::Ok);

    Volume again(dev);
    CHECK(again.mount(false) == Status::Ok);
    bytes = read_file_bytes(again, "/sd.txt", st);
    CHECK(st == Status::Ok);
    CHECK(bytes_equal(bytes, "sd-store"));
    CHECK(again.format() == Status::Ok);
    CHECK(again.stat("/sd.txt", fi) == Status::NotFound);
    CHECK(again.unmount() == Status::Ok);
    dev.deinit();
    CHECK(!dev.initialized());
}

#ifdef COGITOR_FS_HAVE_LITTLEFS
void test_littlefs_validation()
{
    using V = LittleFsVolume;
    {
        MemoryBlockDevice m(64u * 1024u, 4096u);
        V::Config cfg{};
        cfg.block_cycles = 0;
        V v(m, cfg);
        CHECK(v.mount(true) == Status::InvalidArg);
    }
    {
        MemoryBlockDevice m(64u * 1024u, 4096u);
        V::Config cfg{};
        cfg.cache_size = 0;
        V v1(m, cfg);
        CHECK(v1.mount(true) == Status::InvalidArg);
        cfg.cache_size = 1024;
        V v2(m, cfg);
        CHECK(v2.mount(true) == Status::InvalidArg);
        cfg.cache_size = 300;
        V v3(m, cfg);
        CHECK(v3.mount(true) == Status::InvalidArg);
        cfg.cache_size = 512;
        cfg.lookahead_size = 0;
        V v4(m, cfg);
        CHECK(v4.mount(true) == Status::InvalidArg);
        cfg.lookahead_size = 65;
        V v5(m, cfg);
        CHECK(v5.mount(true) == Status::InvalidArg);
        cfg.lookahead_size = 32;
        cfg.volume_bytes = 64u * 1024u + 1u;
        V v6(m, cfg);
        CHECK(v6.mount(true) == Status::InvalidArg);
        cfg.volume_bytes = 4096u;
        V v7(m, cfg);
        CHECK(v7.mount(true) == Status::InvalidArg);
    }
    {
        MemoryBlockDevice m(64u * 1024u, 4096u);
        V::Config cfg{};
        cfg.cache_size = 256;
        V v(m, cfg);
        CHECK(v.mount(true) == Status::Ok);
        CHECK(v.unmount() == Status::Ok);
    }
    {
        MemoryBlockDevice m(64u * 1024u, 4096u);
        V::Config cfg{};
        cfg.volume_bytes = 32768u;
        V v(m, cfg);
        CHECK(v.mount(true) == Status::Ok);
        auto info = v.info();
        CHECK(info.ok());
        CHECK_EQ_INT(info.value().total_bytes, 32768u);
        CHECK(v.unmount() == Status::Ok);
    }
    {
        MemoryBlockDevice m(8192u, 4096u);
        V v(m);
        CHECK(v.mount(true) == Status::Ok);
        CHECK(v.unmount() == Status::Ok);
    }
    {
        MemoryBlockDevice m(4096u, 4096u);
        V v(m);
        CHECK(v.mount(true) == Status::InvalidArg);
    }
    {
        MemoryBlockDevice m(64u * 1024u, 64u, 1u, 1u);
        V v(m);
        CHECK(v.mount(true) == Status::InvalidArg);
    }
}
#endif

#ifdef COGITOR_FS_HAVE_SPIFFS
void test_spiffs_validation()
{
    using V = SpiffsVolume;
    {
        MemoryBlockDevice m(64u * 1024u, 4096u);
        V::Config cfg{};
        cfg.page_size = 128;
        V v1(m, cfg);
        CHECK(v1.mount(true) == Status::InvalidArg);
        cfg.page_size = 0;
        V v2(m, cfg);
        CHECK(v2.mount(true) == Status::InvalidArg);
        cfg.page_size = 1024;
        V v3(m, cfg);
        CHECK(v3.mount(true) == Status::InvalidArg);
        cfg.page_size = 300;
        V v4(m, cfg);
        CHECK(v4.mount(true) == Status::InvalidArg);
        cfg.page_size = 256;
        cfg.volume_bytes = 64u * 1024u + 1u;
        V v5(m, cfg);
        CHECK(v5.mount(true) == Status::InvalidArg);
        cfg.volume_bytes = 8192u;
        V v6(m, cfg);
        CHECK(v6.mount(true) == Status::InvalidArg);
    }
    {
        MemoryBlockDevice m(64u * 1024u, 4096u);
        V::Config cfg{};
        cfg.volume_bytes = 32768u;
        V v(m, cfg);
        CHECK(v.mount(true) == Status::Ok);
        auto info = v.info();
        CHECK(info.ok());
        CHECK(info.value().total_bytes > 0 && info.value().total_bytes <= 32768u);
        CHECK(v.unmount() == Status::Ok);
    }
    {
        MemoryBlockDevice m(64u * 1024u, 4096u);
        V::Config cfg{};
        cfg.page_size = 512;
        V v(m, cfg);
        CHECK(v.mount(true) == Status::Ok);
        const uint8_t data[2] = {4, 5};
        CHECK(write_file_bytes(v, "/p512.bin",
                               std::span<const uint8_t>(data, 2)) == Status::Ok);
        Status st = Status::Ok;
        const std::vector<uint8_t> bytes = read_file_bytes(v, "/p512.bin", st);
        CHECK(st == Status::Ok);
        CHECK_EQ_INT(bytes.size(), 2);
        CHECK(v.unmount() == Status::Ok);
    }
    {
        MemoryBlockDevice m(8192u, 4096u);
        V v(m);
        CHECK(v.mount(true) == Status::InvalidArg);
    }
    {
        MemoryBlockDevice m(64u * 1024u, 256u);
        V v(m);
        CHECK(v.mount(true) == Status::InvalidArg);
    }
    {
        MemoryBlockDevice m(64u * 1024u, 512u);
        V v(m);
        CHECK(v.mount(true) == Status::InvalidArg);
    }
    {
        MemoryBlockDevice m(64u * 1024u, 1024u);
        V v(m);
        CHECK(v.mount(true) == Status::Ok);
        CHECK(v.unmount() == Status::Ok);
    }
}
#endif

} // namespace

void fs()
{
    test_memory_block_device();
    test_sd_init_sdhc();
    test_sd_data_sdhc();
    test_sd_sc();
    test_sd_init_edge_cases();
    test_sd_config_validation();
#ifdef COGITOR_FS_HAVE_LITTLEFS
    common_volume_suite<LittleFsVolume>(false);
    error_volume_suite<LittleFsVolume>();
    full_volume_suite<LittleFsVolume>();
    foreign_volume_suite<LittleFsVolume>();
    test_littlefs_validation();
    sd_volume_suite<LittleFsVolume>();
#endif
#ifdef COGITOR_FS_HAVE_SPIFFS
    common_volume_suite<SpiffsVolume>(true);
    error_volume_suite<SpiffsVolume>();
    full_volume_suite<SpiffsVolume>();
    foreign_volume_suite<SpiffsVolume>();
    test_spiffs_validation();
    sd_volume_suite<SpiffsVolume>();
#endif
}

} // namespace tests

