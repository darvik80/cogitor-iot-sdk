#include "cogitor/garland/led_strip_service.hpp"

#include <cstdint>
#include <cstring>
#include <span>

#include "cogitor/core/json.hpp"
#include "cogitor/garland/config.hpp"

namespace cogitor::garland {

namespace {

bool is_ws(char c) noexcept
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/// The verbs the extension card offers, in the order the manifest lists them.
enum LedAction : int {
    kActNone = 0,
    kActAttach,
    kActDetach,
    kActFill,
    kActClear,
    kActCount
};

constexpr const char* kLedActionNames[kActCount] = {"none", "attach", "detach", "fill",
                                                    "clear"};

int led_action(std::string_view name) noexcept
{
    for (int i = 0; i < kActCount; ++i) {
        if (name == kLedActionNames[i]) {
            return i;
        }
    }
    return -1;
}

/// "RRGGBB" into three bytes, either case.
bool parse_hex6(std::string_view s, uint8_t (&rgb)[3]) noexcept
{
    if (s.size() != 6) {
        return false;
    }
    int acc = 0;
    for (size_t i = 0; i < 6; ++i) {
        const char c = s[i];
        int digit;
        if (c >= '0' && c <= '9') {
            digit = c - '0';
        } else if (c >= 'a' && c <= 'f') {
            digit = c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            digit = c - 'A' + 10;
        } else {
            return false;
        }
        acc = acc * 16 + digit;
    }
    rgb[0] = static_cast<uint8_t>(acc >> 16);
    rgb[1] = static_cast<uint8_t>(acc >> 8);
    rgb[2] = static_cast<uint8_t>(acc);
    return true;
}

constexpr const char kHexDigits[] = "0123456789abcdef";

void format_hex6(const uint8_t (&rgb)[3], char (&out)[7]) noexcept
{
    for (size_t i = 0; i < 3; ++i) {
        out[i * 2] = kHexDigits[rgb[i] >> 4];
        out[i * 2 + 1] = kHexDigits[rgb[i] & 0x0F];
    }
    out[6] = '\0';
}

std::string_view trim_ws(std::string_view s) noexcept
{
    while (!s.empty() && is_ws(s.front())) {
        s.remove_prefix(1);
    }
    while (!s.empty() && is_ws(s.back())) {
        s.remove_suffix(1);
    }
    return s;
}

bool parse_number_int(std::string_view raw, int& out) noexcept
{
    raw = trim_ws(raw);
    if (raw.empty()) {
        return false;
    }
    size_t i = 0;
    bool neg = false;
    if (raw[i] == '-') {
        neg = true;
        ++i;
    }
    if (i >= raw.size()) {
        return false;
    }
    double value = 0.0;
    bool digits = false;
    while (i < raw.size() && raw[i] >= '0' && raw[i] <= '9') {
        value = value * 10.0 + static_cast<double>(raw[i] - '0');
        digits = true;
        ++i;
    }
    if (!digits) {
        return false;
    }
    if (i < raw.size() && raw[i] == '.') {
        ++i;
        double scale = 0.1;
        while (i < raw.size() && raw[i] >= '0' && raw[i] <= '9') {
            value += static_cast<double>(raw[i] - '0') * scale;
            scale *= 0.1;
            ++i;
        }
    }
    int exp = 0;
    if (i < raw.size() && (raw[i] == 'e' || raw[i] == 'E')) {
        ++i;
        bool exp_neg = false;
        if (i < raw.size() && (raw[i] == '+' || raw[i] == '-')) {
            exp_neg = raw[i] == '-';
            ++i;
        }
        bool exp_digits = false;
        while (i < raw.size() && raw[i] >= '0' && raw[i] <= '9') {
            if (exp < 100000) {
                exp = exp * 10 + static_cast<int>(raw[i] - '0');
            }
            exp_digits = true;
            ++i;
        }
        if (!exp_digits) {
            return false;
        }
        if (exp_neg) {
            exp = -exp;
        }
    }
    if (i != raw.size()) {
        return false;
    }
    if (exp > 0) {
        for (int k = 0; k < exp && k < 400; ++k) {
            value *= 10.0;
        }
    } else if (exp < 0) {
        for (int k = 0; k < -exp && k < 400; ++k) {
            value *= 0.1;
        }
    }
    if (neg) {
        value = -value;
    }
    if (value >= 2147483647.0) {
        out = 2147483647;
    } else if (value <= -2147483648.0) {
        out = static_cast<int>(-2147483647 - 1);
    } else {
        out = static_cast<int>(value);
    }
    return true;
}

bool get_required_int(std::string_view params, std::string_view key, int& out) noexcept
{
    JsonReader reader(params);
    std::string_view raw;
    if (!reader.find(key, raw)) {
        return false;
    }
    return parse_number_int(raw, out);
}

int get_optional_int(std::string_view params, std::string_view key, int fallback) noexcept
{
    int value = fallback;
    return get_required_int(params, key, value) ? value : fallback;
}

bool get_optional_bool(std::string_view params, std::string_view key, bool fallback) noexcept
{
    JsonReader reader(params);
    std::string_view raw;
    if (!reader.find(key, raw)) {
        return fallback;
    }
    bool value = fallback;
    return JsonReader::as_bool(raw, value) ? value : fallback;
}

int clamp_byte(int v) noexcept
{
    if (v < 0) {
        return 0;
    }
    if (v > 255) {
        return 255;
    }
    return v;
}

} // namespace

const char* LedStripService::manifest_json() noexcept
{
    return R"json({"kind":"builtin","title":"LED strips","abi":2,"description":"One WS2812 strip at a time: attach it to a GPIO, paint it, dim it, take it down","properties":[{"key":"gpio","type":"number","label":"Strip GPIO","min":0,"max":48},{"key":"attached","type":"boolean","label":"Strip attached","default":false},{"key":"count","type":"number","label":"Pixels","min":1,"max":256},{"key":"brightness","type":"number","label":"Brightness","min":0,"max":255},{"key":"color","type":"string","label":"Color (RRGGBB)","placeholder":"ff8800"},{"key":"action","type":"enum","label":"Action","values":["none","attach","detach","fill","clear"],"default":"none"}]})json";
}

extensions::ExtensionDef LedStripService::extension_def() noexcept
{
    return extensions::ExtensionDef{
        .name = "led",
        .role = "normal",
        .ops = extensions::ExtensionOps{
            .ctx = this,
            .manifest_json = &LedStripService::ext_manifest,
            .write_config = &LedStripService::ext_write_config,
            .set_config = &LedStripService::ext_set_config,
            .start = &LedStripService::ext_start,
            .stop = &LedStripService::ext_stop,
            .running = &LedStripService::ext_running,
        },
    };
}

const char* LedStripService::ext_manifest(void*) noexcept
{
    return manifest_json();
}

bool LedStripService::ext_write_config(void* ctx, JsonWriter& out) noexcept
{
    auto* self = static_cast<LedStripService*>(ctx);
    const int gpio = self->panel_gpio_;
    const Entry* entry = self->find(gpio);
    (void)out.begin_object();
    (void)out.key("gpio");
    (void)out.i64(gpio);
    (void)out.key("attached");
    (void)out.boolean(entry != nullptr);
    (void)out.key("count");
    (void)out.i64(entry != nullptr ? entry->count : self->panel_count_);
    (void)out.key("brightness");
    (void)out.i64(entry != nullptr ? entry->brightness : self->panel_brightness_);
    (void)out.key("color");
    (void)out.string(std::string_view(self->panel_color_, 6));
    (void)out.key("action");
    (void)out.string("none");
    (void)out.end_object();
    return true;
}

Status LedStripService::ext_set_config(void* ctx, std::string_view config_json) noexcept
{
    auto* self = static_cast<LedStripService*>(ctx);
    const JsonReader reader(config_json);
    std::string_view raw;
    std::string_view text;
    char scratch[16];
    int64_t number = 0;

    int gpio = self->panel_gpio_;
    uint16_t count = self->panel_count_;
    uint8_t brightness = self->panel_brightness_;
    uint8_t rgb[3] = {0, 0, 0};
    char color[7] = {};
    std::memcpy(color, self->panel_color_, sizeof(color));
    bool has_brightness = false;
    bool has_color = false;
    int action = kActNone;
    bool recognized = false;

    if (reader.find("gpio", raw)) {
        if (!JsonReader::as_i64(raw, number) || number < 0 || number > 48) {
            return Status::InvalidArg;
        }
        gpio = static_cast<int>(number);
        recognized = true;
    }
    if (reader.find("attached", raw)) {
        // Status the device reports, not a verb: the panel has to show whether the pin is live.
        bool flag = false;
        if (!JsonReader::as_bool(raw, flag)) {
            return Status::InvalidArg;
        }
        recognized = true;
    }
    if (reader.find("count", raw)) {
        if (!JsonReader::as_i64(raw, number) || number < 1 ||
            number > kMaxStripLength || static_cast<size_t>(number) > kMaxPixels) {
            return Status::InvalidArg;
        }
        count = static_cast<uint16_t>(number);
        recognized = true;
    }
    if (reader.find("brightness", raw)) {
        if (!JsonReader::as_i64(raw, number) || number < 0 || number > 255) {
            return Status::InvalidArg;
        }
        brightness = static_cast<uint8_t>(number);
        has_brightness = true;
        recognized = true;
    }
    if (reader.find("color", raw)) {
        if (!JsonReader::as_string(raw, std::span<char>(scratch), text) ||
            !parse_hex6(text, rgb)) {
            return Status::InvalidArg;
        }
        format_hex6(rgb, color);
        has_color = true;
        recognized = true;
    }
    if (reader.find("action", raw)) {
        if (!JsonReader::as_string(raw, std::span<char>(scratch), text)) {
            return Status::InvalidArg;
        }
        action = led_action(text);
        if (action < 0) {
            return Status::InvalidArg;
        }
        recognized = true;
    }
    if (!recognized) {
        return Status::InvalidArg;
    }

    // Valid as a whole: the panel keeps what it was pointed at, verb or no verb.
    self->panel_gpio_ = gpio;
    self->panel_count_ = count;
    std::memcpy(self->panel_color_, color, sizeof(self->panel_color_));
    if (!has_brightness) {
        brightness = self->panel_brightness_;
    }
    self->panel_brightness_ = brightness;

    switch (action) {
    case kActAttach:
        if (const Status st = self->attach(gpio, count, brightness); st != Status::Ok) {
            return st; // the port refuses this pin, or the pool is full
        }
        if (has_color && !self->fill(gpio, rgb[0], rgb[1], rgb[2])) {
            return Status::Unsupported;
        }
        break;
    case kActDetach:
        if (!self->detach(gpio)) {
            return Status::Unsupported; // nothing is wired to that pin: the operator's mistake, not a fault
        }
        break;
    case kActFill:
        if (!self->fill(gpio, rgb[0], rgb[1], rgb[2])) {
            return Status::Unsupported;
        }
        break;
    case kActClear:
        if (!self->clear(gpio)) {
            return Status::Unsupported;
        }
        break;
    default:
        // A color on its own repaints an attached strip: the picker should not be inert.
        if (has_color && !self->fill(gpio, rgb[0], rgb[1], rgb[2])) {
            return Status::Unsupported;
        }
        break;
    }

    if (has_brightness && action != kActAttach && action != kActDetach &&
        !self->set_brightness(gpio, brightness)) {
        return Status::Unsupported;
    }
    return Status::Ok;
}

bool LedStripService::ext_start(void* ctx) noexcept
{
    return static_cast<LedStripService*>(ctx)->start();
}

bool LedStripService::ext_stop(void* ctx) noexcept
{
    static_cast<LedStripService*>(ctx)->stop();
    return true;
}

bool LedStripService::ext_running(void* ctx) noexcept
{
    return static_cast<const LedStripService*>(ctx)->started();
}

LedStripService::LedStripService(hal::LedStrip& hw, iot::Session& session,
                                 const LedStripServiceOptions& opts) noexcept
    : hw_(hw), session_(session), opts_(opts)
{
    for (auto& entry : entries_) {
        entry.gpio = -1;
    }
    for (auto& pixel : frame_) {
        pixel = LedPixel{};
    }
}

LedStripService::~LedStripService()
{
    stop();
}

bool LedStripService::init() noexcept
{
    initialized_ = true;
    return true;
}

bool LedStripService::register_rpcs() noexcept
{
    if (!rpc_attach_done_) {
        if (session_.register_rpc(
                "led_attach", bind<&LedStripService::rpc_attach>(this)) != Status::Ok) {
            return false;
        }
        rpc_attach_done_ = true;
    }
    if (!rpc_detach_done_) {
        if (session_.register_rpc(
                "led_detach", bind<&LedStripService::rpc_detach>(this)) != Status::Ok) {
            return false;
        }
        rpc_detach_done_ = true;
    }
    if (!rpc_list_done_) {
        if (session_.register_rpc(
                "led_list", bind<&LedStripService::rpc_list>(this)) != Status::Ok) {
            return false;
        }
        rpc_list_done_ = true;
    }
    if (!rpc_set_led_done_) {
        if (session_.register_rpc(
                "set_led", bind<&LedStripService::rpc_set_led>(this)) != Status::Ok) {
            return false;
        }
        rpc_set_led_done_ = true;
    }
    return true;
}

bool LedStripService::start() noexcept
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
    return true;
}

