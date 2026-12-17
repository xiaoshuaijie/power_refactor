#include "strip_canvas.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace power_meter::ui
{

namespace
{

constexpr int32_t ClampI32(int32_t v, int32_t lo, int32_t hi)
{
  return (v < lo) ? lo : ((v > hi) ? hi : v);
}

int32_t MapValueToY(float value, float y_min, float y_max, int32_t top, int32_t height)
{
  if (height <= 1)
  {
    return top;
  }
  const float span = y_max - y_min;
  if (!(span > 0.0f) || !std::isfinite(value))
  {
    return top + height - 1;
  }
  float norm = (value - y_min) / span;
  if (norm < 0.0f)
  {
    norm = 0.0f;
  }
  else if (norm > 1.0f)
  {
    norm = 1.0f;
  }
  const int32_t offset =
      static_cast<int32_t>(std::lround(norm * static_cast<float>(height - 1)));
  return top + (height - 1) - ClampI32(offset, 0, height - 1);
}

}  // namespace

void StripCanvas::SetViewport(uint16_t width, uint16_t height)
{
  if (width == 0u)
  {
    width_ = 1u;
  }
  else if (width > SCREEN_WIDTH)
  {
    width_ = SCREEN_WIDTH;
  }
  else
  {
    width_ = width;
  }
  screen_h_ = (height == 0u) ? 1u : height;
}

void StripCanvas::BeginStrip(int16_t y_origin, uint16_t height, uint16_t clear_color)
{
  strip_y_ = y_origin;
  strip_h_ = (height > STRIP_HEIGHT) ? STRIP_HEIGHT : height;
  Clear(clear_color);
}

void StripCanvas::Clear(uint16_t color)
{
  const size_t total_pixels = static_cast<size_t>(width_) * static_cast<size_t>(strip_h_);
  if (total_pixels == 0u)
  {
    return;
  }
  const uint8_t hi = static_cast<uint8_t>(color >> 8);
  const uint8_t lo = static_cast<uint8_t>(color & 0xFFu);
  if (hi == lo)
  {
    std::memset(buffer_, hi, total_pixels * 2u);
    return;
  }
  uint8_t* dst = buffer_;
  for (size_t i = 0u; i < total_pixels; ++i)
  {
    dst[0] = hi;
    dst[1] = lo;
    dst += 2u;
  }
}

void StripCanvas::PutPixelUnchecked(int32_t x, int32_t local_y, uint8_t hi, uint8_t lo)
{
  const size_t idx = (static_cast<size_t>(local_y) * static_cast<size_t>(width_) +
                      static_cast<size_t>(x)) *
                     2u;
  buffer_[idx] = hi;
  buffer_[idx + 1u] = lo;
}

void StripCanvas::FillSpanUnchecked(int32_t x_start, int32_t x_end, int32_t local_y,
                                    uint8_t hi, uint8_t lo)
{
  const size_t row_offset =
      static_cast<size_t>(local_y) * static_cast<size_t>(width_) * 2u;
  uint8_t* dst = buffer_ + row_offset + static_cast<size_t>(x_start) * 2u;
  const size_t count = static_cast<size_t>(x_end - x_start);
  if (hi == lo)
  {
    std::memset(dst, hi, count * 2u);
    return;
  }
  for (size_t i = 0u; i < count; ++i)
  {
    dst[0] = hi;
    dst[1] = lo;
    dst += 2u;
  }
}

bool StripCanvas::IsInStrip(int16_t x, int16_t y) const
{
  const int32_t xi = static_cast<int32_t>(x);
  const int32_t yi = static_cast<int32_t>(y);
  const int32_t sy = static_cast<int32_t>(strip_y_);
  return xi >= 0 && xi < static_cast<int32_t>(width_) && yi >= sy &&
         yi < sy + static_cast<int32_t>(strip_h_);
}

uint16_t StripCanvas::ReadPixel(int16_t x, int16_t y) const
{
  if (!IsInStrip(x, y))
  {
    return 0u;
  }
  const size_t local_y =
      static_cast<size_t>(static_cast<int32_t>(y) - static_cast<int32_t>(strip_y_));
  const size_t idx =
      (local_y * static_cast<size_t>(width_) + static_cast<size_t>(x)) * 2u;
  return static_cast<uint16_t>((static_cast<uint16_t>(buffer_[idx]) << 8) |
                               static_cast<uint16_t>(buffer_[idx + 1u]));
}

void StripCanvas::DrawPixel(int16_t x, int16_t y, uint16_t color)
{
  const int32_t xi = static_cast<int32_t>(x);
  const int32_t yi = static_cast<int32_t>(y);
  const int32_t sy = static_cast<int32_t>(strip_y_);
  if (xi < 0 || xi >= static_cast<int32_t>(width_) || yi < sy ||
      yi >= sy + static_cast<int32_t>(strip_h_))
  {
    return;
  }
  PutPixelUnchecked(xi, yi - sy, static_cast<uint8_t>(color >> 8),
                    static_cast<uint8_t>(color & 0xFFu));
}

void StripCanvas::DrawHLine(int16_t x, int16_t y, int16_t len, uint16_t color)
{
  if (len <= 0)
  {
    return;
  }
  const int32_t yi = static_cast<int32_t>(y);
  const int32_t sy = static_cast<int32_t>(strip_y_);
  if (yi < sy || yi >= sy + static_cast<int32_t>(strip_h_))
  {
    return;
  }
  const int32_t x0 = std::max<int32_t>(0, static_cast<int32_t>(x));
  const int32_t x1 = std::min<int32_t>(
      static_cast<int32_t>(width_), static_cast<int32_t>(x) + static_cast<int32_t>(len));
  if (x0 >= x1)
  {
    return;
  }
  FillSpanUnchecked(x0, x1, yi - sy, static_cast<uint8_t>(color >> 8),
                    static_cast<uint8_t>(color & 0xFFu));
}

void StripCanvas::DrawVLine(int16_t x, int16_t y, int16_t len, uint16_t color)
{
  if (len <= 0)
  {
    return;
  }
  const int32_t xi = static_cast<int32_t>(x);
  if (xi < 0 || xi >= static_cast<int32_t>(width_))
  {
    return;
  }
  const int32_t sy = static_cast<int32_t>(strip_y_);
  const int32_t y0 = std::max<int32_t>(sy, static_cast<int32_t>(y));
  const int32_t y1 =
      std::min<int32_t>(sy + static_cast<int32_t>(strip_h_),
                        static_cast<int32_t>(y) + static_cast<int32_t>(len));
  if (y0 >= y1)
  {
    return;
  }
  const uint8_t hi = static_cast<uint8_t>(color >> 8);
  const uint8_t lo = static_cast<uint8_t>(color & 0xFFu);
  for (int32_t cy = y0; cy < y1; ++cy)
  {
    PutPixelUnchecked(xi, cy - sy, hi, lo);
  }
}

void StripCanvas::DrawLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t color)
{
  const int32_t sy = static_cast<int32_t>(strip_y_);
  const int32_t sy_end = sy + static_cast<int32_t>(strip_h_);
  const int32_t min_y = std::min<int32_t>(y0, y1);
  const int32_t max_y = std::max<int32_t>(y0, y1);
  if (max_y < sy || min_y >= sy_end)
  {
    return;
  }
  const int32_t min_x = std::min<int32_t>(x0, x1);
  const int32_t max_x = std::max<int32_t>(x0, x1);
  if (max_x < 0 || min_x >= static_cast<int32_t>(width_))
  {
    return;
  }

  if (y0 == y1)
  {
    const int32_t span = max_x - min_x + 1;
    const int32_t cx0 = std::max<int32_t>(0, min_x);
    const int32_t cx1 = std::min<int32_t>(static_cast<int32_t>(width_), min_x + span);
    if (cx0 < cx1)
    {
      FillSpanUnchecked(cx0, cx1, static_cast<int32_t>(y0) - sy,
                        static_cast<uint8_t>(color >> 8),
                        static_cast<uint8_t>(color & 0xFFu));
    }
    return;
  }
  if (x0 == x1)
  {
    const int32_t cy0 = std::max<int32_t>(sy, min_y);
    const int32_t cy1 = std::min<int32_t>(sy_end, max_y + 1);
    const uint8_t hi = static_cast<uint8_t>(color >> 8);
    const uint8_t lo = static_cast<uint8_t>(color & 0xFFu);
    for (int32_t cy = cy0; cy < cy1; ++cy)
    {
      PutPixelUnchecked(static_cast<int32_t>(x0), cy - sy, hi, lo);
    }
    return;
  }

  int32_t cx = static_cast<int32_t>(x0);
  int32_t cy = static_cast<int32_t>(y0);
  const int32_t ex = static_cast<int32_t>(x1);
  const int32_t ey = static_cast<int32_t>(y1);
  const int32_t dx = (ex > cx) ? (ex - cx) : (cx - ex);
  const int32_t dy = (ey > cy) ? (ey - cy) : (cy - ey);
  const int32_t sx = (cx < ex) ? 1 : -1;
  const int32_t step_y = (cy < ey) ? 1 : -1;
  int32_t err = dx - dy;

  const uint8_t hi = static_cast<uint8_t>(color >> 8);
  const uint8_t lo = static_cast<uint8_t>(color & 0xFFu);
  const int32_t w_i32 = static_cast<int32_t>(width_);

  while (true)
  {
    if (cx >= 0 && cx < w_i32 && cy >= sy && cy < sy_end)
    {
      PutPixelUnchecked(cx, cy - sy, hi, lo);
    }
    if (cx == ex && cy == ey)
    {
      break;
    }
    const int32_t e2 = err * 2;
    if (e2 > -dy)
    {
      err -= dy;
      cx += sx;
    }
    if (e2 < dx)
    {
      err += dx;
      cy += step_y;
    }
  }
}

