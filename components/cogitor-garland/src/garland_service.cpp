#include "cogitor/garland/garland_service.hpp"

#include <cstring>
#include <span>

#include "cogitor/core/json.hpp"
#include "cogitor/garland/effects.hpp"
#include "cogitor/hal/system.hpp"

namespace cogitor::garland {

namespace {

constexpr const char* kAutoEffects[] = {
    "blink",   "strobe", "breathe", "chase", "comet", "scanner",   "fill",
    "theater", "sparkle", "fire",   "rainbow", "police", "christmas"};

constexpr int kAutoEffectCount =
    static_cast<int>(sizeof(kAutoEffects) / sizeof(kAutoEffects[0]));

} // namespace

const char* GarlandService::manifest_json() noexcept
{
    return R"json({"kind":"builtin","title":"LED garland","abi":2,"description":"WS2812 effects on-device (depends on led)","dependsOn":"led","properties":[{"key":"strips","type":"array","label":"Strips","max":4,"add":{"gpio":16,"length":8},"add_label":"Add strip","remove_label":"Delete strip","fields":[{"key":"gpio","type":"number","label":"GPIO","min":0},{"key":"length","type":"number","label":"LEDs","min":1,"max":256}]},{"key":"mode","type":"enum","label":"Mode","values":["effect","auto"],"default":"effect"},{"key":"effect","type":"enum","label":"Effect","default":"off","values":["off","white","warm","red","green","blue","blink","strobe","breathe","chase","comet","scanner","fill","theater","sparkle","fire","rainbow","police","christmas"]},{"key":"interval_ms","type":"number","label":"Frame interval ms","min":80,"max":5000,"default":200},{"key":"auto_ms","type":"number","label":"Auto cycle ms","min":1000,"max":3600000,"default":8000},{"key":"brightness","type":"number","label":"Brightness","min":1,"max":255,"default":32},{"key":"tz","type":"timezone","label":"Timezone","placeholder":"e.g. Europe/Moscow (empty = local)"},{"key":"quiet","type":"object","label":"Quiet hours (wraps midnight)","fields":[{"key":"enabled","type":"boolean","label":"Enabled","default":false},{"key":"from","type":"time","label":"From","default":"23:00"},{"key":"to","type":"time","label":"To","default":"07:00"},{"key":"effect","type":"enum","label":"Effect","default":"off","values":["off","warm","white","breathe"]}]},{"key":"active","type":"object","label":"Only between (night light)","fields":[{"key":"enabled","type":"boolean","label":"Enabled","default":false},{"key":"from","type":"time","label":"From","default":"18:00"},{"key":"to","type":"time","label":"To","default":"23:00"}]}]})json";
}

extensions::ExtensionDef GarlandService::extension_def() noexcept
{
    return extensions::ExtensionDef{
        .name = "garland",
        .role = "normal",
        .depends_on = "led",
        .ops = extensions::ExtensionOps{
            .ctx = this,
            .manifest_json = &GarlandService::ext_manifest,
            .write_config = &GarlandService::ext_write_config,
            .set_config = &GarlandService::ext_set_config,
            .start = &GarlandService::ext_start,
            .stop = &GarlandService::ext_stop,
            .running = &GarlandService::ext_running,
        },
    };
}

const char* GarlandService::ext_manifest(void*) noexcept
{
    return manifest_json();
}

bool GarlandService::ext_write_config(void* ctx, JsonWriter& out) noexcept
{
    auto* self = static_cast<GarlandService*>(ctx);
    const Result<size_t> written =
        write_config(self->cfg_, std::span<char>(self->config_buf_, sizeof(self->config_buf_)));
    if (!written) {
        return false;
    }
    return out.raw(std::string_view(self->config_buf_, written.value()));
}

Status GarlandService::ext_set_config(void* ctx, std::string_view config_json) noexcept
{
    return static_cast<GarlandService*>(ctx)->set_config(config_json);
}

bool GarlandService::ext_start(void* ctx) noexcept
{
    return static_cast<GarlandService*>(ctx)->start();
}

bool GarlandService::ext_stop(void* ctx) noexcept
{
    static_cast<GarlandService*>(ctx)->stop();
    return true;
}

bool GarlandService::ext_running(void* ctx) noexcept
{
    return static_cast<const GarlandService*>(ctx)->started();
}

GarlandService::GarlandService(LedStripService& leds, iot::Session& session,
                               hal::Storage& storage, Loop& loop,
                               const GarlandServiceOptions& opts) noexcept
    : leds_(leds), session_(session), storage_(storage), loop_(loop), opts_(opts)
{
    cfg_ = default_config();
}

GarlandService::~GarlandService()
{
    stop();
}

void GarlandService::load_config() noexcept
{
    cfg_ = default_config();
    frame_ = 0;
    if (opts_.storage_key == nullptr || opts_.storage_key[0] == '\0') {
        return;
    }
    const Result<size_t> got = storage_.get(
        opts_.storage_key,
        std::span<uint8_t>(reinterpret_cast<uint8_t*>(config_buf_), sizeof(config_buf_)));
    if (!got || got.value() == 0 || got.value() > sizeof(config_buf_)) {
        return;
    }
    Config loaded = default_config();
    if (parse_config(std::string_view(config_buf_, got.value()), loaded) == Status::Ok) {
        cfg_ = loaded;
    }
}

Status GarlandService::save_config() const noexcept
{
    if (opts_.storage_key == nullptr || opts_.storage_key[0] == '\0') {
        return Status::InvalidArg;
    }
    const Result<size_t> written =
        write_config(cfg_, std::span<char>(config_buf_, sizeof(config_buf_)));
    if (!written) {
        return written.status();
    }
    const Status st = storage_.set(
        opts_.storage_key,
        std::span<const uint8_t>(
            reinterpret_cast<const uint8_t*>(config_buf_), written.value()));
    if (st != Status::Ok) {
        return st;
    }
    return storage_.commit();
}

bool GarlandService::init() noexcept
{
    if (initialized_) {
        return true;
    }
    load_config();
    initialized_ = true;
    return true;
}

bool GarlandService::register_rpcs() noexcept
{
    if (!rpc_get_done_) {
        if (session_.register_rpc(
                "garland.get", bind<&GarlandService::rpc_get>(this)) != Status::Ok) {
            return false;
        }
        rpc_get_done_ = true;
    }
    if (!rpc_set_done_) {
        if (session_.register_rpc(
                "garland.set", bind<&GarlandService::rpc_set>(this)) != Status::Ok) {
            return false;
        }
        rpc_set_done_ = true;
    }
    return true;
}

bool GarlandService::start() noexcept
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
    started_ = true;
    attach_strips();
    paint();
    reschedule();
    if (timer_id_ == 0) {
        started_ = false;
        return false;
    }
    return true;
}

