#include "cogitor/hal/mem.hpp"

#include <cstring>

#include "esp_heap_caps.h"

namespace cogitor::hal {

bool has_psram() noexcept
{
    return heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0;
}

bool prefer_psram() noexcept
{
#if COGITOR_PREFER_PSRAM
    return has_psram();
#else
    return false;
#endif
}

size_t psram_total_bytes() noexcept
{
    return heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
}

size_t psram_free_bytes() noexcept
{
    return heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
}

void* malloc_place(size_t bytes, MemPlace place) noexcept
{
    if (bytes == 0) {
        return nullptr;
    }
    if (place == MemPlace::Psram) {
        return heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (place == MemPlace::PreferPsram && prefer_psram()) {
        if (void* p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) {
            return p;
        }
    }
    return heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

void* calloc_place(size_t count, size_t size, MemPlace place) noexcept
{
    if (count != 0 && size > SIZE_MAX / count) {
        return nullptr;
    }
    const size_t bytes = count * size;
    void* p = malloc_place(bytes, place);
    if (p != nullptr) {
        std::memset(p, 0, bytes);
    }
    return p;
}

void free_place(void* ptr) noexcept
{
    if (ptr != nullptr) {
        heap_caps_free(ptr);
    }
}

} // namespace cogitor::hal
