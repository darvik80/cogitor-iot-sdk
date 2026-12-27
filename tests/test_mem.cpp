#include <cstdint>
#include <cstring>
#include <utility>

#include "cogitor/hal/host.hpp"
#include "cogitor/hal/mem.hpp"
#include "cogitor/hal/mem_arena.hpp"
#include "harness.hpp"

namespace tests {

namespace {

using namespace cogitor::hal;
using namespace cogitor::hal::host;

void arena_tests()
{
    constexpr size_t kAlign = MemArena::alignment;
    constexpr size_t kHdr = MemArena::header_size();
    constexpr size_t kSize = 4096;
    alignas(kAlign) static uint8_t buf[kSize];
    MemArena arena;

    // Fresh and invalid states.
    CHECK(!arena.initialised());
    CHECK_EQ_INT(arena.capacity(), 0u);
    CHECK(arena.alloc(16) == nullptr);
    CHECK(!arena.owns(buf));
    CHECK(!arena.free(buf));

    CHECK(!arena.init(nullptr, kSize));
    CHECK(!arena.init(buf, 0));
    CHECK(!arena.init(buf, kHdr + kAlign - 1));
    CHECK(!arena.initialised());
    CHECK(arena.alloc(1) == nullptr);

    // Aligned region.
    CHECK(arena.init(buf, kSize));
    CHECK(arena.initialised());
    CHECK_EQ_INT(arena.capacity(), kSize - kHdr);
    CHECK_EQ_INT(arena.used_bytes(), 0u);
    CHECK_EQ_INT(arena.free_bytes(), kSize - kHdr);
    CHECK_EQ_INT(arena.largest_free_bytes(), kSize - kHdr);
    CHECK(arena.alloc(0) == nullptr);
    CHECK(arena.alloc(SIZE_MAX) == nullptr);
    CHECK(arena.alloc(SIZE_MAX - kAlign) == nullptr);

    // owns() is a plain region range check.
    CHECK(arena.owns(buf));
    CHECK(arena.owns(buf + kSize - 1));
    CHECK(!arena.owns(buf + kSize));
    CHECK(!arena.owns(reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(buf) - 1)));
    CHECK(!arena.owns(nullptr));
    CHECK(!arena.free(nullptr));

    // Small allocation splits the single block; free coalesces back.
    void* p = arena.alloc(1);
    CHECK(p != nullptr);
    CHECK_EQ_INT(reinterpret_cast<uintptr_t>(p) % kAlign, 0u);
    CHECK(arena.owns(p));
    CHECK_EQ_INT(arena.used_bytes(), MemArena::align_up(1));
    CHECK_EQ_INT(arena.free_bytes(), arena.capacity() - MemArena::align_up(1) - kHdr);
    CHECK_EQ_INT(arena.used_bytes() + arena.free_bytes() + kHdr, arena.capacity());
    CHECK(arena.free(p));
    CHECK(!arena.free(p)); // double free
    CHECK_EQ_INT(arena.used_bytes(), 0u);
    CHECK_EQ_INT(arena.free_bytes(), arena.capacity());
    CHECK_EQ_INT(arena.largest_free_bytes(), arena.capacity());

    // Foreign pointers are rejected.
    int local = 0;
    CHECK(!arena.free(&local));
    CHECK(!arena.owns(&local));

    // Whole capacity in one call: fits exactly, no split header loss.
    p = arena.alloc(arena.capacity());
    CHECK(p != nullptr);
    CHECK_EQ_INT(reinterpret_cast<uintptr_t>(p) % kAlign, 0u);
    CHECK_EQ_INT(arena.used_bytes(), arena.capacity());
    CHECK_EQ_INT(arena.free_bytes(), 0u);
    CHECK_EQ_INT(arena.largest_free_bytes(), 0u);
    CHECK(arena.alloc(1) == nullptr);
    CHECK(arena.free(p));
    CHECK_EQ_INT(arena.free_bytes(), arena.capacity());

    // Largest request whose remainder cannot hold a split header: the whole
    // block stays committed and nothing is reported free.
    p = arena.alloc(arena.capacity() - kAlign);
    CHECK(p != nullptr);
    CHECK_EQ_INT(arena.used_bytes(), arena.capacity());
    CHECK_EQ_INT(arena.free_bytes(), 0u);
    CHECK(arena.alloc(1) == nullptr);
    CHECK(arena.free(p));
    CHECK_EQ_INT(arena.free_bytes(), arena.capacity());

