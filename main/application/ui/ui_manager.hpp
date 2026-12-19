#pragma once

#include <atomic>
#include <cstdint>

#include "../app_types.hpp"
#include "ST7789.hpp"
#include "strip_canvas.hpp"
#include "thread.hpp"

namespace power_meter::ui
{

/// @brief 5 个主界面页面枚举 / Five primary UI pages.
enum class UiPage : uint8_t
{
  REALTIME_MAIN = 0u,        ///< (0) 实时主屏（V/I/P、状态、年龄、故障、控制源）
  ENERGY_RUNTIME = 1u,       ///< (1) 电量与运行时间（mAh、mWh、峰值、时长）
  WAVEFORM = 2u,             ///< (2) 实时极值波形（自动量程双极值曲线）
  PROTECTION_SETTINGS = 3u,  ///< (3) 保护阈值与本机设置
  NETWORK_INFO = 4u,         ///< (4) 网络、遥控与设备信息
  COUNT = 5u,
};

/// @brief 显示屏顶层运行模式 / Top-level display rendering mode.
enum class ScreenMode : uint8_t
{
  BOOT_SPLASH = 0u,   ///< 开机逐行动画（按键/故障/急停即时打断）
  NORMAL_PAGES = 1u,  ///< 5 页面常规交互界面
  DIAGNOSTIC = 2u,    ///< P1 彩条、四角偏移标记与 FPS 基准模式
};

/// @brief 波形页面显示的物理量 / Active telemetry metric on Waveform page.
enum class WaveformMetric : uint8_t
{
  CURRENT_A = 0u,
  POWER_W = 1u,
  VOLTAGE_V = 2u,
  COUNT = 3u,
};

/**
 * @brief 低优先级 ST7789 独占显示管理器（16 行 Strip Buffer，零堆分配，绝不阻塞控制）。
 *        LOW-priority exclusive ST7789 display manager using a 16-row Strip Buffer
 *        with zero heap allocation in render loops; freely drops frames and never
 *        blocks PowerControl.
 */
class UIManager
{
 public:
  struct Config
  {
    bool play_splash_on_boot = true;
    uint32_t target_frame_ms = 25u;       ///< 目标帧周期 (~40 Hz, 留余量给同级低优任务)
    uint32_t thread_stack_bytes = 4096u;  ///< UI 任务栈大小 (B)
  };

  UIManager(ST7789& display, IAppFacade& facade, const Config& config);
  UIManager(ST7789& display, IAppFacade& facade);

  UIManager(const UIManager&) = delete;
  UIManager& operator=(const UIManager&) = delete;

  /// @brief 启动 LOW 优先级 UI 任务（在任务内执行约 260 ms 的 ST7789::Init()）。
  ///        Start the LOW-priority UI thread (runs ~260 ms ST7789::Init() inside task).
  bool Start();

  /// @brief 请求停止 UI 任务循环 / Request UI task loop termination.
  void Stop();

  bool IsRunning() const { return running_.load(std::memory_order_acquire); }
  bool IsDisplayReady() const { return display_ready_.load(std::memory_order_acquire); }
  UiPage GetCurrentPage() const
  {
    return static_cast<UiPage>(current_page_.load(std::memory_order_acquire));
  }
  ScreenMode GetScreenMode() const
  {
    return static_cast<ScreenMode>(screen_mode_.load(std::memory_order_acquire));
  }
  float GetMeasuredFps() const { return measured_fps_.load(std::memory_order_acquire); }
  DisplayStats GetStats() const;
  uint32_t GetLastFrameTimeMs() const
  {
    return last_frame_ms_.load(std::memory_order_acquire);
  }

 private:
  static void TaskEntry(UIManager* self);
  void TaskLoop();

  void SyncSnapshots(bool need_waveform);
  bool DrainEvents(bool in_splash);
  void HandleEvent(const UiEvent& ev);
  void ApplyRotationIfNeeded(DisplayRotation target, bool persist_change);
  void RunBootSplash();
  bool RenderActiveFrame();
  bool RestoreDisplay();
  bool CheckDisplay(LibXR::ErrorCode result, int y = -1);

  void PrepareWaveformData();
  void DrawHeader(StripCanvas& c, const char* page_title) const;
  void DrawPageMain(StripCanvas& c) const;
  void DrawPageEnergy(StripCanvas& c) const;
  void DrawPageWaveform(StripCanvas& c) const;
  void DrawPageProtection(StripCanvas& c) const;
  void DrawPageNetwork(StripCanvas& c) const;
  void DrawPageDiagnostic(StripCanvas& c) const;

  void UpdateFpsStats(uint32_t now_ms, uint32_t frame_ms, bool complete);

  static ST7789::Rotation ToDriverRotation(DisplayRotation rot);

  ST7789& display_;
  IAppFacade& facade_;
  Config config_{};
  LibXR::Thread thread_{};

  std::atomic<bool> started_{false};
  std::atomic<bool> running_{false};
  std::atomic<bool> display_ready_{false};
  std::atomic<uint8_t> current_page_{static_cast<uint8_t>(UiPage::REALTIME_MAIN)};
  std::atomic<uint8_t> screen_mode_{static_cast<uint8_t>(ScreenMode::BOOT_SPLASH)};
  std::atomic<float> measured_fps_{0.0f};
  std::atomic<uint32_t> last_frame_ms_{0u};
  std::atomic<uint32_t> frames_{0}, errors_{0};
  std::atomic<int> last_error_{0}, failed_y_{-1};

  // UI-task-exclusive state (zero heap allocation)
  StripCanvas canvas_{};
  uint8_t splash_row_[StripCanvas::SCREEN_WIDTH * 2u] = {};

  PowerSnapshot snap_{};
  WaveformSnapshot wave_snap_{};
  SettingsData settings_{};
  NetStatus net_{};

  WaveformSample wave_samples_[WAVEFORM_BUCKET_COUNT] = {};
  size_t wave_count_ = 0u;
  float wave_y_min_ = 0.0f;
  float wave_y_max_ = 1.0f;
  float wave_peak_abs_ = 0.0f;
  WaveformMetric wave_metric_ = WaveformMetric::CURRENT_A;

  DisplayRotation active_rotation_ = DisplayRotation::DEG_90;
  PowerState prev_power_state_ = PowerState::BOOT_SELF_TEST;
  uint32_t fps_window_start_ms_ = 0u;
  uint32_t fps_frame_count_ = 0u;
};

}  // namespace power_meter::ui
