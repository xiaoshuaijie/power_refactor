#pragma once

#include <cstdint>

#include "font_data.hpp"

namespace MeterSplash
{

inline constexpr uint32_t DURATION_MS = 1200u;
inline constexpr unsigned WIDTH = 240u;
inline constexpr unsigned HEIGHT = 135u;

namespace detail
{

inline constexpr uint16_t COLOR_BG = 0x00A2u;        // #071517 deep teal
inline constexpr uint16_t COLOR_MASK = 0x0061u;      // unrevealed dark teal
inline constexpr uint16_t COLOR_PULSE = 0x77F7u;     // #77ffbb neon mint
inline constexpr uint16_t COLOR_TITLE = 0xEFFFu;     // #ebfff9 ice white
inline constexpr uint16_t COLOR_SUBTITLE = 0x45B3u;  // muted mint
inline constexpr uint16_t COLOR_BAR_BG = 0x1A28u;    // progress bar track
inline constexpr uint16_t COLOR_BAR_FG = 0x77F7u;    // progress bar fill

struct Point
{
  int32_t x;
  int32_t y;
};

inline constexpr Point PULSE_POINTS[7] = {
    {76, 44}, {103, 44}, {112, 22}, {123, 58}, {132, 34}, {138, 44}, {164, 44},
};

// Squared distance from point (px, py) to segment (a, b), scaled to avoid floats.
inline constexpr bool IsNearSegment(int32_t px, int32_t py, Point a, Point b,
                                    int32_t radius_sq)
{
  const int32_t dx = b.x - a.x;
  const int32_t dy = b.y - a.y;
  const int32_t apx = px - a.x;
  const int32_t apy = py - a.y;
  const int32_t len_sq = dx * dx + dy * dy;
  if (len_sq == 0)
  {
    return (apx * apx + apy * apy) <= radius_sq;
  }
  const int32_t dot = apx * dx + apy * dy;
  if (dot <= 0)
  {
    return (apx * apx + apy * apy) <= radius_sq;
  }
  if (dot >= len_sq)
  {
    const int32_t bpx = px - b.x;
    const int32_t bpy = py - b.y;
    return (bpx * bpx + bpy * bpy) <= radius_sq;
  }
  // Cross product distance^2 = cross^2 / len_sq <= radius_sq.
  const int64_t cross = static_cast<int64_t>(apx) * static_cast<int64_t>(dy) -
                        static_cast<int64_t>(apy) * static_cast<int64_t>(dx);
  return (cross * cross) <=
         static_cast<int64_t>(radius_sq) * static_cast<int64_t>(len_sq);
}

inline constexpr bool IsPulsePixel(unsigned x, unsigned y)
{
  if (x < 72u || x > 168u || y < 18u || y > 62u)
  {
    return false;
  }
  const int32_t px = static_cast<int32_t>(x);
  const int32_t py = static_cast<int32_t>(y);
  for (unsigned i = 0u; i < 6u; ++i)
  {
    if (IsNearSegment(px, py, PULSE_POINTS[i], PULSE_POINTS[i + 1u], 2))
    {
      return true;
    }
  }
  return false;
}

inline constexpr bool SampleSmallText(unsigned x, unsigned y, unsigned origin_x,
                                      unsigned origin_y, unsigned scale, const char* text,
                                      unsigned len)
{
  const unsigned glyph_h = 7u * scale;
  if (y < origin_y || y >= origin_y + glyph_h || x < origin_x)
  {
    return false;
  }
  const unsigned rel_x = x - origin_x;
  const unsigned cell_w = 6u * scale;
  const unsigned char_idx = rel_x / cell_w;
  if (char_idx >= len)
  {
    return false;
  }
  const unsigned in_x = (rel_x % cell_w) / scale;
  if (in_x >= 5u)
  {
    return false;
  }
  const unsigned in_y = (y - origin_y) / scale;
  const uint8_t* glyph = power_meter::ui::font::GetSmallGlyph(text[char_idx]);
  return ((glyph[in_y] >> (4u - in_x)) & 1u) != 0u;
}

inline constexpr uint16_t RenderLogoPixel(unsigned x, unsigned y)
{
  if (IsPulsePixel(x, y))
  {
    return COLOR_PULSE;
  }
  // Centered "POWER SAMPLE" (12 chars * 12 px = 144 px, x = 48..191, y = 70..83)
  if (SampleSmallText(x, y, 48u, 70u, 2u, "POWER SAMPLE", 12u))
  {
    return COLOR_TITLE;
  }
  // Centered "DIGITAL POWER METER" (19 chars * 6 px = 114 px, x = 63..176, y = 92..98)
  if (SampleSmallText(x, y, 63u, 92u, 1u, "DIGITAL POWER METER", 19u))
  {
    return COLOR_SUBTITLE;
  }
  return COLOR_BG;
}

}  // namespace detail

/**
 * @brief 渲染一行 RGB565 开机动画像素，高字节在前（与 web-flash 导出格式完全兼容）。
 *        Render one big-endian RGB565 boot splash scanline (drop-in compatible
 *        with headers exported by web-flash/src/splash.js).
 *
 * @param ms 启动后经过的毫秒数 / Elapsed milliseconds since splash start.
 * @param y 行号 0..134，越界时不写入 / Row 0..134; out-of-range is a no-op.
 * @param out 调用方提供的 480 字节行缓冲 / Caller-owned 480-byte scanline buffer.
 */
inline constexpr void RenderRow(uint32_t ms, unsigned y, uint8_t (&out)[480])
{
  if (y >= HEIGHT)
  {
    return;
  }
  if (ms > DURATION_MS)
  {
    ms = DURATION_MS;
  }
  for (unsigned x = 0u; x < WIDTH; ++x)
  {
    uint16_t p = (x * 3u <= ms) ? detail::RenderLogoPixel(x, y) : detail::COLOR_MASK;
    if (y >= 120u && y < 122u && x >= 30u && x < 210u)
    {
      p = ((x - 30u) * DURATION_MS < ms * 180u) ? detail::COLOR_BAR_FG
                                                : detail::COLOR_BAR_BG;
    }
    out[2u * x] = static_cast<uint8_t>(p >> 8);
    out[2u * x + 1u] = static_cast<uint8_t>(p & 0xFFu);
  }
}

}  // namespace MeterSplash
