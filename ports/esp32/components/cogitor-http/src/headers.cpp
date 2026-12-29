#include "cogitor/http/headers.hpp"

#include <cstring>

#include "cogitor/http/detail/http_internal.hpp"

namespace cogitor::http {

namespace {

bool is_ows(char c) noexcept
{
    return c == ' ' || c == '\t';
}

std::string_view trim_ows(std::string_view value) noexcept
{
    size_t begin = 0;
    while (begin < value.size() && is_ows(value[begin])) {
        ++begin;
    }
    size_t end = value.size();
    while (end > begin && is_ows(value[end - 1])) {
        --end;
    }
    return value.substr(begin, end - begin);
}

bool validate_pair(std::string_view name, std::string_view value,
                   std::string_view& trimmed) noexcept
{
    if (!detail::is_token(name)) {
        return false;
    }
    trimmed = trim_ows(value);
    return detail::is_field_value(trimmed);
}

char ascii_lower_byte(unsigned char c) noexcept
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A'))
                                  : static_cast<char>(c);
}

} // namespace

void Headers::clear() noexcept
{
    data_len_ = 0;
    count_ = 0;
    for (Slot& slot : slots_) {
        slot = Slot{};
    }
}

bool Headers::matches(const Slot& slot, std::string_view name) const noexcept
{
    if (slot.name_len != name.size()) {
        return false;
    }
    for (size_t i = 0; i < name.size(); ++i) {
        const unsigned char stored = static_cast<unsigned char>(data_[slot.offset + i]);
        const unsigned char wanted = static_cast<unsigned char>(name[i]);
        if (ascii_lower_byte(stored) != ascii_lower_byte(wanted)) {
            return false;
        }
    }
    return true;
}

Status Headers::add(std::string_view name, std::string_view value) noexcept
{
    std::string_view trimmed;
    if (!validate_pair(name, value, trimmed)) {
        return Status::InvalidArg;
    }
    if (count_ >= max_headers) {
        return Status::Full;
    }
    if (name.size() + trimmed.size() > max_bytes - data_len_) {
        return Status::Full;
    }
    Slot& slot = slots_[count_];
    slot.offset = data_len_;
    slot.name_len = static_cast<uint16_t>(name.size());
    slot.value_len = static_cast<uint16_t>(trimmed.size());
    if (!name.empty()) {
        std::memcpy(data_ + data_len_, name.data(), name.size());
    }
    data_len_ = static_cast<uint16_t>(data_len_ + name.size());
    if (!trimmed.empty()) {
        std::memcpy(data_ + data_len_, trimmed.data(), trimmed.size());
    }
    data_len_ = static_cast<uint16_t>(data_len_ + trimmed.size());
    ++count_;
    return Status::Ok;
}

void Headers::erase_slot(size_t index) noexcept
{
    const Slot removed = slots_[index];
    const size_t block_len = static_cast<size_t>(removed.name_len) + removed.value_len;
    const size_t block_off = removed.offset;
    if (block_off + block_len < data_len_) {
        std::memmove(data_ + block_off, data_ + block_off + block_len,
                     data_len_ - block_off - block_len);
    }
    data_len_ = static_cast<uint16_t>(data_len_ - block_len);
    for (size_t i = 0; i < count_; ++i) {
        if (i != index && slots_[i].offset > block_off) {
            slots_[i].offset = static_cast<uint16_t>(slots_[i].offset - block_len);
        }
    }
    for (size_t i = index; i + 1u < count_; ++i) {
        slots_[i] = slots_[i + 1u];
    }
    --count_;
    slots_[count_] = Slot{};
}

size_t Headers::remove(std::string_view name) noexcept
{
    size_t removed = 0;
    size_t i = 0;
    while (i < count_) {
        if (matches(slots_[i], name)) {
            erase_slot(i);
            ++removed;
        } else {
            ++i;
        }
    }
    return removed;
}

Status Headers::set(std::string_view name, std::string_view value) noexcept
{
    std::string_view trimmed;
    if (!validate_pair(name, value, trimmed)) {
        return Status::InvalidArg;
    }
    if (name.size() + trimmed.size() > max_bytes) {
        return Status::Full;
    }
    remove(name);
    return add(name, trimmed);
}

bool Headers::get(std::string_view name, std::string_view& value) const noexcept
{
    for (size_t i = 0; i < count_; ++i) {
        if (matches(slots_[i], name)) {
            const Slot& slot = slots_[i];
            value = std::string_view(data_ + slot.offset + slot.name_len, slot.value_len);
            return true;
        }
    }
    value = {};
    return false;
}

bool Headers::has(std::string_view name) const noexcept
{
    return count(name) != 0;
}

size_t Headers::count(std::string_view name) const noexcept
{
    size_t matches_count = 0;
    for (size_t i = 0; i < count_; ++i) {
        if (matches(slots_[i], name)) {
            ++matches_count;
        }
    }
    return matches_count;
}

Header Headers::at(size_t index) const noexcept
{
    if (index >= count_) {
        return Header{};
    }
    const Slot& slot = slots_[index];
    return Header{
        std::string_view(data_ + slot.offset, slot.name_len),
        std::string_view(data_ + slot.offset + slot.name_len, slot.value_len),
    };
}

} // namespace cogitor::http
