#include <cstdint>
#include <cstring>
#include <vector>

#include "test_harness.hpp"
#include "ui/boot_logo.hpp"
#include "ui/strip_canvas.hpp"

namespace
{

using namespace power_meter::ui;

void TestSplashScanlines()
{
  using namespace MeterSplash;
  uint8_t row[480]{};
  uint8_t final_row[480]{};
  unsigned changed_rows = 0;
  for (unsigned y = 0; y < 135; ++y)
  {
    RenderRow(0, y, row);
    RenderRow(DURATION_MS, y, final_row);
    if (std::memcmp(row, final_row, sizeof(row))) ++changed_rows;
    RenderRow(UINT32_MAX, y, row);
    EXPECT_EQ(std::memcmp(row, final_row, sizeof(row)), 0);
  }
  EXPECT_TRUE(changed_rows > 60);
  RenderRow(0, 135, row);
  EXPECT_EQ(std::memcmp(row, final_row, sizeof(row)), 0);
}

void TestRgb565ByteOrderAndBufferSize()
{
  EXPECT_EQ(StripCanvas::SCREEN_WIDTH, 240u);
  EXPECT_EQ(StripCanvas::SCREEN_HEIGHT, 135u);
  EXPECT_EQ(StripCanvas::STRIP_HEIGHT, 16u);
  EXPECT_EQ(StripCanvas::BUFFER_BYTES, 7680u);

  StripCanvas canvas;
  const uint16_t color = 0x1234u;
  canvas.BeginStrip(0, 16u, color);
  EXPECT_EQ(canvas.DataSize(), 7680u);

  // Big-endian RGB565 wire byte order for ST7789 SPI DMA
  const uint8_t* raw = canvas.Data();
  EXPECT_EQ(raw[0], 0x12u);
  EXPECT_EQ(raw[1], 0x34u);
  EXPECT_EQ(canvas.ReadPixel(0, 0), 0x1234u);
  EXPECT_EQ(canvas.ReadPixel(239, 15), 0x1234u);

  // DrawPixel at specific coordinate verifies big-endian byte placement
  canvas.DrawPixel(5, 3, 0xABCDu);
  const size_t idx = (3u * 240u + 5u) * 2u;
  EXPECT_EQ(raw[idx], 0xABu);
  EXPECT_EQ(raw[idx + 1u], 0xCDu);
  EXPECT_EQ(canvas.ReadPixel(5, 3), 0xABCDu);

  // Out-of-strip read returns 0 safely
  EXPECT_EQ(canvas.ReadPixel(-1, 0), 0u);
  EXPECT_EQ(canvas.ReadPixel(240, 0), 0u);
  EXPECT_EQ(canvas.ReadPixel(0, 16), 0u);
}

void TestExtremeClippingZeroOutOfBoundsUnderAsan()
{
  StripCanvas canvas;
  canvas.BeginStrip(32, 16u, palette::BLACK);

  // Extreme negative, out-of-range, zero, and overflowing coordinates across all
  // primitives
  canvas.DrawPixel(-1000, -1000, palette::RED);
  canvas.DrawPixel(1000, 1000, palette::RED);
  canvas.DrawPixel(0, 31, palette::RED);
  canvas.DrawPixel(0, 48, palette::RED);

  canvas.DrawHLine(-50, 35, 400, palette::GREEN);
  canvas.DrawHLine(10, 31, 100, palette::RED);
  canvas.DrawHLine(10, 48, 100, palette::RED);
  canvas.DrawHLine(10, 35, -10, palette::RED);

  canvas.DrawVLine(10, -20, 200, palette::BLUE);
  canvas.DrawVLine(-1, 32, 16, palette::RED);
  canvas.DrawVLine(240, 32, 16, palette::RED);

  canvas.DrawLine(-100, -50, 350, 200, palette::YELLOW);
  canvas.FillRect(-20, 28, 300, 30, palette::PANEL);
  // Verify clipped horizontal span inside active strip was drawn
  EXPECT_EQ(canvas.ReadPixel(0, 32), palette::PANEL);
  EXPECT_EQ(canvas.ReadPixel(239, 47), palette::PANEL);

  canvas.DrawRect(-5, 30, 260, 25, palette::WHITE, 2u);
  canvas.FillRoundRect(-10, 25, 40, 40, 10, palette::ACCENT);
  canvas.DrawText(-12, 29, "CLIP TEST 1234567890 ABCDEFGHIJK", palette::TEXT, 2u,
                  FontStyle::MEDIUM_8X16);
  canvas.DrawLargeNumber(-10, 20, "-24.56V 10.2A", palette::VOLT);
  canvas.DrawBadge(-8, 30, 60, 20, "FAULT", palette::STATE_FAULT, palette::WHITE,
                   palette::BORDER, true);
  canvas.DrawIcon(-4, 28, font::IconId::BOLT, palette::CURR);
  canvas.DrawProgressBar(-5, 36, 260, 10, 1.5f, palette::GREEN, palette::BG,
                         palette::BORDER);
  EXPECT_EQ(canvas.ReadPixel(10, 40), palette::GREEN);
}

void DrawRichScene(StripCanvas& c, const std::vector<WaveformSample>& wf)
{
  c.FillRect(4, 4, 232, 127, palette::PANEL);
  c.DrawRect(4, 4, 232, 127, palette::BORDER, 1u);
  c.FillRoundRect(10, 10, 72, 22, 4, palette::STATE_ON);
  c.DrawBadge(150, 8, 76, 18, "ON", palette::STATE_ON, palette::WHITE, palette::BORDER,
              true);
  c.DrawLargeNumber(12, 26, "24.08V", palette::VOLT);
  c.DrawText(12, 56, "I: 12.34A  P: 297.1W", palette::TEXT, 1u, FontStyle::MEDIUM_8X16);
  c.DrawLine(8, 12, 230, 126, palette::CYAN);
  c.DrawIcon(220, 10, font::IconId::WIFI, palette::ACCENT);
  c.DrawWaveformBand(12, 76, 216, 48, wf.data(), wf.size(), -5.0f, 25.0f, palette::CURR,
                     palette::RED, palette::GRID, true);
}

void TestStripBandingConsistencyAcrossEntireFrame()
{
  std::vector<WaveformSample> wf(120u);
  for (size_t i = 0u; i < wf.size(); ++i)
  {
    wf[i].valid = true;
    wf[i].min_val = -2.0f + 0.05f * static_cast<float>(i);
    wf[i].max_val = 4.0f + 0.1f * static_cast<float>(i);
  }
  // Sharp current spike at bucket 60
  wf[60].min_val = -4.5f;
  wf[60].max_val = 24.0f;

  // Render full 240x135 frame in 16-row strips using RenderFrame()
  std::vector<uint8_t> frame_16(240u * 135u * 2u, 0u);
  int strips_16 = 0;
  StripCanvas canvas16;
  const bool complete = canvas16.RenderFrame(
      palette::BG, [&](StripCanvas& c) { DrawRichScene(c, wf); },
      [&](uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint8_t* data,
          size_t len) -> bool
      {
        EXPECT_EQ(x, 0u);
        EXPECT_EQ(w, 240u);
        EXPECT_EQ(len, static_cast<size_t>(w) * static_cast<size_t>(h) * 2u);
        std::memcpy(frame_16.data() + static_cast<size_t>(y) * 240u * 2u, data, len);
        ++strips_16;
        return true;
      });
  EXPECT_TRUE(complete);
  EXPECT_EQ(strips_16, 9);  // ceil(135 / 16) = 9 strips (last strip height = 7)

  int attempts = 0;
  const bool partial_complete = canvas16.RenderFrame(
      palette::BG, [](StripCanvas&) {},
      [&](uint16_t, uint16_t y, uint16_t, uint16_t, const uint8_t*, size_t)
      {
        ++attempts;
        return y != 16u;
      });
  EXPECT_FALSE(partial_complete);
  EXPECT_EQ(attempts, 2);

  // Render the exact same scene row-by-row (1-row strips) and verify BIT-EXACT match!
  std::vector<uint8_t> frame_1(240u * 135u * 2u, 0u);
  StripCanvas canvas1;
  for (uint16_t y = 0u; y < 135u; ++y)
  {
    canvas1.BeginStrip(static_cast<int16_t>(y), 1u, palette::BG);
    DrawRichScene(canvas1, wf);
    std::memcpy(frame_1.data() + static_cast<size_t>(y) * 240u * 2u, canvas1.Data(),
                240u * 2u);
  }

  EXPECT_EQ(std::memcmp(frame_16.data(), frame_1.data(), frame_16.size()), 0);
}

void TestWaveformMinMaxSpikePreservation()
{
  // 200 samples squeezed into 50 pixels wide (4:1 downsampling):
  // One single sample has a huge spike to 20.0 A; pixel at top of chart MUST be lit!
  std::vector<WaveformSample> wf(200u);
  for (auto& s : wf)
  {
    s.valid = true;
    s.min_val = 1.0f;
    s.max_val = 1.0f;
  }
  wf[102].min_val = 0.0f;
  wf[102].max_val = 20.0f;  // maps to top row y=0

  std::vector<uint16_t> pixels(240u * 135u, 0u);
  StripCanvas canvas;
  canvas.RenderFrame(
      palette::BLACK,
      [&](StripCanvas& c)
      {
        c.DrawWaveformBand(10, 0, 50, 40, wf.data(), wf.size(), 0.0f, 20.0f,
                           palette::CURR, palette::RED, palette::GRID, false);
      },
      [&](uint16_t, uint16_t y, uint16_t w, uint16_t h, const uint8_t* data,
          size_t) -> bool
      {
        for (uint16_t row = 0u; row < h; ++row)
        {
          for (uint16_t col = 0u; col < w; ++col)
          {
            const size_t idx = (static_cast<size_t>(row) * w + col) * 2u;
            pixels[(y + row) * 240u + col] = static_cast<uint16_t>(
                (static_cast<uint16_t>(data[idx]) << 8) | data[idx + 1u]);
          }
        }
        return true;
      });

  // Sample 102 falls in col = 25 (since 25*200/50 = 100 .. 26*200/50 = 104), x = 10 + 25
  // = 35
  EXPECT_EQ(pixels[0u * 240u + 35u], palette::RED);    // peak top pixel preserved
  EXPECT_EQ(pixels[39u * 240u + 35u], palette::RED);   // min bottom pixel preserved
  EXPECT_EQ(pixels[20u * 240u + 35u], palette::CURR);  // vertical envelope band filled
}

}  // namespace

int main()
{
  RUN_TEST(TestRgb565ByteOrderAndBufferSize);
  RUN_TEST(TestSplashScanlines);
  RUN_TEST(TestExtremeClippingZeroOutOfBoundsUnderAsan);
  RUN_TEST(TestStripBandingConsistencyAcrossEntireFrame);
  RUN_TEST(TestWaveformMinMaxSpikePreservation);
  return test_harness::Finish("strip_canvas");
}
