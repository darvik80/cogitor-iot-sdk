#include "cogitor/app/ota_service.hpp"

#include <span>

#include "cogitor/core/json.hpp"

namespace cogitor::app {

namespace {

/// Progress reports for a payload the parser rejected have no module to echo.
constexpr std::string_view kMainModule = "main";

bool same_job(const ota::Manifest& a, const ota::Manifest& b) noexcept
{
    return a.module.view() == b.module.view() && a.version.view() == b.version.view();
}

} // namespace

OtaService::OtaService(iot::Session& session, Loop& loop, ota::Downloader& downloader,
                       ota::FirmwareTarget& target, const OtaServiceOptions& opts) noexcept
    : session_(session), loop_(loop), updater_(downloader, target, opts.updater), opts_(opts)
{
}

bool OtaService::start() noexcept
{
    if (started_) {
        return true;
    }
    pending_ = false;
    installing_ = false;
    cancel_requested_ = false;
    prev_ota_update_ = session_.on_ota_update;
    prev_ota_cancel_ = session_.on_ota_cancel;
    session_.on_ota_update = bind<&OtaService::on_ota_update>(this);
    session_.on_ota_cancel = bind<&OtaService::on_ota_cancel>(this);
    started_ = true;
    return true;
}

void OtaService::stop() noexcept
{
    started_ = false;
    pending_ = false;
    session_.on_ota_update = prev_ota_update_;
    session_.on_ota_cancel = prev_ota_cancel_;
    prev_ota_update_ = {};
    prev_ota_cancel_ = {};
}

void OtaService::on_ota_update(std::string_view manifest_json) noexcept
{
    if (!started_) {
        return;
    }
    const Result<ota::Manifest> parsed = ota::parse_manifest(manifest_json);
    if (!parsed) {
        report(kMainModule, -1, "invalid OTA manifest");
        return;
    }
    if (installing_) {
        // The engine borrows the module name from the manifest it is installing,
        // so the running job keeps its slot. A re-push of that job (the platform
        // flushes pending jobs on reconnect) is a no-op; anything else loses.
        // The refusal is reported even though the platform resolves `o/p` by device
        // only, so it also fails the job being installed: a false failure that the
        // later version report corrects beats a job that reads as pending forever.
        if (!same_job(job_, parsed.value())) {
            report(parsed.value().module.view(), -1, "ota busy");
        }
        return;
    }
    job_ = parsed.value();
    pending_ = true;
    cancel_requested_ = false;
    if (!loop_.post(bind<&OtaService::run_job>(this))) {
        pending_ = false;
        report(job_.module.view(), -1, "loop post queue is full");
    }
}

void OtaService::on_ota_cancel(std::string_view payload) noexcept
{
    if (!started_) {
        return;
    }
    char scratch[COGITOR_OTA_MODULE_MAX + 1] = {};
    std::string_view raw{};
    std::string_view module{};
    const JsonReader rd(payload);
    const bool has_module =
        rd.find("module", raw) && JsonReader::as_string(raw, std::span<char>(scratch), module);
    if (!has_module || module.empty() || module == job_.module.view()) {
        // An unlabelled cancel means whichever job this device is holding.
        cancel_requested_ = true;
    }
}

void OtaService::run_job() noexcept
{
    pending_ = false;
    if (!started_) {
        return;
    }
    const std::string_view module = job_.module.view();
    const std::string_view version = job_.version.view();
    if (cancel_requested_) {
        cancel_requested_ = false;
        report(module, -4, "cancelled before install");
        return;
    }
    if (!opts_.current_version.empty() && version == opts_.current_version && !job_.force) {
        // Close the job instead of leaving it running on the platform: the device
        // already reports this version, so there is nothing to install.
        report(module, 101, "version already installed");
        (void)session_.ota_version(version, module);
        return;
    }
    installing_ = true;
    const ota::Outcome outcome = updater_.install(
        job_, bind<&OtaService::report>(this), bind<&OtaService::cancelled>(this));
    installing_ = false;
    cancel_requested_ = false;
    if (outcome != ota::Outcome::Completed) {
        return;
    }
    // The platform takes the version as the success signal: it closes the job,
    // stores fw_version and lets auto-OTA compare against the catalog later.
    (void)session_.ota_version(version, module);
    if (opts_.on_installed != nullptr) {
        opts_.on_installed(opts_.on_installed_ctx);
    }
}

void OtaService::report(std::string_view module, int step, std::string_view desc) noexcept
{
    (void)session_.ota_progress(module, step, desc);
}

bool OtaService::cancelled() noexcept
{
    // The install owns the loop thread for the whole download, so this is the only
    // place the session gets served: without it `o/can` would never be read.
    session_.poll(0);
    return cancel_requested_;
}

} // namespace cogitor::app
