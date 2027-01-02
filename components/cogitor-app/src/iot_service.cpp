#include "cogitor/app/iot_service.hpp"

#include <span>

#include "cogitor/core/json.hpp"
#include "cogitor/hal/system.hpp"

namespace cogitor::app {

namespace {

constexpr int64_t kNtpMaxRttMs = 30000;
constexpr int64_t kRebootDelayMaxMs = 60 * 60 * 1000;
constexpr size_t kLogJsonBuf = 512;
constexpr size_t kMetricsJsonBuf = 320;
constexpr size_t kAttrScratch = 16;

bool time_reached(uint32_t now, uint32_t deadline) noexcept
{
    return static_cast<int32_t>(now - deadline) >= 0;
}

/// Case-insensitive compare without a copy, so an attribute can be written either way.
bool ieq(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        const char c = a[i];
        const char lower = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        if (lower != b[i]) {
            return false;
        }
    }
    return true;
}

/// Rank of a level word. The ESP-IDF log ports say "ERROR" for what the platform calls
/// "crit", so both end at the same rank. `known` is false for a word outside the ladder:
/// the caller decides whether to reject it or to treat an unknown name as INFO.
int level_rank(std::string_view name, bool& known) noexcept
{
    known = true;
    if (ieq(name, "trace")) {
        return kLogTrace;
    }
    if (ieq(name, "debug")) {
        return kLogDebug;
    }
    if (ieq(name, "info")) {
        return kLogInfo;
    }
    if (ieq(name, "warn")) {
        return kLogWarn;
    }
    if (ieq(name, "crit") || ieq(name, "error") || ieq(name, "fatal")) {
        return kLogCrit;
    }
    known = false;
    return kLogInfo;
}

/// A flag the platform pushed: the Go side writes 1/0, the words are accepted too because
/// an attribute is often typed by hand in the UI.
bool flag_token(std::string_view v, bool& out) noexcept
{
    if (v == "1" || ieq(v, "true")) {
        out = true;
        return true;
    }
    if (v == "0" || ieq(v, "false")) {
        out = false;
        return true;
    }
    return false;
}

bool read_flag(std::string_view raw, bool& out) noexcept
{
    if (flag_token(raw, out)) {
        return true;
    }
    char buf[kAttrScratch];
    std::string_view text;
    return JsonReader::as_string(raw, std::span<char>(buf), text) && flag_token(text, out);
}

/// Keeps a configured floor inside the ladder so an out-of-range option cannot switch
/// every log off (above crit) or on (below trace).
int clamp_level(int rank) noexcept
{
    if (rank < kLogTrace) {
        return kLogTrace;
    }
    return rank > kLogCrit ? kLogCrit : rank;
}

/// The platform's word for a rank; an echoed attribute has to use them, not the firmware
/// spellings, or the next desired push looks like a change.
std::string_view level_name(int rank) noexcept
{
    switch (rank) {
        case kLogTrace: return "trace";
        case kLogDebug: return "debug";
        case kLogWarn:  return "warn";
        case kLogCrit:  return "crit";
        default:        return "info";
    }
}

} // namespace

IotService::IotService(iot::Session& session, Loop& loop,
                       const IotServiceOptions& opts) noexcept
    : session_(session), loop_(loop), opts_(opts)
{
    opts_.log_level = clamp_level(opts_.log_level);
    logs_enabled_ = opts_.logs_enabled;
    log_level_ = opts_.log_level;
    if (opts_.poll_interval_ms == 0u) {
        opts_.poll_interval_ms = 1u;
    }
    if (opts_.retry_min_ms == 0u) {
        opts_.retry_min_ms = 1u;
    }
    if (opts_.retry_max_ms < opts_.retry_min_ms) {
        opts_.retry_max_ms = opts_.retry_min_ms;
    }
}

uint32_t IotService::now_ms() const noexcept
{
    return opts_.clock != nullptr ? opts_.clock() : hal::now_ms();
}