void LedStripService::stop() noexcept
{
    detach_all();
    started_ = false;
}

bool LedStripService::healthy() const noexcept
{
    return started_;
}

LedStripService::Entry* LedStripService::find(int gpio) noexcept
{
    if (gpio < 0) {
        return nullptr;
    }
    for (auto& entry : entries_) {
        if (entry.gpio == gpio) {
            return &entry;
        }
    }
    return nullptr;
}

const LedStripService::Entry* LedStripService::find(int gpio) const noexcept
{
    if (gpio < 0) {
        return nullptr;
    }
    for (const auto& entry : entries_) {
        if (entry.gpio == gpio) {
            return &entry;
        }
    }
    return nullptr;
}

LedStripService::Entry* LedStripService::alloc_slot() noexcept
{
    for (auto& entry : entries_) {
        if (entry.gpio < 0) {
            return &entry;
        }
    }
    return nullptr;
}

void LedStripService::destroy_strip(Entry& entry) noexcept
{
    if (entry.gpio >= 0) {
        for (size_t i = 0; i < entry.count; ++i) {
            frame_[i] = LedPixel{};
        }
        (void)hw_.show(entry.gpio,
                       std::span<const LedPixel>(frame_, entry.count));
        hw_.detach(entry.gpio);
    }
    entry.gpio = -1;
    entry.count = 0;
    entry.brightness = 0;
}

