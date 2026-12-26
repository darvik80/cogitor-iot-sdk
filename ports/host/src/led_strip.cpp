#include "cogitor/hal/host.hpp"

#include <algorithm>

namespace cogitor::hal::host {

FakeLedStrip::Entry* FakeLedStrip::find(int gpio) noexcept
{
    for (auto& entry : entries_) {
        if (entry.gpio == gpio) {
            return &entry;
        }
    }
    return nullptr;
}

const FakeLedStrip::Entry* FakeLedStrip::find(int gpio) const noexcept
{
    for (const auto& entry : entries_) {
        if (entry.gpio == gpio) {
            return &entry;
        }
    }
    return nullptr;
}

Status FakeLedStrip::attach(int gpio, uint16_t count)
{
    ++attach_calls_;
    if (gpio < 0 || count == 0) {
        return Status::InvalidArg;
    }
    if (attach_error_ != Status::Ok) {
        return attach_error_;
    }
    Entry* existing = find(gpio);
    if (existing != nullptr) {
        existing->count = count;
        existing->frame.assign(count, LedPixel{});
        existing->shows = 0;
        return Status::Ok;
    }
    Entry entry;
    entry.gpio = gpio;
    entry.count = count;
    entry.frame.assign(count, LedPixel{});
    entries_.push_back(std::move(entry));
    return Status::Ok;
}

void FakeLedStrip::detach(int gpio) noexcept
{
    ++detach_calls_;
    auto it = std::find_if(entries_.begin(), entries_.end(),
                           [gpio](const Entry& e) { return e.gpio == gpio; });
    if (it != entries_.end()) {
        entries_.erase(it);
    }
}

void FakeLedStrip::detach_all() noexcept
{
    ++detach_calls_;
    entries_.clear();
}

bool FakeLedStrip::attached(int gpio) const noexcept
{
    return find(gpio) != nullptr;
}

Status FakeLedStrip::show(int gpio, std::span<const LedPixel> pixels)
{
    ++show_calls_;
    Entry* entry = find(gpio);
    if (entry == nullptr) {
        return Status::NotFound;
    }
    if (pixels.size() != entry->count) {
        return Status::InvalidArg;
    }
    if (show_error_ != Status::Ok) {
        return show_error_;
    }
    entry->frame.assign(pixels.begin(), pixels.end());
    ++entry->shows;
    return Status::Ok;
}

uint32_t FakeLedStrip::shows_for(int gpio) const noexcept
{
    const Entry* entry = find(gpio);
    return entry != nullptr ? entry->shows : 0u;
}

const std::vector<LedPixel>* FakeLedStrip::frame(int gpio) const noexcept
{
    const Entry* entry = find(gpio);
    return entry != nullptr ? &entry->frame : nullptr;
}

void FakeLedStrip::reset()
{
    entries_.clear();
    show_error_ = Status::Ok;
    attach_error_ = Status::Ok;
    attach_calls_ = 0;
    detach_calls_ = 0;
    show_calls_ = 0;
}

} // namespace cogitor::hal::host
