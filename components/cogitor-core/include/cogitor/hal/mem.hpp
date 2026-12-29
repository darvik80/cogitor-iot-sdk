#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <utility>

#include "cogitor/core/config.hpp"

/// Placement attribute for large static objects that should live in external RAM.
/// ESP32: expands to EXT_RAM_BSS_ATTR (.ext_ram.bss) when CONFIG_COGITOR_PSRAM_BSS
/// and CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY are on; STM32: places the object
/// in the ".psram" section when COGITOR_STM32_PSRAM_BSS is on (the application maps
/// and zeroes that section after it initializes the memory controller). Otherwise
/// the attribute is empty. Applies to whole variables/instances, not members.
#if defined(ESP_PLATFORM) && defined(CONFIG_COGITOR_PSRAM_BSS) &&                            \
    CONFIG_COGITOR_PSRAM_BSS && defined(CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY) &&      \
    CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY
#include "esp_attr.h"
#define COGITOR_PSRAM_BSS EXT_RAM_BSS_ATTR
#elif defined(COGITOR_STM32_PSRAM_BSS) && COGITOR_STM32_PSRAM_BSS
#define COGITOR_PSRAM_BSS __attribute__((section(".psram")))
#else
#define COGITOR_PSRAM_BSS
#endif

namespace cogitor::hal {

/// Where an allocation should live. External RAM is used only when it exists:
/// on ESP32 when SPIRAM is initialized at boot, on STM32 after the application
/// registers an external-RAM region with hal::stm32::psram_register_region().
enum class MemPlace : uint8_t {
    /// External RAM when prefer_psram() is true (opt-in config AND PSRAM present),
    /// otherwise internal RAM; also falls back to internal RAM if the external
    /// region is exhausted.
    PreferPsram = 0,
    /// Always internal RAM.
    Internal = 1,
    /// External RAM only; nullptr when unavailable or exhausted.
    Psram = 2,
};

bool has_psram() noexcept;
bool prefer_psram() noexcept;
size_t psram_total_bytes() noexcept;
size_t psram_free_bytes() noexcept;

void* malloc_place(size_t bytes, MemPlace place) noexcept;
/// Zero-filled malloc_place; returns nullptr on size overflow.
void* calloc_place(size_t count, size_t size, MemPlace place) noexcept;
/// Releases memory from any MemPlace; nullptr is ignored.
void free_place(void* ptr) noexcept;

/// Clamps bytes to no_psram_cap on devices without external RAM (for example the
/// max payload accepted from the network), so such devices fail early instead of
/// running out of internal RAM.
inline size_t cap_without_psram(size_t bytes, size_t no_psram_cap) noexcept
{
    if (has_psram() || bytes <= no_psram_cap) {
        return bytes;
    }
    return no_psram_cap;
}

/// RAII buffer placed according to MemPlace. Move-only.
class MemBuf final {
public:
    MemBuf() noexcept = default;
    ~MemBuf() { reset(); }

    MemBuf(const MemBuf&) = delete;
    MemBuf& operator=(const MemBuf&) = delete;

    MemBuf(MemBuf&& other) noexcept : ptr_(other.ptr_), size_(other.size_)
    {
        other.ptr_ = nullptr;
        other.size_ = 0;
    }
    MemBuf& operator=(MemBuf&& other) noexcept
    {
        if (this != &other) {
            reset();
            ptr_ = other.ptr_;
            size_ = other.size_;
            other.ptr_ = nullptr;
            other.size_ = 0;
        }
        return *this;
    }

    static MemBuf alloc(size_t bytes, MemPlace place = MemPlace::PreferPsram) noexcept
    {
        MemBuf out;
        if (bytes != 0) {
            out.ptr_ = malloc_place(bytes, place);
            if (out.ptr_ != nullptr) {
                out.size_ = bytes;
            }
        }
        return out;
    }

    void reset() noexcept
    {
        if (ptr_ != nullptr) {
            free_place(ptr_);
        }
        ptr_ = nullptr;
        size_ = 0;
    }

    void* get() const noexcept { return ptr_; }
    size_t size() const noexcept { return size_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

    template <class T>
    T* as() const noexcept
    {
        return static_cast<T*>(ptr_);
    }

private:
    void* ptr_ = nullptr;
    size_t size_ = 0;
};

/// Constructs T in memory from malloc_place(); pair with destroy_place().
template <class T, class... Args>
T* construct_place(MemPlace place, Args&&... args) noexcept
{
    static_assert(alignof(T) <= alignof(std::max_align_t),
                  "construct_place needs default heap alignment");
    void* mem = malloc_place(sizeof(T), place);
    if (mem == nullptr) {
        return nullptr;
    }
    return new (mem) T(std::forward<Args>(args)...);
}

template <class T>
void destroy_place(T* obj) noexcept
{
    if (obj == nullptr) {
        return;
    }
    obj->~T();
    free_place(obj);
}

} // namespace cogitor::hal
