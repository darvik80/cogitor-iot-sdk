#include "cogitor/app/motor_service.hpp"

#include <cstring>
#include <span>

#include "cogitor/core/json.hpp"
#include "cogitor/hal/system.hpp"

namespace cogitor::app {

namespace {

constexpr size_t kTelemetryMotorBytes = 224;

bool time_reached(uint32_t now, uint32_t deadline) noexcept
{
    return static_cast<int32_t>(now - deadline) >= 0;
}

int status_code(Status st) noexcept
{
    switch (st) {
    case Status::Ok:          return 0;
    case Status::InvalidArg:  return 400;
    case Status::Busy:        return 409;
    case Status::Closed:      return 409;
    case Status::Unsupported: return 501;
    case Status::NotFound:    return 404;
    case Status::Timeout:     return 504;
    default:                  return 500;
    }
}

bool parse_i32(std::string_view raw, int32_t& out) noexcept
{
    int64_t value = 0;
    if (!JsonReader::as_i64(raw, value) || value < INT32_MIN ||
        value > INT32_MAX) {
        return false;
    }
    out = static_cast<int32_t>(value);
    return true;
}

} // namespace

MotorService::MotorService(iot::Session& session, Loop& loop,
                           const MotorServiceOptions& opts) noexcept
    : session_(session), loop_(loop), opts_(opts)
{
    if (opts_.poll_interval_ms == 0u) {
        opts_.poll_interval_ms = 1u;
    }
}

uint32_t MotorService::now_ms() const noexcept
{
    return opts_.clock != nullptr ? opts_.clock() : hal::now_ms();
}

Status MotorService::add(std::string_view id, motor::Motor& motor) noexcept
{
    if (started_) {
        return Status::Busy;
    }
    if (id.empty() || id.size() + 1u > sizeof(entries_[0].id)) {
        return Status::InvalidArg;
    }
    if (lookup(id) != nullptr) {
        return Status::InvalidArg;
    }
    if (count_ >= kMaxMotors) {
        return Status::NoMem;
    }
    if (initialized_) {
        const Status st = motor.begin();
        if (st != Status::Ok) {
            return st;
        }
    }
    Entry& e = entries_[count_];
    std::memcpy(e.id, id.data(), id.size());
    e.id[id.size()] = '\0';
    e.id_len = id.size();
    e.motor = &motor;
    e.service_faults = motor::MotorFault::None;
    e.active_command = false;
    e.last_command_ms = 0;
    ++count_;
    return Status::Ok;
}

MotorService::Entry* MotorService::lookup(std::string_view id) noexcept
{
    for (size_t i = 0; i < count_; ++i) {
        if (std::string_view(entries_[i].id, entries_[i].id_len) == id) {
            return &entries_[i];
        }
    }
    return nullptr;
}

motor::Motor* MotorService::find(std::string_view id) noexcept
{
    Entry* e = lookup(id);
    return e != nullptr ? e->motor : nullptr;
}

motor::MotorStatus MotorService::snapshot(const Entry& e) const noexcept
{
    motor::MotorStatus st = e.motor->status();
    st.faults |= e.service_faults;
    if (st.faults != motor::MotorFault::None) {
        st.state = motor::MotorState::Fault;
    }
    return st;
}

bool MotorService::write_snapshot(JsonWriter& w, const Entry& e) const noexcept
{
    const motor::MotorStatus st = snapshot(e);
    return w.begin_object() &&
           w.key("id") &&
           w.string(std::string_view(e.id, e.id_len)) &&
           w.key("enabled") && w.boolean(st.enabled) &&
           w.key("state") && w.string(motor::motor_state_name(st.state)) &&
           w.key("mode") && w.string(motor::motor_mode_name(st.mode)) &&
           w.key("faults") && w.u64(motor::fault_bits(st.faults)) &&
           w.key("position") && w.i64(st.position) &&
           w.key("velocity") && w.i64(st.velocity) &&
           w.key("target") && w.i64(st.target) &&
           w.key("duty") && w.u64(st.duty_bp) &&
           w.end_object();
}

bool MotorService::init() noexcept
{
    if (started_ || initialized_) {
        return true;
    }
    for (size_t i = 0; i < count_; ++i) {
        if (entries_[i].motor->begin() != Status::Ok) {
            initialized_ = false;
            return false;
        }
    }
    initialized_ = true;
    return true;
}

bool MotorService::register_rpcs() noexcept
{
    if (!rpc_set_done_) {
        if (session_.register_rpc(
                "motor.set", bind<&MotorService::rpc_set>(this)) != Status::Ok) {
            return false;
        }
        rpc_set_done_ = true;
    }
    if (!rpc_stop_done_) {
        if (session_.register_rpc(
                "motor.stop", bind<&MotorService::rpc_stop>(this)) != Status::Ok) {
            return false;
        }
        rpc_stop_done_ = true;
    }
    if (!rpc_status_done_) {
        if (session_.register_rpc(
                "motor.status", bind<&MotorService::rpc_status>(this)) != Status::Ok) {
            return false;
        }
        rpc_status_done_ = true;
    }
    if (!rpc_home_done_) {
        if (session_.register_rpc(
                "motor.home", bind<&MotorService::rpc_home>(this)) != Status::Ok) {
            return false;
        }
        rpc_home_done_ = true;
    }
    if (!rpc_clear_done_) {
        if (session_.register_rpc(
                "motor.clear_faults", bind<&MotorService::rpc_clear_faults>(this)) !=
            Status::Ok) {
            return false;
        }
        rpc_clear_done_ = true;
    }
    return true;
}

bool MotorService::start() noexcept
{
    if (started_) {
        return true;
    }
    if (!initialized_ && !init()) {
        return false;
    }
    if (!register_rpcs()) {
        return false;
    }

    stats_ = {};
    for (size_t i = 0; i < count_; ++i) {
        entries_[i].service_faults = motor::MotorFault::None;
        entries_[i].active_command = false;
        entries_[i].last_command_ms = 0;
    }
    next_telemetry_ms_ = 0;

    started_ = true;
    timer_id_ = loop_.add_timer(opts_.poll_interval_ms, true,
                                bind<&MotorService::on_tick>(this));
    if (timer_id_ == 0u) {
        started_ = false;
        return false;
    }
    return true;
}

void MotorService::stop() noexcept
{
    if (!started_) {
        return;
    }
    started_ = false;
    if (timer_id_ != 0u) {
        loop_.cancel_timer(timer_id_);
        timer_id_ = 0;
    }
    for (size_t i = 0; i < count_; ++i) {
        Entry& e = entries_[i];
        (void)e.motor->stop(motor::StopMode::Coast);
        e.service_faults = motor::MotorFault::None;
        e.active_command = false;
        e.last_command_ms = 0;
    }
}

bool MotorService::healthy() const noexcept
{
    return started_;
}

void MotorService::on_tick() noexcept
{
    if (!started_) {
        return;
    }
    const uint32_t now = now_ms();
    poll(now);
    if (opts_.telemetry_interval_ms > 0u &&
        time_reached(now, next_telemetry_ms_)) {
        (void)report_status();
        next_telemetry_ms_ = now + opts_.telemetry_interval_ms;
    }
}

void MotorService::poll(uint32_t now_ms) noexcept
{
    if (!started_) {
        return;
    }
    ++stats_.polls;
    for (size_t i = 0; i < count_; ++i) {
        Entry& e = entries_[i];
        e.motor->poll(now_ms);
        if (!e.active_command) {
            continue;
        }
        const motor::MotorStatus st = snapshot(e);
        if (st.faults != motor::MotorFault::None ||
            st.state != motor::MotorState::Running ||
            st.mode == motor::MotorMode::Idle) {
            e.active_command = false;
            continue;
        }
        if (opts_.command_timeout_ms > 0u &&
            static_cast<uint32_t>(now_ms - e.last_command_ms) >=
                opts_.command_timeout_ms) {
            (void)e.motor->stop(motor::StopMode::Coast);
            e.service_faults |= motor::MotorFault::CommandTimeout;
            e.active_command = false;
            ++stats_.timeouts;
        }
    }
}

Status MotorService::report_status() noexcept
{
    if (!started_ || !session_.online()) {
        return Status::Closed;
    }
    char buf[32 + kMaxMotors * kTelemetryMotorBytes];
    JsonWriter w(std::span<char>(buf, sizeof(buf)));
    bool ok = w.begin_object() && w.key("motors") && w.begin_array();
    for (size_t i = 0; ok && i < count_; ++i) {
        ok = write_snapshot(w, entries_[i]);
    }
    ok = ok && w.end_array() && w.end_object();
    if (!ok) {
        return w.overflowed() ? Status::NoMem : Status::InvalidArg;
    }
    const Result<size_t> finished = w.finish();
    if (!finished) {
        return finished.status();
    }
    const Status st = session_.telemetry(
        std::string_view(buf, finished.value()), iot::QoS::AtMostOnce);
    if (st == Status::Ok) {
        ++stats_.telemetry_sent;
    }
    return st;
}

MotorService::IdLookup MotorService::lookup_param(std::string_view params,
                                                  Entry*& out) noexcept
{
    out = nullptr;
    JsonReader rd(params);
    std::string_view raw;
    if (!rd.find("motor", raw)) {
        return IdLookup::BadParam;
    }
    char id_buf[COGITOR_MOTOR_ID_MAX];
    std::string_view id;
    if (!JsonReader::as_string(raw, std::span<char>(id_buf, sizeof(id_buf)), id) ||
        id.empty()) {
        return IdLookup::BadParam;
    }
    Entry* e = lookup(id);
    if (e == nullptr) {
        return IdLookup::NotFound;
    }
    out = e;
    return IdLookup::Ok;
}

int MotorService::rpc_set(std::string_view params, JsonWriter& resp) noexcept
{
    if (!started_) {
        return 503;
    }
    Entry* e = nullptr;
    const IdLookup found = lookup_param(params, e);
    if (found == IdLookup::BadParam) {
        return 400;
    }
    if (found == IdLookup::NotFound) {
        return 404;
    }

    JsonReader rd(params);
    std::string_view raw_velocity;
    std::string_view raw_position;
    const bool has_velocity = rd.find("velocity", raw_velocity);
    const bool has_position = rd.find("position", raw_position);
    if (has_velocity == has_position) {
        return 400;
    }
    int32_t value = 0;
    if (has_velocity) {
        if (!parse_i32(raw_velocity, value)) {
            return 400;
        }
    } else if (!parse_i32(raw_position, value)) {
        return 400;
    }

    if (snapshot(*e).faults != motor::MotorFault::None) {
        return 409;
    }
    const motor::MotorCapability need =
        has_velocity ? motor::MotorCapability::Velocity
                     : motor::MotorCapability::Position;
    if (!motor::has_capability(e->motor->capabilities(), need)) {
        return 501;
    }

    Status st = e->motor->enable();
    if (st != Status::Ok) {
        return status_code(st);
    }
    st = has_velocity ? e->motor->set_velocity(value)
                      : e->motor->set_position(value);
    if (st != Status::Ok) {
        return status_code(st);
    }

    const motor::MotorStatus post = snapshot(*e);
    e->last_command_ms = now_ms();
    e->active_command = post.state == motor::MotorState::Running &&
                        post.mode != motor::MotorMode::Idle;
    ++stats_.commands;
    (void)write_snapshot(resp, *e);
    return 0;
}

int MotorService::rpc_stop(std::string_view params, JsonWriter& resp) noexcept
{
    if (!started_) {
        return 503;
    }
    Entry* e = nullptr;
    const IdLookup found = lookup_param(params, e);
    if (found == IdLookup::BadParam) {
        return 400;
    }
    if (found == IdLookup::NotFound) {
        return 404;
    }

    motor::StopMode mode = motor::StopMode::Coast;
    JsonReader rd(params);
    std::string_view raw_mode;
    if (rd.find("mode", raw_mode)) {
        char mode_buf[16];
        std::string_view name;
        if (!JsonReader::as_string(raw_mode, std::span<char>(mode_buf, sizeof(mode_buf)),
                                   name)) {
            return 400;
        }
        if (name == "coast") {
            mode = motor::StopMode::Coast;
        } else if (name == "brake") {
            mode = motor::StopMode::Brake;
        } else if (name == "hold") {
            mode = motor::StopMode::Hold;
        } else {
            return 400;
        }
    }

    const Status st = e->motor->stop(mode);
    e->active_command = false;
    if (st != Status::Ok) {
        return status_code(st);
    }
    ++stats_.commands;
    (void)write_snapshot(resp, *e);
    return 0;
}

int MotorService::rpc_status(std::string_view params, JsonWriter& resp) noexcept
{
    if (!started_) {
        return 503;
    }
    Entry* e = nullptr;
    const IdLookup found = lookup_param(params, e);
    if (found == IdLookup::BadParam) {
        return 400;
    }
    if (found == IdLookup::NotFound) {
        return 404;
    }
    (void)write_snapshot(resp, *e);
    return 0;
}

int MotorService::rpc_home(std::string_view params, JsonWriter& resp) noexcept
{
    if (!started_) {
        return 503;
    }
    Entry* e = nullptr;
    const IdLookup found = lookup_param(params, e);
    if (found == IdLookup::BadParam) {
        return 400;
    }
    if (found == IdLookup::NotFound) {
        return 404;
    }
    if (snapshot(*e).faults != motor::MotorFault::None) {
        return 409;
    }
    if (!motor::has_capability(e->motor->capabilities(),
                               motor::MotorCapability::Homing)) {
        return 501;
    }
    const Status st = e->motor->home();
    if (st != Status::Ok) {
        if (st == Status::Busy) {
            e->active_command = false;
        }
        return status_code(st);
    }
    e->active_command = false;
    ++stats_.commands;
    (void)write_snapshot(resp, *e);
    return 0;
}

int MotorService::rpc_clear_faults(std::string_view params, JsonWriter& resp) noexcept
{
    if (!started_) {
        return 503;
    }
    Entry* e = nullptr;
    const IdLookup found = lookup_param(params, e);
    if (found == IdLookup::BadParam) {
        return 400;
    }
    if (found == IdLookup::NotFound) {
        return 404;
    }
    e->active_command = false;
    const Status st = e->motor->clear_faults();
    if (st != Status::Ok) {
        return status_code(st);
    }
    e->service_faults = motor::MotorFault::None;
    ++stats_.commands;
    (void)write_snapshot(resp, *e);
    return 0;
}

} // namespace cogitor::app
