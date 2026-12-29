#pragma once

#include <cstdint>

namespace cogitor::display {

inline constexpr int kFontWidth = 8;
inline constexpr int kFontHeight = 8;
inline constexpr int kFontFirst = 32;
inline constexpr int kFontLast = 127;

/// Returns 8 rows for ASCII character `ch`; unknown characters map to space.
const uint8_t* glyph8x8(uint8_t ch) noexcept;

} // namespace cogitor::display