void StripCanvas::FillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color)
{
  if (w <= 0 || h <= 0)
  {
    return;
  }
  const int32_t sy = static_cast<int32_t>(strip_y_);
  const int32_t x0 = std::max<int32_t>(0, static_cast<int32_t>(x));
  const int32_t x1 = std::min<int32_t>(static_cast<int32_t>(width_),
                                       static_cast<int32_t>(x) + static_cast<int32_t>(w));
  const int32_t y0 = std::max<int32_t>(sy, static_cast<int32_t>(y));
  const int32_t y1 = std::min<int32_t>(sy + static_cast<int32_t>(strip_h_),
                                       static_cast<int32_t>(y) + static_cast<int32_t>(h));
  if (x0 >= x1 || y0 >= y1)
  {
    return;
  }
  const uint8_t hi = static_cast<uint8_t>(color >> 8);
  const uint8_t lo = static_cast<uint8_t>(color & 0xFFu);
  for (int32_t cy = y0; cy < y1; ++cy)
  {
    FillSpanUnchecked(x0, x1, cy - sy, hi, lo);
  }
}

void StripCanvas::DrawRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color,
                           uint8_t thickness)
{
  if (w <= 0 || h <= 0 || thickness == 0u)
  {
    return;
  }
  const int32_t t = std::min<int32_t>(
      static_cast<int32_t>(thickness),
      std::min<int32_t>(static_cast<int32_t>(w), static_cast<int32_t>(h)));
  const int16_t ti = static_cast<int16_t>(t);
  // Top and bottom bars
  FillRect(x, y, w, ti, color);
  FillRect(x, static_cast<int16_t>(y + h - ti), w, ti, color);
  // Left and right vertical bars between top and bottom
  const int32_t inner_h = static_cast<int32_t>(h) - 2 * t;
  if (inner_h > 0)
  {
    FillRect(x, static_cast<int16_t>(y + ti), ti, static_cast<int16_t>(inner_h), color);
    FillRect(static_cast<int16_t>(x + w - ti), static_cast<int16_t>(y + ti), ti,
             static_cast<int16_t>(inner_h), color);
  }
}