void GarlandService::stop() noexcept
{
    if (timer_id_ != 0) {
        loop_.cancel_timer(timer_id_);
        timer_id_ = 0;
    }
    if (!started_) {
        return;
    }
    for (uint8_t i = 0; i < cfg_.strip_count && i < kMaxStrips; ++i) {
        if (leds_.attached(cfg_.strips[i].gpio)) {
            (void)leds_.clear(cfg_.strips[i].gpio);
        }
    }
    started_ = false;
}

bool GarlandService::healthy() const noexcept
{
    return started_;
}

int GarlandService::current_minute() const noexcept
{
    if (opts_.minute_of_day != nullptr) {
        return opts_.minute_of_day();
    }
    return static_cast<int>((hal::now_ms() / 60000u) % 1440u);
}

void GarlandService::attach_strips() noexcept
{
    for (uint8_t i = 0; i < cfg_.strip_count && i < kMaxStrips; ++i) {
        const Strip& s = cfg_.strips[i];
        if (s.length < 1) {
            continue;
        }
        (void)leds_.attach(s.gpio, static_cast<uint16_t>(s.length),
                           static_cast<uint8_t>(cfg_.brightness));
    }
}

void GarlandService::paint() noexcept
{
    const int mins = current_minute();
    bool scheduled = false;
    const char* effect = cfg_.effect;
    if (cfg_.active.enabled) {
        int from = 0;
        int to = 0;
        if (parse_hhmm(cfg_.active.from, from) && parse_hhmm(cfg_.active.to, to) &&
            !in_time_window(mins, from, to)) {
            effect = "off";
            scheduled = true;
        }
    }
    if (!scheduled && cfg_.quiet.enabled) {
        int from = 0;
        int to = 0;
        if (parse_hhmm(cfg_.quiet.from, from) && parse_hhmm(cfg_.quiet.to, to) &&
            in_time_window(mins, from, to)) {
            effect = cfg_.quiet.effect[0] != '\0' ? cfg_.quiet.effect : "off";
            scheduled = true;
        }
    }
    if (!scheduled && std::strcmp(cfg_.mode, "auto") == 0) {
        int cycle = cfg_.auto_ms / (cfg_.interval_ms > 0 ? cfg_.interval_ms : 200);
        if (cycle < 1) {
            cycle = 1;
        }
        effect = kAutoEffects[(frame_ / cycle) % kAutoEffectCount];
    }
    effect = normalize_effect(effect);

    Strip strips[kMaxStrips]{};
    const int strip_count =
        cfg_.strip_count < kMaxStrips ? static_cast<int>(cfg_.strip_count)
                                      : static_cast<int>(kMaxStrips);
    for (int i = 0; i < strip_count; ++i) {
        strips[i] = Strip{cfg_.strips[i].gpio, cfg_.strips[i].length};
    }
    Cmd cmds[kMaxCmd]{};
    const int n = paint_frame(strips, strip_count, effect, frame_, cmds,
                              static_cast<int>(kMaxCmd));
    ++frame_;

    for (int i = 0; i < n; ++i) {
        const Cmd& c = cmds[i];
        if (!leds_.attached(c.gpio)) {
            continue;
        }
        const uint8_t r = c.on ? c.r : 0;
        const uint8_t g = c.on ? c.g : 0;
        const uint8_t b = c.on ? c.b : 0;
        (void)leds_.set_range(c.gpio, static_cast<uint16_t>(c.offset),
                              static_cast<uint16_t>(c.length), r, g, b);
    }
}