bool IotService::check_net_up() const noexcept
{
    return opts_.net_up != nullptr ? opts_.net_up() : hal::net_up();
}

int64_t IotService::now_epoch_ms() const noexcept
{
    if (opts_.epoch_clock == nullptr) {
        return 0;
    }
    return opts_.epoch_clock() + (ntp_synced_ ? ntp_offset_ms_ : 0);
}

bool IotService::init() noexcept
{
    return true;
}

bool IotService::start() noexcept
{
    if (started_) {
        return true;
    }

    stats_ = {};
    net_available_ = check_net_up();
    transport_active_ = false;
    ntp_pending_ = false;
    ntp_synced_ = false;
    ntp_periodic_ = false;
    // A restart runs on the configuration again; the platform's push is re-applied when it
    // reports the desired attributes on connect, and the echo below gets there sooner.
    logs_enabled_ = opts_.logs_enabled;
    log_level_ = opts_.log_level;
    ntp_offset_ms_ = 0;
    ntp_sent_epoch_ms_ = 0;
    retry_delay_ms_ = opts_.retry_min_ms;
    next_retry_ms_ = 0;
    next_ntp_ms_ = 0;
    next_metrics_ms_ = 0;
    reboot_pending_ = false;

    // Claimed once for the object's life: Session never drops an RPC entry, so a restart must not
    // register the method twice.
    if (opts_.reboot != nullptr && !reboot_claimed_) {
        if (session_.register_rpc("reboot", bind<&IotService::on_reboot>(this)) != Status::Ok) {
            return false;
        }
        reboot_claimed_ = true;
    }

    net_up_sub_ = loop_.subscribe(SystemEvent::NetUp,
                                  bind<&IotService::on_net_up>(this));
    if (net_up_sub_ == 0u) {
        return false;
    }
    net_down_sub_ = loop_.subscribe(SystemEvent::NetDown,
                                    bind<&IotService::on_net_down>(this));
    if (net_down_sub_ == 0u) {
        loop_.unsubscribe(net_up_sub_);
        net_up_sub_ = 0;
        return false;
    }

    prev_online_ = session_.on_online;
    prev_offline_ = session_.on_offline;
    prev_ntp_response_ = session_.on_ntp_response;
    session_.on_online = bind<&IotService::on_online>(this);
    session_.on_offline = bind<&IotService::on_offline>(this);
    session_.on_ntp_response = bind<&IotService::on_ntp_response>(this);

    started_ = true;
    timer_id_ = loop_.add_timer(opts_.poll_interval_ms, true,
                                bind<&IotService::on_tick>(this));
    if (timer_id_ == 0u) {
        started_ = false;
        session_.on_online = prev_online_;
        session_.on_offline = prev_offline_;
        session_.on_ntp_response = prev_ntp_response_;
        prev_online_ = {};
        prev_offline_ = {};
        prev_ntp_response_ = {};
        loop_.unsubscribe(net_up_sub_);
        loop_.unsubscribe(net_down_sub_);
        net_up_sub_ = 0;
        net_down_sub_ = 0;
        return false;
    }

    if (net_available_) {
        attempt_connect(now_ms());
    }
    return started_;
}

void IotService::stop() noexcept
{
    started_ = false;

    if (timer_id_ != 0u) {
        loop_.cancel_timer(timer_id_);
        timer_id_ = 0;
    }
    if (net_up_sub_ != 0u) {
        loop_.unsubscribe(net_up_sub_);
        net_up_sub_ = 0;
    }
    if (net_down_sub_ != 0u) {
        loop_.unsubscribe(net_down_sub_);
        net_down_sub_ = 0;
    }

    const bool was_active = transport_active_;
    transport_active_ = false;
    ntp_pending_ = false;
    ntp_periodic_ = false;
    next_metrics_ms_ = 0;
    reboot_pending_ = false;
    if (was_active) {
        session_.stop();
    }

    session_.on_online = prev_online_;
    session_.on_offline = prev_offline_;
    session_.on_ntp_response = prev_ntp_response_;
    prev_online_ = {};
    prev_offline_ = {};
    prev_ntp_response_ = {};
}