void StripCanvas::FillRoundRect(int16_t x, int16_t y, int16_t w, int16_t h,
                                int16_t radius, uint16_t color)
{
  if (w <= 0 || h <= 0)
  {
    return;
  }
  const int32_t max_r = std::min<int32_t>(w, h) / 2;
  const int32_t r = ClampI32(static_cast<int32_t>(radius), 0, max_r);
  if (r <= 0)
  {
    FillRect(x, y, w, h, color);
    return;
  }

  const int32_t sy = static_cast<int32_t>(strip_y_);
  const int32_t y0 = std::max<int32_t>(sy, static_cast<int32_t>(y));
  const int32_t y1 = std::min<int32_t>(sy + static_cast<int32_t>(strip_h_),
                                       static_cast<int32_t>(y) + static_cast<int32_t>(h));
  if (y0 >= y1)
  {
    return;
  }
  const uint8_t hi = static_cast<uint8_t>(color >> 8);
  const uint8_t lo = static_cast<uint8_t>(color & 0xFFu);
  const int32_t xi = static_cast<int32_t>(x);
  const int32_t yi = static_cast<int32_t>(y);
  const int32_t wi = static_cast<int32_t>(w);
  const int32_t hi_rect = static_cast<int32_t>(h);
  const int32_t w_screen = static_cast<int32_t>(width_);

  for (int32_t cy = y0; cy < y1; ++cy)
  {
    int32_t inset = 0;
    const int32_t dy_top = (yi + r) - cy;
    const int32_t dy_bot = cy - (yi + hi_rect - 1 - r);
    const int32_t dy = (dy_top > 0) ? dy_top : ((dy_bot > 0) ? dy_bot : 0);
    if (dy > 0)
    {
      // Integer circle inset: smallest dx >= 0 with (r - dx)^2 + dy^2 <= r^2
      int32_t dx = 0;
      while (dx < r && (r - dx) * (r - dx) + dy * dy > r * r)
      {
        ++dx;
      }
      inset = dx;
    }
    const int32_t rx0 = std::max<int32_t>(0, xi + inset);
    const int32_t rx1 = std::min<int32_t>(w_screen, xi + wi - inset);
    if (rx0 < rx1)
    {
      FillSpanUnchecked(rx0, rx1, cy - sy, hi, lo);
    }
  }
}