bool LedStripService::refresh_entry(Entry& entry) noexcept
{
    const uint32_t bri = entry.brightness;
    for (size_t i = 0; i < entry.count; ++i) {
        frame_[i].r = static_cast<uint8_t>((entry.pixels[i].r * bri) / 255u);
        frame_[i].g = static_cast<uint8_t>((entry.pixels[i].g * bri) / 255u);
        frame_[i].b = static_cast<uint8_t>((entry.pixels[i].b * bri) / 255u);
    }
    return hw_.show(entry.gpio,
                    std::span<const LedPixel>(frame_, entry.count)) ==
           Status::Ok;
}

Status LedStripService::show_pixels(int gpio,
                                    std::span<const LedPixel> pixels) noexcept
{
    return hw_.show(gpio, pixels);
}

Status LedStripService::attach(int gpio, uint16_t count, uint8_t brightness) noexcept
{
    if (gpio < 0 || count < 1 || count > kMaxPixels) {
        return Status::InvalidArg;
    }
    if (brightness == 0) {
        brightness = opts_.default_brightness;
    }
    if (Entry* existing = find(gpio); existing != nullptr) {
        destroy_strip(*existing);
    }
    Entry* slot = alloc_slot();
    if (slot == nullptr) {
        return Status::NoMem;
    }
    const Status st = hw_.attach(gpio, count);
    if (st != Status::Ok) {
        return st;
    }
    slot->gpio = gpio;
    slot->count = count;
    slot->brightness = brightness;
    for (size_t i = 0; i < count; ++i) {
        slot->pixels[i] = LedPixel{};
    }
    for (size_t i = 0; i < count; ++i) {
        frame_[i] = LedPixel{};
    }
    (void)hw_.show(gpio, std::span<const LedPixel>(frame_, count));
    return Status::Ok;
}

