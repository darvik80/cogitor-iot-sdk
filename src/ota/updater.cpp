#include "cogitor/ota/updater.hpp"

namespace cogitor::ota {

Updater::Updater(Downloader& downloader, FirmwareTarget& target,
                 const UpdaterOptions& opts) noexcept
    : downloader_(downloader), target_(target), opts_(opts)
{
}

void Updater::report(int step, std::string_view desc) noexcept
{
    if (progress_) {
        progress_(module_, step, desc);
    }
}

bool Updater::is_cancelled() noexcept
{
    return cancel_ && cancel_();
}

Outcome Updater::abort_with(Outcome outcome, int step, const char* desc) noexcept
{
    if (target_begun_) {
        target_.abort();
        target_begun_ = false;
    }
    report(step, desc);
    busy_ = false;
    progress_ = {};
    cancel_ = {};
    return outcome;
}

Outcome Updater::complete_success() noexcept
{
    report(101, "OTA complete");
    busy_ = false;
    progress_ = {};
    cancel_ = {};
    return Outcome::Completed;
}

Outcome Updater::install(std::string_view manifest_json, ProgressCallback progress,
                         CancelCallback cancelled)
{
    if (busy_) {
        if (progress) {
            progress("main", -1, "ota busy");
        }
        return Outcome::Busy;
    }
    const Result<Manifest> parsed = parse_manifest(manifest_json);
    if (!parsed) {
        if (progress) {
            progress("main", -1, "invalid OTA manifest");
        }
        return Outcome::InvalidManifest;
    }
    return install(parsed.value(), progress, cancelled);
}

Outcome Updater::install(const Manifest& manifest, ProgressCallback progress,
                         CancelCallback cancelled)
{
    const std::string_view module = manifest.module.empty()
                                        ? std::string_view("main")
                                        : manifest.module.view();
    if (busy_) {
        if (progress) {
            progress(module, -1, "ota busy");
        }
        return Outcome::Busy;
    }

    const Result<Url> url = parse_url(manifest.url.view());
    if (manifest.version.empty() || !url ||
        !is_valid_sha256_hex(manifest.sha256.view())) {
        if (progress) {
            progress(module, -1, "invalid OTA manifest");
        }
        return Outcome::InvalidManifest;
    }

    busy_ = true;
    progress_ = progress;
    cancel_ = cancelled;
    module_ = module;
    expected_sha256_ = manifest.sha256;
    size_ = manifest.size;
    max_bytes_ = opts_.max_image_bytes;
    step_ = (opts_.progress_step >= 1u && opts_.progress_step <= 99u)
                ? opts_.progress_step
                : static_cast<uint8_t>(10);
    total_ = 0;
    content_length_ = 0;
    last_pct_ = 0;
    failure_ = SinkFailure::None;
    target_begun_ = false;
    sha_ = core::Sha256{};

    report(0, "Starting OTA download");
    if (is_cancelled()) {
        return abort_with(Outcome::Cancelled, -4, "cancelled");
    }
    if (max_bytes_ != 0u && size_ != 0u && size_ > max_bytes_) {
        return abort_with(Outcome::DownloadFailed, -1, "image too large");
    }

    Status st = target_.begin(size_);
    if (st != Status::Ok) {
        return abort_with(Outcome::FlashFailed, -3, "flash begin failed");
    }
    target_begun_ = true;

    if (is_cancelled()) {
        return abort_with(Outcome::Cancelled, -4, "cancelled");
    }

    st = downloader_.fetch(url.value(),
                           cogitor::bind<&Updater::on_chunk>(this),
                           content_length_);

    switch (failure_) {
    case SinkFailure::Cancelled:
        return abort_with(Outcome::Cancelled, -4, "cancelled");
    case SinkFailure::SizeMismatch:
        return abort_with(Outcome::DownloadFailed, -1, "size mismatch");
    case SinkFailure::TooLarge:
        return abort_with(Outcome::DownloadFailed, -1, "image too large");
    case SinkFailure::FlashFailed:
        return abort_with(Outcome::FlashFailed, -3, "flash write failed");
    case SinkFailure::None:
        break;
    }
    if (st != Status::Ok) {
        return abort_with(Outcome::DownloadFailed, -1, "download failed");
    }
    if (is_cancelled()) {
        return abort_with(Outcome::Cancelled, -4, "cancelled");
    }
    if (size_ != 0u && total_ != size_) {
        return abort_with(Outcome::DownloadFailed, -1, "size mismatch");
    }
    if (content_length_ != 0u && total_ != content_length_) {
        return abort_with(Outcome::DownloadFailed, -1, "size mismatch");
    }
    if (total_ == 0u) {
        return abort_with(Outcome::DownloadFailed, -1, "empty image");
    }

    const core::Sha256Digest digest = sha_.finish();
    if (!sha256_matches(digest, expected_sha256_.view())) {
        return abort_with(Outcome::ChecksumFailed, -2, "sha256 mismatch");
    }
    st = target_.finish();
    if (st != Status::Ok) {
        return abort_with(Outcome::FlashFailed, -3, "flash finish failed");
    }
    target_begun_ = false;
    return complete_success();
}

Status Updater::on_chunk(std::span<const uint8_t> data) noexcept
{
    if (failure_ != SinkFailure::None) {
        return Status::Closed;
    }
    if (is_cancelled()) {
        failure_ = SinkFailure::Cancelled;
        return Status::Closed;
    }
    if (data.empty()) {
        return Status::Ok;
    }
    if (data.size() > UINT64_MAX - total_) {
        failure_ = SinkFailure::SizeMismatch;
        return Status::Full;
    }
    const uint64_t next = total_ + data.size();
    if (size_ != 0u && next > size_) {
        failure_ = SinkFailure::SizeMismatch;
        return Status::Full;
    }
    if (max_bytes_ != 0u && next > max_bytes_) {
        failure_ = SinkFailure::TooLarge;
        return Status::Full;
    }
    const Status st = target_.write(data);
    if (st != Status::Ok) {
        failure_ = SinkFailure::FlashFailed;
        return st;
    }
    sha_.update(data);
    total_ = next;

    if (size_ != 0u) {
        uint64_t pct = (total_ * 100u) / size_;
        if (pct > 99u) {
            pct = 99u;
        }
        if (pct >= static_cast<uint64_t>(last_pct_) + step_) {
            last_pct_ = static_cast<int>(pct);
            report(last_pct_, "Downloading firmware");
        }
    }
    return Status::Ok;
}

} // namespace cogitor::ota
