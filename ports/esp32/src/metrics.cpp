#include "cogitor/hal/esp32.hpp"

#include "esp_heap_caps.h"

namespace cogitor::hal::esp32 {

bool HeapMetrics::write(cogitor::JsonWriter& out) noexcept
{
    constexpr uint32_t kInternal8 = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    return out.key("freeHeap") && out.u64(heap_caps_get_free_size(MALLOC_CAP_8BIT)) &&
           out.key("minFreeHeap") &&
           out.u64(heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT)) &&
           out.key("largestFreeBlock") &&
           out.u64(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)) &&
           out.key("freeDram") && out.u64(heap_caps_get_free_size(kInternal8)) &&
           out.key("minFreeDram") && out.u64(heap_caps_get_minimum_free_size(kInternal8)) &&
           out.key("largestFreeDramBlock") &&
           out.u64(heap_caps_get_largest_free_block(kInternal8)) &&
           out.key("totalDram") && out.u64(heap_caps_get_total_size(kInternal8)) &&
           out.key("freePsram") && out.u64(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)) &&
           out.key("minFreePsram") &&
           out.u64(heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
}

} // namespace cogitor::hal::esp32