int16_t StripCanvas::MeasureTextWidth(const char* text, uint8_t scale, FontStyle style)
{
  if (text == nullptr || scale == 0u)
  {
    return 0;
  }
  const int32_t char_w = (style == FontStyle::MEDIUM_8X16)
                             ? static_cast<int32_t>(font::MEDIUM_WIDTH)
                             : static_cast<int32_t>(font::SMALL_WIDTH);
  int32_t len = 0;
  while (text[len] != '\0' && len < 128)
  {
    ++len;
  }
  const int32_t total = len * char_w * static_cast<int32_t>(scale);
  return static_cast<int16_t>(ClampI32(total, 0, 32767));
}

void StripCanvas::DrawText(int16_t x, int16_t y, const char* text, uint16_t fg,
                           uint8_t scale, FontStyle style)
{
  if (text == nullptr || scale == 0u)
  {
    return;
  }
  const int32_t s = static_cast<int32_t>(scale);
  const int32_t sy = static_cast<int32_t>(strip_y_);
  const int32_t sy_end = sy + static_cast<int32_t>(strip_h_);
  const int32_t glyph_h = (style == FontStyle::MEDIUM_8X16)
                              ? static_cast<int32_t>(font::MEDIUM_HEIGHT)
                              : static_cast<int32_t>(font::SMALL_GLYPH_H);
  const int32_t glyph_w = (style == FontStyle::MEDIUM_8X16)
                              ? static_cast<int32_t>(font::MEDIUM_WIDTH)
                              : static_cast<int32_t>(font::SMALL_GLYPH_W);
  const int32_t cell_w = (style == FontStyle::MEDIUM_8X16)
                             ? static_cast<int32_t>(font::MEDIUM_WIDTH)
                             : static_cast<int32_t>(font::SMALL_WIDTH);
  const uint8_t top_bit = (style == FontStyle::MEDIUM_8X16) ? 7u : 4u;

  const int32_t yi = static_cast<int32_t>(y);
  const int32_t scaled_h = glyph_h * s;
  if (yi + scaled_h <= sy || yi >= sy_end)
  {
    return;
  }

  const int32_t row_start = std::max<int32_t>(0, (sy - yi) / s);
  const int32_t row_end = std::min<int32_t>(glyph_h, (sy_end - yi + s - 1) / s);
  const uint8_t hi = static_cast<uint8_t>(fg >> 8);
  const uint8_t lo = static_cast<uint8_t>(fg & 0xFFu);
  const int32_t w_screen = static_cast<int32_t>(width_);

  int32_t cursor_x = static_cast<int32_t>(x);
  for (size_t idx = 0u; text[idx] != '\0'; ++idx)
  {
    if (cursor_x >= w_screen)
    {
      break;
    }
    const int32_t advance = cell_w * s;
    if (cursor_x + advance > 0)
    {
      const uint8_t* glyph = (style == FontStyle::MEDIUM_8X16)
                                 ? font::GetMediumGlyph(text[idx])
                                 : font::GetSmallGlyph(text[idx]);
      for (int32_t row = row_start; row < row_end; ++row)
      {
        const uint8_t bits = glyph[row];
        if (bits == 0u)
        {
          continue;
        }
        const int32_t py0 = std::max<int32_t>(sy, yi + row * s);
        const int32_t py1 = std::min<int32_t>(sy_end, yi + (row + 1) * s);
        if (py0 >= py1)
        {
          continue;
        }
        for (int32_t col = 0; col < glyph_w; ++col)
        {
          if (((bits >> (top_bit - static_cast<uint8_t>(col))) & 1u) != 0u)
          {
            const int32_t px0 = std::max<int32_t>(0, cursor_x + col * s);
            const int32_t px1 = std::min<int32_t>(w_screen, cursor_x + (col + 1) * s);
            if (px0 < px1)
            {
              for (int32_t py = py0; py < py1; ++py)
              {
                FillSpanUnchecked(px0, px1, py - sy, hi, lo);
              }
            }
          }
        }
      }
    }
    cursor_x += advance;
  }
}

