#include "cogitor/hal/mem.hpp"

#include <cstdlib>
#include <cstring>

#include "cogitor/hal/mem_arena.hpp"
#include "cogitor/hal/stm32.hpp"

namespace {

cogitor::hal::MemArena g_psram_arena;

} // namespace

namespace cogitor::hal::stm32 {

bool psram_register_region(void* base, size_t bytes) noexcept
{
    if (g_psram_arena.initialised()) {
        return false;
    }
    return g_psram_arena.init(base, bytes);
}

void psram_unregister_region() noexcept
{
    g_psram_arena.deinit();
}

} // namespace cogitor::hal::stm32

namespace cogitor::hal {

bool has_psram() noexcept
{
    return g_psram_arena.initialised();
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
    return g_psram_arena.capacity();
}

size_t psram_free_bytes() noexcept
{
    return g_psram_arena.free_bytes();
}

void* malloc_place(size_t bytes, MemPlace place) noexcept
{
    if (bytes == 0) {
        return nullptr;
    }
    if (place == MemPlace::Psram) {
        return g_psram_arena.alloc(bytes);
    }
    if (place == MemPlace::PreferPsram && prefer_psram()) {
        if (void* p = g_psram_arena.alloc(bytes)) {
            return p;
        }
    }
    return std::malloc(bytes);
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
    if (ptr == nullptr) {
        return;
    }
    if (g_psram_arena.free(ptr)) {
        return;
    }
    std::free(ptr);
}

} // namespace cogitor::hal