bool IotService::healthy() const noexcept
{
    return started_;
}

void IotService::attempt_connect(uint32_t now) noexcept
{
    if (!started_ || !net_available_ || transport_active_) {
        return;
    }
    const Status st = session_.start();
    if (!started_) {
        // A callback fired from start() stopped the service; undo the start.
        session_.stop();
        return;
    }
    if (st == Status::Ok) {
        transport_active_ = true;
        last_connect_status_ = Status::Ok;
        retry_delay_ms_ = opts_.retry_min_ms;
        next_retry_ms_ = 0;
        return;
    }
    last_connect_status_ = st;
    ++stats_.connect_failures;
    const uint32_t delay = retry_delay_ms_;
    next_retry_ms_ = now + delay;
    const uint64_t doubled = static_cast<uint64_t>(delay) * 2u;
    retry_delay_ms_ = doubled > opts_.retry_max_ms
                          ? opts_.retry_max_ms
                          : static_cast<uint32_t>(doubled);
}

void IotService::handle_net_up(uint32_t now) noexcept
{
    net_available_ = true;
    retry_delay_ms_ = opts_.retry_min_ms;
    next_retry_ms_ = 0;
    if (!transport_active_) {
        attempt_connect(now);
    }
}

void IotService::handle_net_down() noexcept
{
    net_available_ = false;
    retry_delay_ms_ = opts_.retry_min_ms;
    next_retry_ms_ = 0;
    ntp_pending_ = false;
    ntp_periodic_ = false;
    next_metrics_ms_ = 0;

    const bool was_active = transport_active_;
    transport_active_ = false;
    if (was_active) {
        session_.stop();
    }
}

void IotService::on_net_up(const SystemEventData&) noexcept
{
    if (!started_) {
        return;
    }
    handle_net_up(now_ms());
}

void IotService::on_net_down(const SystemEventData&) noexcept
{
    if (!started_) {
        return;
    }
    handle_net_down();
}

void IotService::on_tick() noexcept
{
    if (!started_) {
        return;
    }
    const uint32_t now = now_ms();
    // Ahead of the link checks below: a reset the platform asked for stays owed even if the
    // network drops, and the reply left the socket when the handler returned.
    if (reboot_pending_ && time_reached(now, reboot_due_ms_)) {
        reboot_pending_ = false;
        opts_.reboot(0);
    }
    if (check_net_up() != net_available_) {
        if (net_available_) {
            handle_net_down();
        } else {
            handle_net_up(now);
        }
        if (!started_) {
            return;
        }
    }
    if (!net_available_) {
        return;
    }

    if (!transport_active_) {
        if (time_reached(now, next_retry_ms_)) {
            attempt_connect(now);
        }
        return;
    }

    session_.poll(0);
    if (!started_ || !transport_active_ || !session_.online()) {
        return;
    }

    if (opts_.ntp_enabled && opts_.epoch_clock != nullptr && ntp_periodic_ &&
        time_reached(now, next_ntp_ms_)) {
        send_ntp_request(now);
        if (!started_) {
            return;
        }
    }

    if (opts_.metrics_interval_ms > 0u && time_reached(now, next_metrics_ms_)) {
        (void)send_metrics(now);
        if (!started_) {
            return;
        }
        next_metrics_ms_ = now + opts_.metrics_interval_ms;
    }
}