void StripCanvas::DrawTextRight(int16_t right_x, int16_t y, const char* text, uint16_t fg,
                                uint8_t scale, FontStyle style)
{
  const int16_t tw = MeasureTextWidth(text, scale, style);
  DrawText(static_cast<int16_t>(right_x - tw), y, text, fg, scale, style);
}

int16_t StripCanvas::MeasureLargeNumberWidth(const char* text)
{
  if (text == nullptr)
  {
    return 0;
  }
  int32_t total = 0;
  for (size_t i = 0u; text[i] != '\0' && i < 64u; ++i)
  {
    const font::Glyph16x24* g = font::FindLargeGlyph(text[i]);
    if (g != nullptr)
    {
      total += static_cast<int32_t>(g->advance);
    }
    else
    {
      // Fallback width for unsupported chars rendered at 2x 6x8
      total += static_cast<int32_t>(font::SMALL_WIDTH) * 2;
    }
  }
  return static_cast<int16_t>(ClampI32(total, 0, 32767));
}

void StripCanvas::DrawLargeNumber(int16_t x, int16_t y, const char* text, uint16_t fg)
{
  if (text == nullptr)
  {
    return;
  }
  const int32_t sy = static_cast<int32_t>(strip_y_);
  const int32_t sy_end = sy + static_cast<int32_t>(strip_h_);
  const int32_t yi = static_cast<int32_t>(y);
  const int32_t gh = static_cast<int32_t>(font::LARGE_HEIGHT);
  if (yi + gh <= sy || yi >= sy_end)
  {
    return;
  }

  const int32_t row_start = std::max<int32_t>(0, sy - yi);
  const int32_t row_end = std::min<int32_t>(gh, sy_end - yi);
  const uint8_t hi = static_cast<uint8_t>(fg >> 8);
  const uint8_t lo = static_cast<uint8_t>(fg & 0xFFu);
  const int32_t w_screen = static_cast<int32_t>(width_);

  int32_t cursor_x = static_cast<int32_t>(x);
  for (size_t i = 0u; text[i] != '\0'; ++i)
  {
    if (cursor_x >= w_screen)
    {
      break;
    }
    const font::Glyph16x24* g = font::FindLargeGlyph(text[i]);
    if (g == nullptr)
    {
      char single[2] = {text[i], '\0'};
      DrawText(static_cast<int16_t>(cursor_x), static_cast<int16_t>(yi + 4), single, fg,
               2u, FontStyle::SMALL_6X8);
      cursor_x += static_cast<int32_t>(font::SMALL_WIDTH) * 2;
      continue;
    }
    const int32_t adv = static_cast<int32_t>(g->advance);
    if (cursor_x + static_cast<int32_t>(font::LARGE_WIDTH) > 0)
    {
      for (int32_t row = row_start; row < row_end; ++row)
      {
        const uint16_t bits = g->rows[row];
        if (bits == 0u)
        {
          continue;
        }
        const int32_t local_y = (yi + row) - sy;
        for (int32_t col = 0; col < static_cast<int32_t>(font::LARGE_WIDTH); ++col)
        {
          if (((bits >> (15 - col)) & 1u) != 0u)
          {
            const int32_t px = cursor_x + col;
            if (px >= 0 && px < w_screen)
            {
              PutPixelUnchecked(px, local_y, hi, lo);
            }
          }
        }
      }
    }
    cursor_x += adv;
  }
}