    // Split into three, free the middle, then coalesce with the head.
    void* a = arena.alloc(64);
    void* b = arena.alloc(64);
    void* c = arena.alloc(128);
    CHECK(a != nullptr && b != nullptr && c != nullptr);
    CHECK(a != b && b != c && a != c);
    CHECK(reinterpret_cast<uintptr_t>(a) < reinterpret_cast<uintptr_t>(b));
    CHECK(reinterpret_cast<uintptr_t>(b) < reinterpret_cast<uintptr_t>(c));
    CHECK_EQ_INT(reinterpret_cast<uintptr_t>(a) % kAlign, 0u);
    CHECK_EQ_INT(reinterpret_cast<uintptr_t>(b) % kAlign, 0u);
    CHECK_EQ_INT(reinterpret_cast<uintptr_t>(c) % kAlign, 0u);
    CHECK_EQ_INT(arena.used_bytes(), 64u + 64u + 128u);
    const size_t free_before = arena.free_bytes();
    CHECK(arena.free(b));
    CHECK(!arena.free(b));
    CHECK_EQ_INT(arena.used_bytes(), 64u + 128u);
    CHECK_EQ_INT(arena.free_bytes(), free_before + 64u);
    CHECK(arena.free(a));
    CHECK_EQ_INT(arena.used_bytes(), 128u);
    // a and b merged: their two headers collapse into one. The merged block is
    // small, so the untouched tail block stays the largest free block.
    CHECK_EQ_INT(arena.free_bytes(), arena.capacity() - 128u - 2u * kHdr);
    CHECK_EQ_INT(arena.largest_free_bytes(), kSize - 4u * kHdr - 256u);
    CHECK(arena.largest_free_bytes() < arena.free_bytes());
    CHECK(arena.free(c));
    CHECK_EQ_INT(arena.used_bytes(), 0u);
    CHECK_EQ_INT(arena.free_bytes(), arena.capacity());
    CHECK_EQ_INT(arena.largest_free_bytes(), arena.capacity());

    // Tail free merges with the untouched tail block, then head free merges all.
    a = arena.alloc(32);
    b = arena.alloc(32);
    CHECK(a != nullptr && b != nullptr);
    CHECK(arena.free(b));
    CHECK_EQ_INT(arena.free_bytes(), arena.capacity() - 32u - kHdr);
    CHECK_EQ_INT(arena.largest_free_bytes(), arena.free_bytes());
    CHECK(arena.free(a));
    CHECK_EQ_INT(arena.free_bytes(), arena.capacity());

    // Exhaustion: allocate until the region cannot serve another block.
    void* blocks[128] = {};
    size_t count = 0;
    while (count < 128) {
        void* q = arena.alloc(48);
        if (q == nullptr) {
            break;
        }
        CHECK_EQ_INT(reinterpret_cast<uintptr_t>(q) % kAlign, 0u);
        blocks[count++] = q;
    }
    CHECK(count > 0 && count < 128);
    CHECK(arena.alloc(48) == nullptr);
    CHECK(arena.used_bytes() + arena.free_bytes() <= arena.capacity());
    for (size_t i = 0; i < count; ++i) {
        CHECK(arena.free(blocks[i]));
    }
    CHECK_EQ_INT(arena.used_bytes(), 0u);
    CHECK_EQ_INT(arena.free_bytes(), arena.capacity());
    CHECK_EQ_INT(arena.largest_free_bytes(), arena.capacity());

    // Unaligned base: the first payload is still aligned to the arena alignment.
    CHECK(arena.init(buf + 1, kSize - 1));
    CHECK_EQ_INT(arena.capacity(), kSize - kAlign - kHdr);
    p = arena.alloc(24);
    CHECK(p != nullptr);
    CHECK_EQ_INT(reinterpret_cast<uintptr_t>(p) % kAlign, 0u);
    CHECK(arena.owns(p));
    CHECK(!arena.owns(buf));
    CHECK(arena.free(p));
    CHECK_EQ_INT(arena.free_bytes(), arena.capacity());