void IotService::on_online() noexcept
{
    if (!started_) {
        if (prev_online_) {
            prev_online_();
        }
        return;
    }
    const uint32_t now = now_ms();
    last_connect_status_ = Status::Ok;
    if (stats_.connects > 0u) {
        ++stats_.reconnects;
    }
    ++stats_.connects;
    ntp_pending_ = false;
    (void)report_log("INFO", "iot", "online");
    if (!opts_.fw_version.empty()) {
        (void)session_.ota_version(opts_.fw_version);
    }
    if (opts_.ntp_enabled && opts_.epoch_clock != nullptr) {
        send_ntp_request(now);
    }
    next_metrics_ms_ = opts_.metrics_interval_ms > 0u
                           ? now + opts_.metrics_interval_ms
                           : 0u;
    if (prev_online_) {
        prev_online_();
    }
}

void IotService::on_offline() noexcept
{
    if (started_) {
        ++stats_.disconnects;
        ntp_pending_ = false;
        ntp_periodic_ = false;
        next_metrics_ms_ = 0;
    }
    if (prev_offline_) {
        prev_offline_();
    }
}

void IotService::send_ntp_request(uint32_t now) noexcept
{
    if (!started_ || !opts_.ntp_enabled || opts_.epoch_clock == nullptr ||
        !session_.online()) {
        return;
    }
    const int64_t t0 = opts_.epoch_clock();
    const Status st = session_.request_ntp(t0);
    if (st == Status::Ok) {
        ntp_pending_ = true;
        ntp_sent_epoch_ms_ = t0;
        ntp_periodic_ = opts_.ntp_resync_ms > 0u;
        next_ntp_ms_ = ntp_periodic_ ? now + opts_.ntp_resync_ms : 0u;
        return;
    }
    ntp_pending_ = false;
    ntp_periodic_ = opts_.ntp_resync_ms > 0u;
    if (ntp_periodic_) {
        const uint32_t delay = opts_.retry_min_ms < opts_.ntp_resync_ms
                                   ? opts_.retry_min_ms
                                   : opts_.ntp_resync_ms;
        next_ntp_ms_ = now + delay;
    }
}

void IotService::on_ntp_response(const iot::NtpResult& result) noexcept
{
    if (started_ && ntp_pending_ && opts_.ntp_enabled &&
        opts_.epoch_clock != nullptr && session_.online()) {
        const int64_t t3 = opts_.epoch_clock();
        int64_t t0 = result.device_send_ms > 0 ? result.device_send_ms
                                               : ntp_sent_epoch_ms_;
        if (t0 <= 0) {
            t0 = t3;
        }
        if (result.server_send_ms > 0 && t3 >= t0 && (t3 - t0) <= kNtpMaxRttMs) {
            int64_t offset = 0;
            if (result.server_recv_ms > 0) {
                offset = ((result.server_recv_ms - t0) +
                          (result.server_send_ms - t3)) /
                         2;
            } else {
                const int64_t rtt = t3 - t0;
                offset = result.server_send_ms + rtt / 2 - t3;
            }
            ntp_offset_ms_ = offset;
            ntp_synced_ = true;
            ntp_pending_ = false;
            ++stats_.ntp_syncs;
            ntp_periodic_ = opts_.ntp_resync_ms > 0u;
            next_ntp_ms_ = ntp_periodic_
                               ? now_ms() + opts_.ntp_resync_ms
                               : 0u;
        } else {
            ntp_pending_ = false;
        }
    }
    if (prev_ntp_response_) {
        prev_ntp_response_(result);
    }
}

/* The controls the console owns on a node's cloud session live on one builtin card named `iot`,
 * which is the row the platform treats as core: it blocks Stop and Restart for it, because
 * dropping the session would also drop the way back. So they are properties rather than lifecycle
 * buttons — `logs` opens and closes the upload, `level` moves the floor, `sync` issues one NTP
 * request. Nothing is mirrored into desired attributes: what the operator reads back is what the
 * device is doing, and a reboot returns the gate to opts_ instead of racing a read-back. */