void StripCanvas::DrawLargeNumberRight(int16_t right_x, int16_t y, const char* text,
                                       uint16_t fg)
{
  const int16_t tw = MeasureLargeNumberWidth(text);
  DrawLargeNumber(static_cast<int16_t>(right_x - tw), y, text, fg);
}

void StripCanvas::DrawBadge(int16_t x, int16_t y, int16_t w, int16_t h, const char* label,
                            uint16_t bg_color, uint16_t fg_color, uint16_t border_color,
                            bool has_border)
{
  if (w <= 0 || h <= 0)
  {
    return;
  }
  const int16_t radius =
      static_cast<int16_t>(std::min<int32_t>(3, std::min<int32_t>(w, h) / 2));
  if (has_border && w > 2 && h > 2)
  {
    FillRoundRect(x, y, w, h, radius, border_color);
    FillRoundRect(static_cast<int16_t>(x + 1), static_cast<int16_t>(y + 1),
                  static_cast<int16_t>(w - 2), static_cast<int16_t>(h - 2),
                  static_cast<int16_t>(std::max<int32_t>(0, radius - 1)), bg_color);
  }
  else
  {
    FillRoundRect(x, y, w, h, radius, bg_color);
  }
  if (label == nullptr)
  {
    return;
  }
  const int16_t tw = MeasureTextWidth(label, 1u, FontStyle::SMALL_6X8);
  const int16_t tx = static_cast<int16_t>(x + (w - tw) / 2);
  const int16_t ty =
      static_cast<int16_t>(y + (h - static_cast<int16_t>(font::SMALL_GLYPH_H)) / 2);
  DrawText(tx, ty, label, fg_color, 1u, FontStyle::SMALL_6X8);
}

