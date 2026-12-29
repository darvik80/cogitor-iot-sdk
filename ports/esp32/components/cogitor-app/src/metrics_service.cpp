#include "cogitor/app/metrics_service.hpp"

#include <span>
#include <string_view>

#include "cogitor/hal/system.hpp"

namespace cogitor::app {

MetricsService::MetricsService(iot::Session& session, Loop& loop,
                               const MetricsServiceOptions& opts) noexcept
    : session_(session), loop_(loop), opts_(opts)
{
}

bool MetricsService::init() noexcept
{
    return true;
}

bool MetricsService::start() noexcept
{
    if (started_) {
        return true;
    }
    stats_ = {};
    started_ = true;
    if (opts_.interval_ms == 0u) {
        return true;
    }
    timer_id_ = loop_.add_timer(opts_.interval_ms, true,
                                bind<&MetricsService::on_tick>(this));
    if (timer_id_ == 0u) {
        started_ = false;
        return false;
    }
    return true;
}

void MetricsService::stop() noexcept
{
    started_ = false;
    if (timer_id_ != 0u) {
        loop_.cancel_timer(timer_id_);
        timer_id_ = 0u;
    }
}

bool MetricsService::healthy() const noexcept
{
    return started_;
}

Status MetricsService::add_source(hal::MetricsSource& source) noexcept
{
    if (source_count_ >= kMaxSources) {
        return Status::Full;
    }
    sources_[source_count_++] = &source;
    return Status::Ok;
}

void MetricsService::on_tick() noexcept
{
    (void)report();
}

uint64_t MetricsService::uptime_seconds() const noexcept
{
    return opts_.uptime != nullptr ? opts_.uptime() : hal::uptime_s();
}

Status MetricsService::report() noexcept
{
    if (!session_.online()) {
        return Status::Closed;
    }

    JsonWriter w(std::span<char>(buf_, sizeof(buf_)));
    bool ok = w.begin_object() && w.key("uptimeSeconds") && w.u64(uptime_seconds());
    for (uint8_t i = 0; ok && i < source_count_; ++i) {
        (void)sources_[i]->write(w);
        ok = !w.overflowed();
    }
    if (!ok || !w.end_object()) {
        ++stats_.frames_dropped;
        return w.overflowed() ? Status::NoMem : Status::InvalidArg;
    }
    const Result<size_t> finished = w.finish();
    if (!finished) {
        ++stats_.frames_dropped;
        return finished.status();
    }

    const Status st = session_.telemetry(std::string_view(buf_, finished.value()),
                                         iot::QoS::AtMostOnce);
    if (st == Status::Ok) {
        ++stats_.frames_sent;
    } else {
        ++stats_.frames_dropped;
    }
    return st;
}

} // namespace cogitor::app