constexpr const char* kIotManifest =
    R"json({"kind":"builtin","title":"IoT connectivity","abi":2,"description":"Cloud session of this node: log upload with a verbosity floor and an on-demand time sync","properties":[{"key":"logs","type":"boolean","label":"Upload logs","default":true},{"key":"level","type":"enum","label":"Minimum level","values":["trace","debug","info","warn","crit"],"default":"info"},{"key":"sync","type":"boolean","label":"Sync time now (NTP)","default":false}]})json";

const char* IotService::iot_manifest(void*) noexcept
{
    return kIotManifest;
}

/// `sync` reads back false: it is a trigger, not a mode, and an echo of `true` would make every
/// later Save re-arm the request.
bool IotService::iot_write_config(void* ctx, JsonWriter& out) noexcept
{
    const auto* self = static_cast<const IotService*>(ctx);
    return out.begin_object() && out.key("logs") && out.boolean(self->logs_enabled_) &&
           out.key("level") && out.string(level_name(self->log_level_)) &&
           out.key("sync") && out.boolean(false) && out.end_object();
}

/// Shapes are validated before anything lands, so a rejected write leaves the gate and the floor
/// untouched. A sync the link cannot carry is refused instead of quietly dropped, which is the only
/// way the console can tell the operator it did not happen.
Status IotService::iot_set_config(void* ctx, std::string_view config_json) noexcept
{
    auto* self = static_cast<IotService*>(ctx);
    const JsonReader reader{config_json};
    std::string_view raw;
    int enabled = -1;
    int floor = -1;
    bool sync = false;
    bool recognized = false;

    if (reader.find("logs", raw)) {
        bool value = false;
        if (!read_flag(raw, value)) {
            return Status::InvalidArg;
        }
        enabled = value ? 1 : 0;
        recognized = true;
    }
    char scratch[kAttrScratch];
    std::string_view name;
    if (reader.find("level", raw)) {
        bool known = false;
        if (!JsonReader::as_string(raw, std::span<char>(scratch), name)) {
            return Status::InvalidArg;
        }
        const int rank = level_rank(name, known);
        if (!known) {
            return Status::InvalidArg;
        }
        floor = rank;
        recognized = true;
    }
    if (reader.find("sync", raw)) {
        bool value = false;
        if (!read_flag(raw, value)) {
            return Status::InvalidArg;
        }
        sync = value;
        recognized = true;
    }
    if (!recognized) {
        return Status::InvalidArg;
    }
    if (enabled >= 0) {
        self->logs_enabled_ = enabled != 0;
    }
    if (floor >= 0) {
        self->log_level_ = floor;
    }
    if (sync) {
        self->send_ntp_request(self->now_ms());
        if (!self->ntp_pending_) {
            return Status::Unsupported;
        }
    }
    return Status::Ok;
}

/// Start is the recovery the platform offers on a card that reads stopped: bring the service up if
/// the application stopped it, otherwise retry the link now, past the backoff the failed attempts
/// earned. The row flips to running once the session is actually up.
bool IotService::iot_start(void* ctx) noexcept
{
    auto* self = static_cast<IotService*>(ctx);
    if (!self->started_) {
        return self->start();
    }
    if (self->online()) {
        return true;
    }
    if (!self->net_available_) {
        return false;
    }
    self->retry_delay_ms_ = self->opts_.retry_min_ms;
    self->attempt_connect(self->now_ms());
    return true;
}

bool IotService::iot_running(void* ctx) noexcept
{
    return static_cast<const IotService*>(ctx)->online();
}

extensions::ExtensionDef IotService::iot_extension() noexcept
{
    return extensions::ExtensionDef{
        .name = "iot",
        .role = "core",
        .ops = extensions::ExtensionOps{
            .ctx = this,
            .manifest_json = &IotService::iot_manifest,
            .write_config = &IotService::iot_write_config,
            .set_config = &IotService::iot_set_config,
            .start = &IotService::iot_start,
            .running = &IotService::iot_running,
        },
    };
}

