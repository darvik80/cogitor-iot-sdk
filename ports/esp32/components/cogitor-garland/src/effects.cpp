#include "cogitor/garland/effects.hpp"

#include <cmath>
#include <cstring>

namespace cogitor::garland {

namespace {

constexpr const char* kEffects[] = {
    "off",     "white",  "warm",   "red",     "green",   "blue",    "blink",
    "strobe",  "breathe", "chase", "comet",   "scanner", "fill",    "theater",
    "sparkle", "fire",   "rainbow", "police", "christmas"};

int clamp255(float v) noexcept
{
    if (v < 0.f) {
        return 0;
    }
    if (v > 255.f) {
        return 255;
    }
    return static_cast<int>(v + 0.5f);
}

void hsv_rgb(float h, float s, float v, uint8_t& r, uint8_t& g, uint8_t& b) noexcept
{
    h = std::fmod(h, 360.f);
    if (h < 0.f) {
        h += 360.f;
    }
    const float c = v * s;
    const float x = c * (1.f - std::fabs(std::fmod(h / 60.f, 2.f) - 1.f));
    const float m = v - c;
    float rf = 0.f;
    float gf = 0.f;
    float bf = 0.f;
    if (h < 60.f) {
        rf = c;
        gf = x;
    } else if (h < 120.f) {
        rf = x;
        gf = c;
    } else if (h < 180.f) {
        gf = c;
        bf = x;
    } else if (h < 240.f) {
        gf = x;
        bf = c;
    } else if (h < 300.f) {
        rf = x;
        bf = c;
    } else {
        rf = c;
        bf = x;
    }
    r = static_cast<uint8_t>(clamp255((rf + m) * 255.f));
    g = static_cast<uint8_t>(clamp255((gf + m) * 255.f));
    b = static_cast<uint8_t>(clamp255((bf + m) * 255.f));
}

bool push(Cmd* out, int& n, int cap, Cmd c) noexcept
{
    if (n >= cap) {
        return false;
    }
    out[n++] = c;
    return true;
}

bool is(std::string_view effect, std::string_view name) noexcept
{
    return effect == name;
}

} // namespace

const char* normalize_effect(std::string_view effect) noexcept
{
    if (effect.empty()) {
        return "off";
    }
    for (const char* candidate : kEffects) {
        if (effect == candidate) {
            return candidate;
        }
    }
    return "off";
}

bool effect_needs_tick(std::string_view effect) noexcept
{
    const std::string_view name(normalize_effect(effect));
    return !(is(name, "off") || is(name, "white") || is(name, "warm") ||
             is(name, "red") || is(name, "green") || is(name, "blue"));
}

int paint_frame(const Strip* strips, int strip_count, std::string_view effect,
                int frame, Cmd* out, int cap) noexcept
{
    const std::string_view name(normalize_effect(effect));
    int n = 0;
    if (strips == nullptr || out == nullptr || cap < 1) {
        return 0;
    }
    for (int si = 0; si < strip_count; ++si) {
        const int gpio = strips[si].gpio;
        const int len = strips[si].length;
        if (len < 1) {
            continue;
        }
        if (is(name, "off")) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
        } else if (is(name, "white")) {
            push(out, n, cap, {gpio, 0, len, 255, 255, 255, true});
        } else if (is(name, "warm")) {
            push(out, n, cap, {gpio, 0, len, 255, 170, 60, true});
        } else if (is(name, "red")) {
            push(out, n, cap, {gpio, 0, len, 255, 0, 0, true});
        } else if (is(name, "green")) {
            push(out, n, cap, {gpio, 0, len, 0, 220, 0, true});
        } else if (is(name, "blue")) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 255, true});
        } else if (is(name, "blink")) {
            const bool on = ((frame / 4) % 2) == 0;
            push(out, n, cap, {gpio, 0, len, 255, 80, 20, on});
        } else if (is(name, "strobe")) {
            push(out, n, cap,
                 {gpio, 0, len, 255, 255, 255, (frame % 2) == 0});
        } else if (is(name, "breathe")) {
            const float v = (std::sin(static_cast<float>(frame) * 0.18f) + 1.f) / 2.f;
            uint8_t r = 0;
            uint8_t g = 0;
            uint8_t b = 0;
            hsv_rgb(30.f, 0.9f, 0.15f + 0.85f * v, r, g, b);
            push(out, n, cap, {gpio, 0, len, r, g, b, true});
        } else if (is(name, "chase")) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
            push(out, n, cap, {gpio, frame % len, 1, 0, 220, 255, true});
        } else if (is(name, "comet")) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
            const int head = frame % len;
            const float bri[] = {1.f, 0.45f, 0.18f};
            for (int k = 0; k < 3; ++k) {
                const int off = (head - k + len) % len;
                uint8_t r = 0;
                uint8_t g = 0;
                uint8_t b = 0;
                hsv_rgb(200.f, 0.85f, bri[k], r, g, b);
                push(out, n, cap, {gpio, off, 1, r, g, b, true});
            }
        } else if (is(name, "scanner")) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
            int cycle = len * 2 - 2;
            if (cycle < 1) {
                cycle = 1;
            }
            int p = frame % cycle;
            if (p >= len) {
                p = cycle - p;
            }
            push(out, n, cap, {gpio, p, 1, 255, 30, 30, true});
        } else if (is(name, "fill")) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
            const int l = frame % (len + 1);
            if (l > 0) {
                uint8_t r = 0;
                uint8_t g = 0;
                uint8_t b = 0;
                hsv_rgb(static_cast<float>((frame * 3) % 360), 0.9f, 1.f, r, g, b);
                push(out, n, cap, {gpio, 0, l, r, g, b, true});
            }
        } else if (is(name, "theater")) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
            for (int i = frame % 3; i < len; i += 3) {
                push(out, n, cap, {gpio, i, 1, 255, 200, 40, true});
            }
        } else if (is(name, "sparkle")) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
            const int a = (frame * 3) % len;
            const int b = (frame * 7 + 4) % len;
            push(out, n, cap, {gpio, a, 1, 255, 255, 255, true});
            if (b != a) {
                push(out, n, cap, {gpio, b, 1, 180, 220, 255, true});
            }
        } else if (is(name, "fire")) {
            const float v =
                0.45f + 0.55f * std::fabs(std::sin(static_cast<float>(frame) * 0.7f +
                                                   static_cast<float>(gpio)));
            uint8_t r = 0;
            uint8_t g = 0;
            uint8_t b = 0;
            hsv_rgb(18.f + static_cast<float>(frame % 8), 1.f, v, r, g, b);
            push(out, n, cap, {gpio, 0, len, r, g, b, true});
        } else if (is(name, "rainbow")) {
            uint8_t r = 0;
            uint8_t g = 0;
            uint8_t b = 0;
            hsv_rgb(static_cast<float>((frame * 8) % 360), 1.f, 1.f, r, g, b);
            push(out, n, cap, {gpio, 0, len, r, g, b, true});
        } else if (is(name, "police")) {
            if ((frame % 2) == 0) {
                push(out, n, cap, {gpio, 0, len, 255, 0, 0, true});
            } else {
                push(out, n, cap, {gpio, 0, len, 0, 0, 255, true});
            }
        } else if (is(name, "christmas")) {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
            for (int i = 0; i < len; ++i) {
                if (((i + frame) % 2) == 0) {
                    push(out, n, cap, {gpio, i, 1, 220, 0, 0, true});
                } else {
                    push(out, n, cap, {gpio, i, 1, 0, 180, 40, true});
                }
            }
        } else {
            push(out, n, cap, {gpio, 0, len, 0, 0, 0, false});
        }
    }
    return n;
}

} // namespace cogitor::garland
