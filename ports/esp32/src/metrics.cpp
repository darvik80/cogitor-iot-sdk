#include "cogitor/hal/esp32.hpp"

#include "esp_heap_caps.h"
#include "esp_system.h"

namespace cogitor::hal::esp32 {

bool HeapMetrics::write(cogitor::JsonWriter& out) noexcept
{
    return out.key("freeHeap") && out.u64(esp_get_free_heap_size()) &&
           out.key("minFreeHeap") && out.u64(esp_get_minimum_free_heap_size()) &&
           out.key("largestFreeBlock") &&
           out.u64(heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT)) &&
           out.key("freePsram") && out.u64(heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

} // namespace cogitor::hal::esp32