/// The platform's `reboot` method. The reply is written first and the reset happens on a later
/// tick, because a chip that is already down never flushes the socket it answered with.
int IotService::on_reboot(std::string_view params, JsonWriter& resp) noexcept
{
    if (!started_ || opts_.reboot == nullptr) {
        return 500;
    }
    int64_t asked = opts_.reboot_delay_ms;
    std::string_view raw;
    const JsonReader reader{params};
    if (reader.find("delayMs", raw) && JsonReader::as_i64(raw, asked)) {
        if (asked < 0) {
            asked = 0;
        }
    }
    if (asked > kRebootDelayMaxMs) {
        asked = kRebootDelayMaxMs;
    }
    const uint32_t delay = static_cast<uint32_t>(asked);
    if (!(resp.begin_object() && resp.key("delayMs") && resp.u64(delay) && resp.end_object())) {
        return 500;
    }
    reboot_due_ms_ = now_ms() + delay;
    reboot_pending_ = true;
    return 0;
}

Status IotService::report_log(std::string_view level, std::string_view module,
                              std::string_view message) noexcept
{
    if (level.empty()) {
        return Status::InvalidArg;
    }
    // The platform's switch outranks the caller: a dropped log answers Ok so no caller has
    // to handle the difference between "not wanted" and "could not send".
    bool known = false;
    if (!logs_enabled_ || level_rank(level, known) < log_level_) {
        return Status::Ok;
    }
    if (!started_ || !session_.online()) {
        return Status::Closed;
    }
    const std::string_view mod = module.empty() ? std::string_view("app") : module;
    char buf[kLogJsonBuf];
    JsonWriter w(std::span<char>(buf, sizeof(buf)));
    bool ok = w.begin_object();
    if (opts_.epoch_clock != nullptr) {
        ok = ok && w.key("ts") && w.i64(now_epoch_ms());
    }
    ok = ok && w.key("level") && w.string(level) &&
         w.key("module") && w.string(mod) &&
         w.key("message") && w.string(message) &&
         w.end_object();
    if (!ok) {
        return w.overflowed() ? Status::NoMem : Status::InvalidArg;
    }
    const Result<size_t> finished = w.finish();
    if (!finished) {
        return finished.status();
    }
    const Status st = session_.log(std::string_view(buf, finished.value()),
                                   iot::QoS::AtMostOnce);
    if (st == Status::Ok) {
        ++stats_.logs_sent;
    }
    return st;
}

Status IotService::send_metrics(uint32_t now) noexcept
{
    if (!started_ || !session_.online()) {
        return Status::Closed;
    }
    char buf[kMetricsJsonBuf];
    JsonWriter w(std::span<char>(buf, sizeof(buf)));
    bool ok = w.begin_object();
    if (opts_.epoch_clock != nullptr) {
        ok = ok && w.key("ts") && w.i64(now_epoch_ms());
    }
    ok = ok && w.key("uptimeMs") && w.u64(now) &&
         w.key("connects") && w.u64(stats_.connects) &&
         w.key("disconnects") && w.u64(stats_.disconnects) &&
         w.key("reconnects") && w.u64(stats_.reconnects) &&
         w.key("connectFailures") && w.u64(stats_.connect_failures) &&
         w.key("ntpSyncs") && w.u64(stats_.ntp_syncs) &&
         w.key("ntpSynced") && w.boolean(ntp_synced_) &&
         w.key("ntpOffsetMs") && w.i64(ntp_offset_ms_) &&
         w.end_object();
    if (!ok) {
        return w.overflowed() ? Status::NoMem : Status::InvalidArg;
    }
    const Result<size_t> finished = w.finish();
    if (!finished) {
        return finished.status();
    }
    const Status st = session_.telemetry(std::string_view(buf, finished.value()),
                                         iot::QoS::AtMostOnce);
    if (st == Status::Ok) {
        ++stats_.metrics_sent;
    }
    return st;
}

Status IotService::report_metrics() noexcept
{
    return send_metrics(now_ms());
}

} // namespace cogitor::app
