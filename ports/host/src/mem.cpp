#include "cogitor/hal/mem.hpp"

#include <cstdlib>
#include <cstring>

#include "cogitor/hal/host.hpp"
#include "cogitor/hal/mem_arena.hpp"

namespace {

cogitor::hal::MemArena g_psram_arena;
void* g_psram_backing = nullptr;
int g_prefer_override = 0; // 0 = compile-time config, 1 = forced on, -1 = forced off

} // namespace

namespace cogitor::hal {

bool has_psram() noexcept
{
    return g_psram_arena.initialised();
}

bool prefer_psram() noexcept
{
    if (!has_psram()) {
        return false;
    }
#if COGITOR_PREFER_PSRAM
    return g_prefer_override != -1;
#else
    return g_prefer_override == 1;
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

namespace cogitor::hal::host {

bool fake_psram_enable(size_t bytes) noexcept
{
    if (g_psram_arena.initialised() || bytes == 0) {
        return false;
    }
    void* mem = std::malloc(bytes);
    if (mem == nullptr) {
        return false;
    }
    if (!g_psram_arena.init(mem, bytes)) {
        std::free(mem);
        return false;
    }
    g_psram_backing = mem;
    return true;
}

void fake_psram_disable() noexcept
{
    g_psram_arena.deinit();
    std::free(g_psram_backing);
    g_psram_backing = nullptr;
}

void fake_psram_prefer(bool prefer) noexcept
{
    g_prefer_override = prefer ? 1 : -1;
}

void fake_psram_prefer_reset() noexcept
{
    g_prefer_override = 0;
}

} // namespace cogitor::hal::host