    // deinit resets everything and is idempotent.
    arena.deinit();
    CHECK(!arena.initialised());
    CHECK_EQ_INT(arena.capacity(), 0u);
    CHECK_EQ_INT(arena.free_bytes(), 0u);
    CHECK(arena.alloc(16) == nullptr);
    CHECK(!arena.owns(p));
    arena.deinit();
}

struct Counted {
    static int live;
    int value;
    explicit Counted(int v) noexcept : value(v) { ++live; }
    ~Counted() { --live; }
};
int Counted::live = 0;

void host_psram_tests()
{
    constexpr size_t kAlign = MemArena::alignment;
    fake_psram_disable();
    fake_psram_prefer_reset();

    // No PSRAM: Psram placement fails, PreferPsram and Internal use the C heap.
    CHECK(!has_psram());
    CHECK(!prefer_psram());
    CHECK_EQ_INT(psram_total_bytes(), 0u);
    CHECK_EQ_INT(psram_free_bytes(), 0u);
    CHECK(malloc_place(64, MemPlace::Psram) == nullptr);
    CHECK(calloc_place(4, 4, MemPlace::Psram) == nullptr);
    void* p = malloc_place(64, MemPlace::PreferPsram);
    CHECK(p != nullptr);
    free_place(p);
    p = malloc_place(64, MemPlace::Internal);
    CHECK(p != nullptr);
    free_place(p);
    free_place(nullptr);
    CHECK(malloc_place(0, MemPlace::Internal) == nullptr);
    CHECK(malloc_place(0, MemPlace::Psram) == nullptr);
    CHECK(malloc_place(0, MemPlace::PreferPsram) == nullptr);
    fake_psram_prefer(true);
    CHECK(!prefer_psram()); // override cannot conjure missing hardware
    fake_psram_prefer_reset();
    // cap_without_psram clamps only when there is no external RAM.
    CHECK_EQ_INT(cap_without_psram(4096, 1536), 1536u);
    CHECK_EQ_INT(cap_without_psram(512, 1536), 512u);
    CHECK_EQ_INT(cap_without_psram(1536, 1536), 1536u);
    CHECK_EQ_INT(cap_without_psram(0, 1536), 0u);

    // Enable the fake PSRAM region.
    CHECK(!fake_psram_enable(0));
    CHECK(!fake_psram_enable(MemArena::header_size()));
    CHECK(!has_psram());
    constexpr size_t kRegion = 8192;
    CHECK(fake_psram_enable(kRegion));
    CHECK(!fake_psram_enable(kRegion)); // exactly one region
    CHECK(has_psram());
    const size_t total = psram_total_bytes();
    CHECK(total > 0 && total <= kRegion - MemArena::header_size());
    CHECK_EQ_INT(psram_free_bytes(), total);
    CHECK_EQ_INT(cap_without_psram(4096, 1536), 4096u);

    // Default opt-in follows the compile-time COGITOR_PREFER_PSRAM value.
#if COGITOR_PREFER_PSRAM
    CHECK(prefer_psram());
#else
    CHECK(!prefer_psram());
#endif

    // Forced opt-in on: PreferPsram consumes the fake region.
    fake_psram_prefer(true);
    CHECK(prefer_psram());
    p = malloc_place(64, MemPlace::PreferPsram);
    CHECK(p != nullptr);
    CHECK_EQ_INT(reinterpret_cast<uintptr_t>(p) % kAlign, 0u);
    CHECK(psram_free_bytes() < total);
    free_place(p);
    CHECK_EQ_INT(psram_free_bytes(), total);

    // Internal never touches the region, even with opt-in on.
    p = malloc_place(64, MemPlace::Internal);
    CHECK(p != nullptr);
    CHECK_EQ_INT(psram_free_bytes(), total);
    free_place(p);

    // PreferPsram with opt-in off goes internal; Psram ignores the opt-in.
    fake_psram_prefer(false);
    CHECK(!prefer_psram());
    p = malloc_place(64, MemPlace::PreferPsram);
    CHECK(p != nullptr);
    CHECK_EQ_INT(psram_free_bytes(), total);
    free_place(p);
    p = malloc_place(64, MemPlace::Psram);
    CHECK(p != nullptr);
    CHECK(psram_free_bytes() < total);
    // Freeing dispatches by region ownership even after the opt-in flips.
    free_place(p);
    CHECK_EQ_INT(psram_free_bytes(), total);

    // Reset returns to the compile-time opt-in.
    fake_psram_prefer(true);
    CHECK(prefer_psram());
    fake_psram_prefer_reset();
#if COGITOR_PREFER_PSRAM
    CHECK(prefer_psram());
#else
    CHECK(!prefer_psram());
#endif

    // Exhaustion: Psram fails, PreferPsram falls back to internal RAM.
    fake_psram_prefer(true);
    CHECK(malloc_place(total + 1, MemPlace::Psram) == nullptr);
    p = malloc_place(total, MemPlace::Psram);
    CHECK(p != nullptr);
    CHECK_EQ_INT(psram_free_bytes(), 0u);
    CHECK(malloc_place(1, MemPlace::Psram) == nullptr);
    void* q = malloc_place(128, MemPlace::PreferPsram);
    CHECK(q != nullptr);
    CHECK_EQ_INT(psram_free_bytes(), 0u);
    free_place(q);
    free_place(p);
    CHECK_EQ_INT(psram_free_bytes(), total);
    fake_psram_prefer_reset();

    // calloc_place zeroes the memory, including reused region bytes.
    p = calloc_place(16, 8, MemPlace::Psram);
    CHECK(p != nullptr);
    bool all_zero = true;
    for (size_t i = 0; i < 128; ++i) {
        all_zero = all_zero && static_cast<uint8_t*>(p)[i] == 0;
    }
    CHECK(all_zero);
    std::memset(p, 0xA5, 128);
    free_place(p);
    q = calloc_place(128, 1, MemPlace::Psram);
    CHECK(q != nullptr);
    all_zero = true;
    for (size_t i = 0; i < 128; ++i) {
        all_zero = all_zero && static_cast<uint8_t*>(q)[i] == 0;
    }
    CHECK(all_zero);
    free_place(q);
    CHECK(calloc_place(0, 8, MemPlace::Psram) == nullptr);
    CHECK(calloc_place(8, 0, MemPlace::Internal) == nullptr);
    CHECK(calloc_place(SIZE_MAX, 2, MemPlace::Internal) == nullptr);
    CHECK(calloc_place(SIZE_MAX / 2 + 1, 2, MemPlace::Psram) == nullptr);
    CHECK(calloc_place(SIZE_MAX / 2 + 1, 2, MemPlace::PreferPsram) == nullptr);

    // MemBuf: move-only RAII buffer.
    {
        MemBuf empty;
        CHECK(!empty);
        CHECK(empty.get() == nullptr);
        CHECK_EQ_INT(empty.size(), 0u);
        MemBuf zero = MemBuf::alloc(0, MemPlace::Psram);
        CHECK(!zero);
        CHECK_EQ_INT(zero.size(), 0u);
        MemBuf huge = MemBuf::alloc(total + 1, MemPlace::Psram);
        CHECK(!huge);

        MemBuf buf = MemBuf::alloc(256, MemPlace::Psram);
        CHECK(static_cast<bool>(buf));
        CHECK_EQ_INT(buf.size(), 256u);
        CHECK(buf.get() != nullptr);
        CHECK(psram_free_bytes() < total);
        uint8_t* raw = buf.as<uint8_t>();
        raw[0] = 0x5A;
        raw[255] = 0xA5;

        MemBuf moved(std::move(buf));
        CHECK(!buf);
        CHECK_EQ_INT(buf.size(), 0u);
        CHECK(static_cast<bool>(moved));
        CHECK_EQ_INT(moved.size(), 256u);
        CHECK_EQ_INT(moved.as<uint8_t>()[0], 0x5A);
        CHECK_EQ_INT(moved.as<uint8_t>()[255], 0xA5);

        MemBuf target = MemBuf::alloc(512, MemPlace::Internal);
        CHECK(static_cast<bool>(target));
        target = std::move(moved);
        CHECK(!moved);
        CHECK_EQ_INT(target.size(), 256u);
        CHECK_EQ_INT(target.as<uint8_t>()[0], 0x5A);
        target.reset();
        CHECK(!target);
        CHECK_EQ_INT(target.size(), 0u);
        CHECK_EQ_INT(psram_free_bytes(), total);
        target.reset();
        CHECK_EQ_INT(psram_free_bytes(), total);
    }
    CHECK_EQ_INT(psram_free_bytes(), total);

    // construct_place / destroy_place in PSRAM and internal RAM.
    CHECK_EQ_INT(Counted::live, 0);
    fake_psram_prefer(true);
    Counted* cp = construct_place<Counted>(MemPlace::Psram, 7);
    CHECK(cp != nullptr);
    CHECK_EQ_INT(cp->value, 7);
    CHECK_EQ_INT(Counted::live, 1);
    CHECK(psram_free_bytes() < total);
    destroy_place(cp);
    CHECK_EQ_INT(Counted::live, 0);
    CHECK_EQ_INT(psram_free_bytes(), total);
    destroy_place<Counted>(nullptr);

    Counted* ci = construct_place<Counted>(MemPlace::Internal, 9);
    CHECK(ci != nullptr);
    CHECK_EQ_INT(ci->value, 9);
    CHECK_EQ_INT(psram_free_bytes(), total);
    destroy_place(ci);
    CHECK_EQ_INT(Counted::live, 0);
    fake_psram_prefer_reset();

    // Disable the fake region: everything is back to "no PSRAM".
    fake_psram_disable();
    CHECK(!has_psram());
    CHECK(!prefer_psram());
    CHECK_EQ_INT(psram_total_bytes(), 0u);
    CHECK_EQ_INT(psram_free_bytes(), 0u);
    CHECK(malloc_place(16, MemPlace::Psram) == nullptr);
    CHECK_EQ_INT(cap_without_psram(4096, 1536), 1536u);
    fake_psram_disable();
    fake_psram_prefer_reset();
}

} // namespace

void mem()
{
    arena_tests();
    host_psram_tests();
}

} // namespace tests