bool LedStripService::detach(int gpio) noexcept
{
    Entry* entry = find(gpio);
    if (entry == nullptr) {
        return false;
    }
    destroy_strip(*entry);
    return true;
}

void LedStripService::detach_all() noexcept
{
    for (auto& entry : entries_) {
        if (entry.gpio >= 0) {
            destroy_strip(entry);
        }
    }
}

bool LedStripService::attached(int gpio) const noexcept
{
    return find(gpio) != nullptr;
}

uint16_t LedStripService::led_count(int gpio) const noexcept
{
    const Entry* entry = find(gpio);
    return entry != nullptr ? entry->count : 0u;
}

uint8_t LedStripService::brightness(int gpio) const noexcept
{
    const Entry* entry = find(gpio);
    return entry != nullptr ? entry->brightness : 0u;
}

uint8_t LedStripService::strip_count() const noexcept
{
    uint8_t n = 0;
    for (const auto& entry : entries_) {
        if (entry.gpio >= 0) {
            ++n;
        }
    }
    return n;
}

uint8_t LedStripService::list(LedStripInfo* out, uint8_t max) const noexcept
{
    if (out == nullptr || max == 0) {
        return 0;
    }
    uint8_t n = 0;
    for (const auto& entry : entries_) {
        if (entry.gpio < 0) {
            continue;
        }
        if (n >= max) {
            break;
        }
        out[n++] = LedStripInfo{entry.gpio, entry.count, entry.brightness};
    }
    return n;
}

