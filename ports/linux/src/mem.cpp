#include "cogitor/hal/mem.hpp"

#include <cstdlib>

namespace cogitor::hal {

bool has_psram() noexcept
{
    return false;
}

bool prefer_psram() noexcept
{
    return false;
}

size_t psram_total_bytes() noexcept
{
    return 0;
}

size_t psram_free_bytes() noexcept
{
    return 0;
}

void* malloc_place(size_t bytes, MemPlace place) noexcept
{
    if (bytes == 0 || place == MemPlace::Psram) {
        return nullptr;
    }
    return std::malloc(bytes);
}

void* calloc_place(size_t count, size_t size, MemPlace place) noexcept
{
    if (count != 0 && size > SIZE_MAX / count) {
        return nullptr;
    }
    if (count == 0 || size == 0 || place == MemPlace::Psram) {
        return nullptr;
    }
    return std::calloc(count, size);
}

void free_place(void* ptr) noexcept
{
    std::free(ptr);
}

} // namespace cogitor::hal
