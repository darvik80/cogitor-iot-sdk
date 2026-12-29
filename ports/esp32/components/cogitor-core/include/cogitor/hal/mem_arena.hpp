#pragma once

#include <cstddef>
#include <cstdint>

namespace cogitor::hal {

/// First-fit allocator over one contiguous external-RAM region.
///
/// STM32 SDRAM and memory-mapped QSPI are usable only after the application
/// initializes the controller, so the region is registered at runtime instead of
/// coming from the linker. Allocation headers live inline with the blocks and the
/// allocator keeps no dynamic state. Not thread-safe: callers serialize access.
class MemArena final {
public:
    static constexpr size_t alignment = alignof(std::max_align_t);

    static constexpr size_t align_up(size_t bytes) noexcept
    {
        return (bytes + alignment - 1u) & ~(alignment - 1u);
    }

    static constexpr size_t header_size() noexcept
    {
        return align_up(sizeof(Block));
    }

    bool init(void* base, size_t bytes) noexcept
    {
        deinit();
        if (base == nullptr || bytes < kHeader + alignment) {
            return false;
        }
        const auto start = reinterpret_cast<uintptr_t>(base);
        const auto aligned = (start + alignment - 1u) & ~static_cast<uintptr_t>(alignment - 1u);
        const size_t skip = static_cast<size_t>(aligned - start);
        if (bytes - skip < kHeader + alignment) {
            return false;
        }
        const size_t usable = bytes - skip;
        const size_t region = usable - (usable % alignment);
        base_ = reinterpret_cast<void*>(aligned);
        capacity_ = region - kHeader;
        auto* first = reinterpret_cast<Block*>(base_);
        first->total = region;
        first->next = nullptr;
        first->used = false;
        head_ = first;
        region_bytes_ = region;
        initialised_ = true;
        return true;
    }

    void deinit() noexcept
    {
        base_ = nullptr;
        head_ = nullptr;
        capacity_ = 0;
        region_bytes_ = 0;
        initialised_ = false;
    }

    bool initialised() const noexcept { return initialised_; }

    /// Usable bytes of a fresh region (region minus the first block header).
    size_t capacity() const noexcept { return capacity_; }

    /// Committed payload bytes of used blocks (rounded up to alignment).
    size_t used_bytes() const noexcept
    {
        size_t total = 0;
        for (const Block* b = head_; b != nullptr; b = b->next) {
            if (b->used) {
                total += b->total - kHeader;
            }
        }
        return total;
    }

    /// Sum of free block payloads. used_bytes() + free_bytes() <= capacity();
    /// the difference is the headers of split blocks.
    size_t free_bytes() const noexcept
    {
        size_t total = 0;
        for (const Block* b = head_; b != nullptr; b = b->next) {
            if (!b->used) {
                total += b->total - kHeader;
            }
        }
        return total;
    }

    size_t largest_free_bytes() const noexcept
    {
        size_t best = 0;
        for (const Block* b = head_; b != nullptr; b = b->next) {
            if (!b->used && b->total - kHeader > best) {
                best = b->total - kHeader;
            }
        }
        return best;
    }

    void* alloc(size_t bytes) noexcept
    {
        if (!initialised_ || bytes == 0 || bytes > SIZE_MAX - alignment - kHeader) {
            return nullptr;
        }
        const size_t need = align_up(bytes);
        for (Block* b = head_; b != nullptr; b = b->next) {
            if (b->used || b->total < kHeader + need) {
                continue;
            }
            const size_t remainder = b->total - kHeader - need;
            if (remainder >= kHeader + alignment) {
                auto* rest = reinterpret_cast<Block*>(reinterpret_cast<char*>(b) + kHeader + need);
                rest->total = remainder;
                rest->next = b->next;
                rest->used = false;
                b->total = kHeader + need;
                b->next = rest;
            }
            b->used = true;
            return reinterpret_cast<char*>(b) + kHeader;
        }
        return nullptr;
    }

    /// Frees a pointer returned by alloc(); resets the block (and its neighbours
    /// when they are free too) and coalesces. Returns false for foreign pointers
    /// and double frees.
    bool free(void* ptr) noexcept
    {
        if (!owns(ptr)) {
            return false;
        }
        Block* prev = nullptr;
        for (Block* b = head_; b != nullptr; prev = b, b = b->next) {
            if (reinterpret_cast<char*>(b) + kHeader != ptr) {
                continue;
            }
            if (!b->used) {
                return false;
            }
            b->used = false;
            if (b->next != nullptr && !b->next->used) {
                b->total += b->next->total;
                b->next = b->next->next;
            }
            if (prev != nullptr && !prev->used) {
                prev->total += b->total;
                prev->next = b->next;
            }
            return true;
        }
        return false;
    }

    /// True when ptr lies inside the registered region.
    bool owns(const void* ptr) const noexcept
    {
        if (!initialised_ || ptr == nullptr) {
            return false;
        }
        const auto p = reinterpret_cast<uintptr_t>(ptr);
        const auto lo = reinterpret_cast<uintptr_t>(base_);
        return p >= lo && p < lo + region_bytes_;
    }

private:
    struct Block {
        size_t total = 0; // whole block in bytes, header included
        Block* next = nullptr;
        bool used = false;
    };
    static_assert(alignment >= alignof(Block), "block header must fit the alignment");
    static constexpr size_t kHeader = (sizeof(Block) + alignment - 1u) & ~(alignment - 1u);

    void* base_ = nullptr;
    Block* head_ = nullptr;
    size_t capacity_ = 0;
    size_t region_bytes_ = 0;
    bool initialised_ = false;
};

} // namespace cogitor::hal