void GarlandService::reschedule() noexcept
{
    if (timer_id_ != 0) {
        loop_.cancel_timer(timer_id_);
        timer_id_ = 0;
    }
    int ms = cfg_.interval_ms;
    if (ms < 80) {
        ms = 80;
    }
    if (ms > 5000) {
        ms = 5000;
    }
    if (!effect_needs_tick(cfg_.effect) && std::strcmp(cfg_.mode, "auto") != 0 &&
        !cfg_.quiet.enabled && !cfg_.active.enabled) {
        ms = 15000;
    }
    timer_id_ = loop_.add_timer(static_cast<uint32_t>(ms), true,
                                bind<&GarlandService::on_tick>(this));
}

void GarlandService::on_tick() noexcept
{
    if (!started_) {
        return;
    }
    paint();
}

Result<size_t> GarlandService::config_json(std::span<char> out) const noexcept
{
    return write_config(cfg_, out);
}

Status GarlandService::set_config(std::string_view json) noexcept
{
    if (json.empty()) {
        return Status::InvalidArg;
    }
    Config next = cfg_;
    const Status parsed = parse_config(json, next);
    if (parsed != Status::Ok) {
        return parsed;
    }
    cfg_ = next;
    frame_ = 0;
    const Status saved = save_config();
    if (saved != Status::Ok) {
        return saved;
    }
    if (started_) {
        attach_strips();
        paint();
        reschedule();
    }
    return Status::Ok;
}

int GarlandService::rpc_get(std::string_view, JsonWriter& resp) noexcept
{
    if (!started_) {
        return 503;
    }
    const Result<size_t> written =
        write_config(cfg_, std::span<char>(config_buf_, sizeof(config_buf_)));
    if (!written) {
        return 500;
    }
    (void)resp.raw(std::string_view(config_buf_, written.value()));
    return 0;
}

int GarlandService::rpc_set(std::string_view params, JsonWriter& resp) noexcept
{
    if (!started_) {
        return 503;
    }
    const Status st = set_config(params);
    if (st != Status::Ok) {
        if (st == Status::InvalidArg || st == Status::ParseError) {
            return 400;
        }
        return 500;
    }
    const Result<size_t> written =
        write_config(cfg_, std::span<char>(config_buf_, sizeof(config_buf_)));
    if (!written) {
        return 500;
    }
    (void)resp.raw(std::string_view(config_buf_, written.value()));
    return 0;
}

} // namespace cogitor::garland
