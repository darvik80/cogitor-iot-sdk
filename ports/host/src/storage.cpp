#include "cogitor/hal/host.hpp"

#include <cstring>

namespace cogitor::hal::host {

Result<size_t> MemoryStorage::get(std::string_view key, std::span<uint8_t> dst)
{
    const auto it = entries_.find(std::string(key));
    if (it == entries_.end()) {
        return Status::NotFound;
    }
    const auto& value = it->second;
    if (value.size() > dst.size()) {
        return Status::NoMem;
    }
    if (!value.empty()) {
        std::memcpy(dst.data(), value.data(), value.size());
    }
    return value.size();
}

Status MemoryStorage::set(std::string_view key, std::span<const uint8_t> value)
{
    std::vector<uint8_t> copy(value.begin(), value.end());
    entries_[std::string(key)] = std::move(copy);
    return Status::Ok;
}

Status MemoryStorage::erase(std::string_view key)
{
    if (entries_.erase(std::string(key)) == 0) {
        return Status::NotFound;
    }
    return Status::Ok;
}

Status MemoryStorage::commit()
{
    return Status::Ok;
}

} // namespace cogitor::hal::host
