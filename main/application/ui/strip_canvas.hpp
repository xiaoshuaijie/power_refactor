#pragma once

#include <cstddef>
#include <cstdint>

#include "font_data.hpp"

namespace power_meter::ui
{

/**
 * @brief 将 8 位 RGB 通道打包为 16 位 RGB565 颜色值。
 *        Pack 8-bit RGB channels into a 16-bit RGB565 color value.
 */
constexpr uint16_t Color565(uint8_t r, uint8_t g, uint8_t b)
{
  return static_cast<uint16_t>((static_cast<uint16_t>(r & 0xF8u) << 8) |
                               (static_cast<uint16_t>(g & 0xFCu) << 3) |
                               (static_cast<uint16_t>(b) >> 3));
}

/// @brief 仪器风暗色主题调色板（RGB565）/ Dark instrument UI palette (RGB565).
namespace palette
{
inline constexpr uint16_t BG = Color565(9, 13, 20);
inline constexpr uint16_t HEADER = Color565(16, 23, 35);
inline constexpr uint16_t PANEL = Color565(20, 29, 44);
inline constexpr uint16_t PANEL_ALT = Color565(26, 37, 56);
inline constexpr uint16_t BORDER = Color565(46, 62, 86);
inline constexpr uint16_t GRID = Color565(34, 46, 66);
inline constexpr uint16_t TEXT = Color565(238, 244, 250);
inline constexpr uint16_t MUTED = Color565(138, 154, 178);
inline constexpr uint16_t DIM = Color565(88, 102, 124);

inline constexpr uint16_t VOLT = Color565(72, 214, 255);
inline constexpr uint16_t CURR = Color565(255, 204, 64);
inline constexpr uint16_t PWR = Color565(80, 240, 160);
inline constexpr uint16_t ENERGY = Color565(167, 139, 250);

inline constexpr uint16_t STATE_ON = Color565(28, 176, 86);
inline constexpr uint16_t STATE_OFF = Color565(78, 90, 108);
inline constexpr uint16_t STATE_FAULT = Color565(225, 48, 56);
inline constexpr uint16_t STATE_WARN = Color565(235, 130, 24);
inline constexpr uint16_t STATE_BOOT = Color565(48, 118, 224);
inline constexpr uint16_t ACCENT = Color565(56, 152, 248);

inline constexpr uint16_t BLACK = 0x0000u;
inline constexpr uint16_t WHITE = 0xFFFFu;
inline constexpr uint16_t RED = Color565(255, 0, 0);
inline constexpr uint16_t GREEN = Color565(0, 255, 0);
inline constexpr uint16_t BLUE = Color565(0, 0, 255);
inline constexpr uint16_t CYAN = Color565(0, 255, 255);
inline constexpr uint16_t MAGENTA = Color565(255, 0, 255);
inline constexpr uint16_t YELLOW = Color565(255, 255, 0);
}  // namespace palette

/// @brief 文本字号风格 / Text bitmap font style.
enum class FontStyle : uint8_t
{
  SMALL_6X8 = 0,
  MEDIUM_8X16 = 1,
};

/// @brief 波形绘制输入单点（与 app_types 解耦，纯 C++17）/ Pure C++17 min/max sample.
struct WaveformSample
{
  float min_val = 0.0f;
  float max_val = 0.0f;
  bool valid = false;
};

/**
 * @brief 16 行分带渲染画布引擎（7,680 字节静态大端 RGB565 缓冲，零堆分配，纯 C++17）。
 *        16-row Strip Buffer rendering engine (7,680-byte static big-endian RGB565
 *        buffer, zero heap allocation, host-testable pure C++17).
 *
 * 所有绘制图元均接受全屏逻辑坐标并自动裁剪至当前活跃条带窗口，保证分带渲染结果与
 * 整帧渲染逐像素一致且无越界写入。
 * All draw primitives accept full-screen logical coordinates and clip strictly to the
 * active strip window, guaranteeing bit-exact strip-banding consistency and zero OOB
 * writes.
 */
class StripCanvas
{
 public:
  static constexpr uint16_t SCREEN_WIDTH = 240u;
  static constexpr uint16_t SCREEN_HEIGHT = 135u;
  static constexpr uint16_t STRIP_HEIGHT = 16u;
  static constexpr size_t BUFFER_BYTES =
      static_cast<size_t>(SCREEN_WIDTH) * static_cast<size_t>(STRIP_HEIGHT) * 2u;

  static_assert(BUFFER_BYTES == 7680u, "Strip buffer must be exactly 7,680 bytes");

  StripCanvas() = default;

  /// @brief 配置逻辑视口尺寸（默认 240x135，宽度上限 240）/ Configure logical viewport.
  void SetViewport(uint16_t width, uint16_t height);

  /// @brief 开启新条带窗口并以大端 RGB565 清空 / Begin strip window and clear buffer.
  void BeginStrip(int16_t y_origin, uint16_t height, uint16_t clear_color);

  /// @brief 用单一 RGB565 颜色清空当前条带 / Clear active strip with solid RGB565 color.
  void Clear(uint16_t color);

  /// @brief 逐像素点绘制（自动裁剪）/ Draw single clipped pixel.
  void DrawPixel(int16_t x, int16_t y, uint16_t color);

  /// @brief 水平线段绘制（自动裁剪）/ Draw clipped horizontal line.
  void DrawHLine(int16_t x, int16_t y, int16_t len, uint16_t color);

  /// @brief 垂直线段绘制（自动裁剪）/ Draw clipped vertical line.
  void DrawVLine(int16_t x, int16_t y, int16_t len, uint16_t color);

  /// @brief 任意方向整数 Bresenham 线段（自动裁剪）/ Draw clipped Bresenham line.
  void DrawLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t color);