bool LedStripService::set_brightness(int gpio, uint8_t brightness) noexcept
{
    Entry* entry = find(gpio);
    if (entry == nullptr) {
        return false;
    }
    entry->brightness = brightness;
    return refresh_entry(*entry);
}

bool LedStripService::set_pixel(int gpio, uint16_t index, uint8_t r, uint8_t g,
                                uint8_t b) noexcept
{
    Entry* entry = find(gpio);
    if (entry == nullptr || index >= entry->count) {
        return false;
    }
    entry->pixels[index] = LedPixel{r, g, b};
    return true;
}

bool LedStripService::set_range(int gpio, uint16_t offset, uint16_t length,
                                uint8_t r, uint8_t g, uint8_t b) noexcept
{
    if (length == 0) {
        return false;
    }
    Entry* entry = find(gpio);
    if (entry == nullptr ||
        static_cast<uint32_t>(offset) + static_cast<uint32_t>(length) > entry->count) {
        return false;
    }
    for (uint16_t i = 0; i < length; ++i) {
        entry->pixels[static_cast<size_t>(offset + i)] = LedPixel{r, g, b};
    }
    return refresh_entry(*entry);
}

bool LedStripService::fill(int gpio, uint8_t r, uint8_t g, uint8_t b) noexcept
{
    Entry* entry = find(gpio);
    if (entry == nullptr) {
        return false;
    }
    for (size_t i = 0; i < entry->count; ++i) {
        entry->pixels[i] = LedPixel{r, g, b};
    }
    return refresh_entry(*entry);
}

