#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/fixed_string.hpp"
#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/core/sha256.hpp"
#include "cogitor/ota/downloader.hpp"
#include "cogitor/ota/manifest.hpp"
#include "cogitor/ota/target.hpp"

namespace cogitor::ota {

/// Capacity of the composed download-failure wording: "download failed: TLS
/// certificate not trusted" plus a three-digit HTTP status is the longest case.
inline constexpr std::size_t COGITOR_OTA_REASON_MAX = 48;

enum class Outcome : uint8_t {
    Completed,
    InvalidManifest,
    DownloadFailed,
    ChecksumFailed,
    FlashFailed,
    Cancelled,
    Busy,
};

struct UpdaterOptions {
    uint64_t max_image_bytes = 0; ///< 0 = unlimited
    uint8_t progress_step = 10;   ///< percent delta for intermediate reports; 1..99
};

/// Synchronous OTA installer: fetch -> erase/program blocks -> SHA-256 check ->
/// commit. Progress follows Cogitor IoT `o/p`: 0 start, 1..99 download, 101
/// done, -1 download/size failure, -2 SHA-256 mismatch, -3 flash failure,
/// -4 cancelled.
class Updater {
public:
    using ProgressCallback =
        function_ref<void(std::string_view module, int step, std::string_view desc)>;
    using CancelCallback = function_ref<bool()>;

    Updater(Downloader& downloader, FirmwareTarget& target,
            const UpdaterOptions& opts = {}) noexcept;

    /// Parses and installs a raw `o/upd` payload. Parse/policy errors report
    /// step -1 with module "main" and return InvalidManifest.
    Outcome install(std::string_view manifest_json, ProgressCallback progress = {},
                    CancelCallback cancelled = {});
    Outcome install(const Manifest& manifest, ProgressCallback progress = {},
                    CancelCallback cancelled = {});

private:
    enum class SinkFailure : uint8_t { None, Cancelled, SizeMismatch, TooLarge, FlashFailed };

    /// `o/p` wording for a failed fetch: the HTTP status or the transport class
    /// when the downloader can name them, the generic sentence otherwise.
    std::string_view describe_download(Status st, const DownloadError& error) noexcept;

    Status on_chunk(std::span<const uint8_t> data) noexcept;
    bool is_cancelled() noexcept;
    void report(int step, std::string_view desc) noexcept;
    Outcome abort_with(Outcome outcome, int step, std::string_view desc) noexcept;
    Outcome complete_success() noexcept;

    Downloader& downloader_;
    FirmwareTarget& target_;
    UpdaterOptions opts_;

    ProgressCallback progress_{};
    CancelCallback cancel_{};
    std::string_view module_{};
    FixedString<COGITOR_OTA_SHA256_MAX> expected_sha256_{};
    FixedString<COGITOR_OTA_REASON_MAX> reason_{};
    core::Sha256 sha_{};
    uint64_t size_ = 0;
    uint64_t max_bytes_ = 0;
    uint64_t total_ = 0;
    uint64_t content_length_ = 0;
    int last_pct_ = 0;
    uint8_t step_ = 10;
    SinkFailure failure_ = SinkFailure::None;
    bool target_begun_ = false;
    bool busy_ = false;
};

} // namespace cogitor::ota