void StripCanvas::DrawIcon(int16_t x, int16_t y, font::IconId icon, uint16_t color)
{
  const uint16_t* rows = font::GetIcon(icon);
  if (rows == nullptr)
  {
    return;
  }
  const int32_t sy = static_cast<int32_t>(strip_y_);
  const int32_t sy_end = sy + static_cast<int32_t>(strip_h_);
  const int32_t yi = static_cast<int32_t>(y);
  const int32_t size = static_cast<int32_t>(font::ICON_SIZE);
  if (yi + size <= sy || yi >= sy_end)
  {
    return;
  }

  const int32_t row_start = std::max<int32_t>(0, sy - yi);
  const int32_t row_end = std::min<int32_t>(size, sy_end - yi);
  const uint8_t hi = static_cast<uint8_t>(color >> 8);
  const uint8_t lo = static_cast<uint8_t>(color & 0xFFu);
  const int32_t xi = static_cast<int32_t>(x);
  const int32_t w_screen = static_cast<int32_t>(width_);

  for (int32_t row = row_start; row < row_end; ++row)
  {
    const uint16_t bits = rows[row];
    if (bits == 0u)
    {
      continue;
    }
    const int32_t local_y = (yi + row) - sy;
    for (int32_t col = 0; col < size; ++col)
    {
      if (((bits >> (size - 1 - col)) & 1u) != 0u)
      {
        const int32_t px = xi + col;
        if (px >= 0 && px < w_screen)
        {
          PutPixelUnchecked(px, local_y, hi, lo);
        }
      }
    }
  }
}

void StripCanvas::DrawProgressBar(int16_t x, int16_t y, int16_t w, int16_t h, float ratio,
                                  uint16_t fg_color, uint16_t bg_color,
                                  uint16_t border_color)
{
  if (w <= 0 || h <= 0)
  {
    return;
  }
  FillRect(x, y, w, h, bg_color);
  DrawRect(x, y, w, h, border_color, 1u);
  if (w <= 2 || h <= 2 || !std::isfinite(ratio))
  {
    return;
  }
  float clamped = ratio;
  if (clamped < 0.0f)
  {
    clamped = 0.0f;
  }
  else if (clamped > 1.0f)
  {
    clamped = 1.0f;
  }
  const int16_t inner_w =
      static_cast<int16_t>(std::lround(clamped * static_cast<float>(w - 2)));
  if (inner_w > 0)
  {
    FillRect(static_cast<int16_t>(x + 1), static_cast<int16_t>(y + 1), inner_w,
             static_cast<int16_t>(h - 2), fg_color);
  }
}