bool LedStripService::clear(int gpio) noexcept
{
    return fill(gpio, 0, 0, 0);
}

bool LedStripService::refresh(int gpio) noexcept
{
    Entry* entry = find(gpio);
    if (entry == nullptr) {
        return false;
    }
    return refresh_entry(*entry);
}

int LedStripService::rpc_attach(std::string_view params, JsonWriter& resp) noexcept
{
    if (!started_) {
        return 503;
    }
    int gpio = 0;
    int count = 0;
    if (!get_required_int(params, "gpio", gpio) ||
        !get_required_int(params, "count", count)) {
        return 400;
    }
    if (gpio < 0 || count < 1 || count > kMaxStripLength ||
        static_cast<size_t>(count) > kMaxPixels) {
        return 400;
    }
    const int bri = clamp_byte(get_optional_int(params, "brightness", 0));
    const Status st = attach(gpio, static_cast<uint16_t>(count), static_cast<uint8_t>(bri));
    if (st == Status::InvalidArg) {
        return 400; // the port refuses this pin (SPI flash / PSRAM GPIO)
    }
    if (st != Status::Ok) {
        return 500;
    }
    (void)resp.begin_object();
    (void)resp.key("gpio");
    (void)resp.i64(gpio);
    (void)resp.key("count");
    (void)resp.i64(count);
    (void)resp.key("brightness");
    (void)resp.i64(brightness(gpio));
    (void)resp.end_object();
    return 0;
}

int LedStripService::rpc_detach(std::string_view params, JsonWriter& resp) noexcept
{
    if (!started_) {
        return 503;
    }
    int gpio = 0;
    if (!get_required_int(params, "gpio", gpio)) {
        return 400;
    }
    if (!detach(gpio)) {
        return 404;
    }
    (void)resp.begin_object();
    (void)resp.key("gpio");
    (void)resp.i64(gpio);
    (void)resp.end_object();
    return 0;
}

int LedStripService::rpc_list(std::string_view, JsonWriter& resp) noexcept
{
    if (!started_) {
        return 503;
    }
    LedStripInfo infos[8] = {};
    const uint8_t n = list(infos, 8);
    (void)resp.begin_object();
    (void)resp.key("strips");
    (void)resp.begin_array();
    for (uint8_t i = 0; i < n; ++i) {
        (void)resp.begin_object();
        (void)resp.key("gpio");
        (void)resp.i64(infos[i].gpio);
        (void)resp.key("count");
        (void)resp.i64(infos[i].count);
        (void)resp.key("brightness");
        (void)resp.i64(infos[i].brightness);
        (void)resp.end_object();
    }
    (void)resp.end_array();
    (void)resp.end_object();
    return 0;
}

int LedStripService::rpc_set_led(std::string_view params, JsonWriter& resp) noexcept
{
    (void)resp;
    if (!started_) {
        return 503;
    }
    int gpio = 0;
    int offset = 0;
    int length = 0;
    if (!get_required_int(params, "gpio", gpio) ||
        !get_required_int(params, "offset", offset) ||
        !get_required_int(params, "length", length)) {
        return 400;
    }
    if (!attached(gpio)) {
        return 404;
    }
    if (offset < 0 || length < 1 ||
        static_cast<uint32_t>(offset) + static_cast<uint32_t>(length) >
            led_count(gpio)) {
        return 400;
    }
    const bool on = get_optional_bool(params, "on", true);
    int r = clamp_byte(get_optional_int(params, "r", 255));
    int g = clamp_byte(get_optional_int(params, "g", 255));
    int b = clamp_byte(get_optional_int(params, "b", 255));
    if (!on) {
        r = 0;
        g = 0;
        b = 0;
    }
    (void)set_range(gpio, static_cast<uint16_t>(offset),
                    static_cast<uint16_t>(length), static_cast<uint8_t>(r),
                    static_cast<uint8_t>(g), static_cast<uint8_t>(b));
    return 0;
}

} // namespace cogitor::garland