  /// @brief 实心矩形填充（自动裁剪）/ Draw filled clipped rectangle.
  void FillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color);

  /// @brief 矩形边框绘制（自动裁剪）/ Draw rectangle outline with optional thickness.
  void DrawRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color,
                uint8_t thickness = 1u);

  /// @brief 圆角实心矩形填充（自动裁剪）/ Draw filled rounded rectangle.
  void FillRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t radius,
                     uint16_t color);

  /// @brief 绘制小号 6x8 或中号 8x16 文本 / Draw 6x8 or 8x16 bitmap text.
  void DrawText(int16_t x, int16_t y, const char* text, uint16_t fg, uint8_t scale = 1u,
                FontStyle style = FontStyle::SMALL_6X8);

  /// @brief 右对齐绘制文本（right_x 为右边界不含）/ Draw right-aligned bitmap text.
  void DrawTextRight(int16_t right_x, int16_t y, const char* text, uint16_t fg,
                     uint8_t scale = 1u, FontStyle style = FontStyle::SMALL_6X8);

  /// @brief 测量文本像素宽度 / Measure text pixel width.
  static int16_t MeasureTextWidth(const char* text, uint8_t scale = 1u,
                                  FontStyle style = FontStyle::SMALL_6X8);

  /// @brief 绘制 16x24 大号数字与单位 / Draw 16x24 large telemetry number string.
  void DrawLargeNumber(int16_t x, int16_t y, const char* text, uint16_t fg);

  /// @brief 右对齐绘制 16x24 大号数字与单位 / Draw right-aligned 16x24 large number.
  void DrawLargeNumberRight(int16_t right_x, int16_t y, const char* text, uint16_t fg);

  /// @brief 测量 16x24 大号数字字符串像素宽度 / Measure 16x24 large number pixel width.
  static int16_t MeasureLargeNumberWidth(const char* text);

  /// @brief 绘制圆角状态徽章并居中文字 / Draw rounded pill badge with centered label.
  void DrawBadge(int16_t x, int16_t y, int16_t w, int16_t h, const char* label,
                 uint16_t bg_color, uint16_t fg_color, uint16_t border_color = 0u,
                 bool has_border = false);

  /// @brief 绘制 10x10 矢量位图图标 / Draw a 10x10 bitmap icon.
  void DrawIcon(int16_t x, int16_t y, font::IconId icon, uint16_t color);

  /// @brief 绘制水平进度条 / Draw a horizontal progress bar.
  void DrawProgressBar(int16_t x, int16_t y, int16_t w, int16_t h, float ratio,
                       uint16_t fg_color, uint16_t bg_color, uint16_t border_color);

  /**
   * @brief 绘制双极值 (min/max) 实时波形包络带。
   *        Draw a dual-extremum (min/max) waveform envelope band with optional grid.
   *
   * 当样本数多于像素宽度时按列合并 min/max 以防丢失尖峰；相邻有效列自动竖向桥接。
   * When sample count exceeds pixel width, per-column min/max reduction preserves
   * spikes; adjacent valid columns bridge vertically to prevent visual gaps.
   */
  void DrawWaveformBand(int16_t x, int16_t y, int16_t w, int16_t h,
                        const WaveformSample* samples, size_t count, float y_min,
                        float y_max, uint16_t band_color, uint16_t peak_color,
                        uint16_t grid_color = palette::GRID, bool draw_grid = true);

  /**
   * @brief 以 16 行条带遍历整帧并逐带调用绘制与刷屏回调。
   *        Iterate full frame in 16-row strips, invoking draw_fn and flush_fn per strip.
   */
  template <typename DrawFn, typename FlushFn>
  bool RenderFrame(uint16_t clear_color, DrawFn&& draw_fn, FlushFn&& flush_fn)
  {
    for (uint16_t y = 0u; y < screen_h_; y = static_cast<uint16_t>(y + STRIP_HEIGHT))
    {
      const uint16_t remaining = static_cast<uint16_t>(screen_h_ - y);
      const uint16_t h = (remaining < STRIP_HEIGHT) ? remaining : STRIP_HEIGHT;
      BeginStrip(static_cast<int16_t>(y), h, clear_color);
      draw_fn(*this);
      if (!flush_fn(0u, y, width_, h, Data(), DataSize()))
      {
        return false;
      }
    }
    return true;
  }

  /// @brief 检查全屏坐标是否落入当前活跃条带内 / Check whether (x, y) is inside active
  /// strip.
  bool IsInStrip(int16_t x, int16_t y) const;

  /// @brief 读取当前条带内指定全屏坐标的 RGB565 像素（越界返回 0）/ Read pixel from
  /// active strip.
  uint16_t ReadPixel(int16_t x, int16_t y) const;

  const uint8_t* Data() const { return buffer_; }
  uint8_t* MutableData() { return buffer_; }
  size_t DataSize() const
  {
    return static_cast<size_t>(width_) * static_cast<size_t>(strip_h_) * 2u;
  }
  uint16_t Width() const { return width_; }
  uint16_t ScreenHeight() const { return screen_h_; }
  int16_t StripY() const { return strip_y_; }
  uint16_t StripHeight() const { return strip_h_; }

 private:
  void PutPixelUnchecked(int32_t x, int32_t local_y, uint8_t hi, uint8_t lo);
  void FillSpanUnchecked(int32_t x_start, int32_t x_end, int32_t local_y, uint8_t hi,
                         uint8_t lo);

  alignas(size_t) uint8_t buffer_[BUFFER_BYTES] = {};
  uint16_t width_ = SCREEN_WIDTH;
  uint16_t screen_h_ = SCREEN_HEIGHT;
  int16_t strip_y_ = 0;
  uint16_t strip_h_ = STRIP_HEIGHT;
};

}  // namespace power_meter::ui