void StripCanvas::DrawWaveformBand(int16_t x, int16_t y, int16_t w, int16_t h,
                                   const WaveformSample* samples, size_t count,
                                   float y_min, float y_max, uint16_t band_color,
                                   uint16_t peak_color, uint16_t grid_color,
                                   bool draw_grid)
{
  if (w <= 0 || h <= 0)
  {
    return;
  }
  const int32_t sy = static_cast<int32_t>(strip_y_);
  const int32_t sy_end = sy + static_cast<int32_t>(strip_h_);
  const int32_t top = static_cast<int32_t>(y);
  const int32_t bottom = top + static_cast<int32_t>(h);
  if (bottom <= sy || top >= sy_end)
  {
    return;
  }

  const int32_t left = static_cast<int32_t>(x);
  const int32_t right = left + static_cast<int32_t>(w);
  const int32_t w_screen = static_cast<int32_t>(width_);
  const int32_t clip_x0 = std::max<int32_t>(0, left);
  const int32_t clip_x1 = std::min<int32_t>(w_screen, right);
  if (clip_x0 >= clip_x1)
  {
    return;
  }

  if (draw_grid)
  {
    const uint8_t ghi = static_cast<uint8_t>(grid_color >> 8);
    const uint8_t glo = static_cast<uint8_t>(grid_color & 0xFFu);
    for (int32_t div = 1; div <= 3; ++div)
    {
      const int32_t gy = top + (static_cast<int32_t>(h) * div) / 4;
      if (gy >= sy && gy < sy_end)
      {
        for (int32_t gx = clip_x0; gx < clip_x1; gx += 4)
        {
          PutPixelUnchecked(gx, gy - sy, ghi, glo);
        }
      }
    }
    if (std::isfinite(y_min) && std::isfinite(y_max) && y_min < 0.0f && y_max > 0.0f)
    {
      const int32_t zero_y =
          MapValueToY(0.0f, y_min, y_max, top, static_cast<int32_t>(h));
      if (zero_y >= sy && zero_y < sy_end)
      {
        FillSpanUnchecked(clip_x0, clip_x1, zero_y - sy, ghi, glo);
      }
    }
  }

  if (samples == nullptr || count == 0u || !std::isfinite(y_min) ||
      !std::isfinite(y_max) || !(y_max > y_min))
  {
    return;
  }

  const uint8_t bhi = static_cast<uint8_t>(band_color >> 8);
  const uint8_t blo = static_cast<uint8_t>(band_color & 0xFFu);
  const uint8_t phi = static_cast<uint8_t>(peak_color >> 8);
  const uint8_t plo = static_cast<uint8_t>(peak_color & 0xFFu);

  const int32_t w_i32 = static_cast<int32_t>(w);
  const int32_t h_i32 = static_cast<int32_t>(h);
  bool has_prev = false;
  int32_t prev_top = 0;
  int32_t prev_bot = 0;

  for (int32_t col = 0; col < w_i32; ++col)
  {
    const size_t i0 = (static_cast<size_t>(col) * count) / static_cast<size_t>(w_i32);
    size_t i1 = (static_cast<size_t>(col + 1) * count) / static_cast<size_t>(w_i32);
    if (i1 <= i0)
    {
      i1 = i0 + 1u;
    }
    if (i1 > count)
    {
      i1 = count;
    }

    bool col_valid = false;
    float col_min = 0.0f;
    float col_max = 0.0f;
    for (size_t idx = i0; idx < i1; ++idx)
    {
      const WaveformSample& s = samples[idx];
      if (!s.valid || !std::isfinite(s.min_val) || !std::isfinite(s.max_val))
      {
        continue;
      }
      const float lo_v = std::min(s.min_val, s.max_val);
      const float hi_v = std::max(s.min_val, s.max_val);
      if (!col_valid)
      {
        col_min = lo_v;
        col_max = hi_v;
        col_valid = true;
      }
      else
      {
        if (lo_v < col_min)
        {
          col_min = lo_v;
        }
        if (hi_v > col_max)
        {
          col_max = hi_v;
        }
      }
    }

    if (!col_valid)
    {
      has_prev = false;
      continue;
    }

    const int32_t y_high = MapValueToY(col_max, y_min, y_max, top, h_i32);
    const int32_t y_low = MapValueToY(col_min, y_min, y_max, top, h_i32);
    int32_t span_top = std::min(y_high, y_low);
    int32_t span_bot = std::max(y_high, y_low);

    int32_t draw_top = span_top;
    int32_t draw_bot = span_bot;
    if (has_prev)
    {
      // Bridge disconnected vertical jump from previous column without inflating peaks
      if (prev_bot < draw_top)
      {
        draw_top = prev_bot;
      }
      else if (prev_top > draw_bot)
      {
        draw_bot = prev_top;
      }
    }

    const int32_t px = left + col;
    if (px >= clip_x0 && px < clip_x1)
    {
      const int32_t cy0 = std::max<int32_t>(sy, std::max<int32_t>(top, draw_top));
      const int32_t cy1 =
          std::min<int32_t>(sy_end, std::min<int32_t>(bottom, draw_bot + 1));
      for (int32_t cy = cy0; cy < cy1; ++cy)
      {
        PutPixelUnchecked(px, cy - sy, bhi, blo);
      }
      if (span_top >= sy && span_top < sy_end && span_top >= top && span_top < bottom)
      {
        PutPixelUnchecked(px, span_top - sy, phi, plo);
      }
      if (span_bot >= sy && span_bot < sy_end && span_bot >= top && span_bot < bottom)
      {
        PutPixelUnchecked(px, span_bot - sy, phi, plo);
      }
    }

    prev_top = span_top;
    prev_bot = span_bot;
    has_prev = true;
  }
}

}  // namespace power_meter::ui
