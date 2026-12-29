#pragma once

#include <cstdint>
#include <string_view>

#include "cogitor/app/service.hpp"
#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/iot/session.hpp"
#include "cogitor/ota/ota.hpp"

namespace cogitor::app {

struct OtaServiceOptions {
    ota::UpdaterOptions updater{};
    /// A job whose version the device already runs is skipped unless the
    /// manifest forces it. Empty disables the check; pass the value reported by
    /// `IotServiceOptions::fw_version` so both agree.
    std::string_view current_version = {};
    /// Runs after a completed install, once the new version has been reported to
    /// the platform. Typically a reboot wrapper, so it is expected not to return.
    void (*on_installed)(void* ctx) noexcept = nullptr;
    void* on_installed_ctx = nullptr;
};

/// Bridges Cogitor IoT OTA downlinks into `ota::Updater`. `start()` owns
/// `Session::on_ota_update` and `Session::on_ota_cancel`, restoring whatever was
/// attached before on `stop()`. A manifest is parsed on the transport callback and
/// installed later on the loop thread, so the download never runs inside packet
/// processing; progress (`o/p`), the installed version (`o/ver`) and cancellation
/// go back over the same session. The cancel check pumps `Session::poll(0)`, so an
/// `o/can` pushed while the device downloads still reaches this service.
///
/// Only one image at a time: a second manifest for a different version while one
/// is installing is refused with step -1, and a re-push of the running job is
/// ignored. The loop must keep polling the session while the job is queued.
class OtaService final : public Service {
public:
    OtaService(iot::Session& session, Loop& loop, ota::Downloader& downloader,
               ota::FirmwareTarget& target,
               const OtaServiceOptions& opts = {}) noexcept;

    const char* name() const noexcept override { return "ota"; }
    bool start() noexcept override;
    void stop() noexcept override;
    bool healthy() const noexcept override { return started_; }

    /// Receives the raw `o/upd` payload; parses, stores and posts the install.
    void on_ota_update(std::string_view manifest_json) noexcept;
    /// Receives the raw `o/can` payload (`{"module":"main","reason":"..."}`);
    /// an absent or empty module cancels whichever job is in flight.
    void on_ota_cancel(std::string_view payload) noexcept;

    /// A manifest was accepted and its install is still queued on the loop.
    bool pending() const noexcept { return pending_; }
    /// `ota::Updater::install` is executing.
    bool installing() const noexcept { return installing_; }

private:
    void run_job() noexcept;
    void report(std::string_view module, int step, std::string_view desc) noexcept;
    bool cancelled() noexcept;

    iot::Session& session_;
    Loop& loop_;
    ota::Updater updater_;
    OtaServiceOptions opts_;
    ota::Manifest job_{};
    function_ref<void(std::string_view json)> prev_ota_update_{};
    function_ref<void(std::string_view json)> prev_ota_cancel_{};
    bool started_ = false;
    bool pending_ = false;
    bool installing_ = false;
    bool cancel_requested_ = false;
};

} // namespace cogitor::app
