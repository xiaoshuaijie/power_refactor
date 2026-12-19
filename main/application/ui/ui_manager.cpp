#include "ui_manager.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "boot_logo.hpp"

namespace power_meter::ui
{

namespace
{

const char* ShortSourceName(CommandSource src)
{
  switch (src)
  {
    case CommandSource::LOCAL_BUTTON:
      return "BTN";
    case CommandSource::LOCAL_UI:
      return "UI";
    case CommandSource::USB_CONSOLE:
      return "USB";
    case CommandSource::HTTP_API:
      return "HTTP";
    case CommandSource::ESPNOW_REMOTE:
      return "REM";
    case CommandSource::PROTECTION:
      return "PROT";
    case CommandSource::SYSTEM:
      return "SYS";
    default:
      return "NONE";
  }
}

const char* ShortFaultName(FaultCode code)
{
  switch (code)
  {
    case FaultCode::NONE:
      return "NONE";
    case FaultCode::OVER_CURRENT:
      return "OCP OVER-CURR";
    case FaultCode::OVER_VOLTAGE:
      return "OVP OVER-VOLT";
    case FaultCode::UNDER_VOLTAGE:
      return "UVP UNDER-VOLT";
    case FaultCode::OVER_TEMP_DIE:
      return "OTP DIE TEMP";
    case FaultCode::OVER_TEMP_EXT:
      return "OTP EXT TEMP";
    case FaultCode::SENSOR_OFFLINE:
      return "SENSOR OFFLINE";
    case FaultCode::SENSOR_STALE:
      return "SENSOR STALE";
    case FaultCode::SENSOR_OVERFLOW:
      return "SENSOR OVERFLOW";
    case FaultCode::SENSOR_MEMORY:
      return "SENSOR MEMORY";
    case FaultCode::SENSOR_ID:
      return "SENSOR ID";
    case FaultCode::REMOTE_LEASE_TIMEOUT:
      return "REMOTE TIMEOUT";
    case FaultCode::REMOTE_ESTOP:
      return "REMOTE ESTOP";
    case FaultCode::SELF_TEST_FAILED:
      return "SELF-TEST FAIL";
    default:
      return "UNKNOWN FAULT";
  }
}

void FormatVoltage(char* buf, size_t len, float v)
{
  if (!std::isfinite(v))
  {
    std::snprintf(buf, len, "--.---");
    return;
  }
  const float av = std::fabs(v);
  const float clean = (av < 0.0005f) ? 0.0f : v;
  if (av < 100.0f)
  {
    std::snprintf(buf, len, "%.3f", static_cast<double>(clean));
  }
  else
  {
    std::snprintf(buf, len, "%.2f", static_cast<double>(clean));
  }
}

void FormatCurrent(char* buf, size_t len, float a)
{
  if (!std::isfinite(a))
  {
    std::snprintf(buf, len, "--.---");
    return;
  }
  const float aa = std::fabs(a);
  const float clean = (aa < 0.0005f) ? 0.0f : a;
  if (aa < 100.0f)
  {
    std::snprintf(buf, len, "%.3f", static_cast<double>(clean));
  }
  else
  {
    std::snprintf(buf, len, "%.2f", static_cast<double>(clean));
  }
}

void FormatPower(char* buf, size_t len, float w)
{
  if (!std::isfinite(w))
  {
    std::snprintf(buf, len, "---.--");
    return;
  }
  const float aw = std::fabs(w);
  const float clean = (aw < 0.005f) ? 0.0f : w;
  if (aw < 100.0f)
  {
    std::snprintf(buf, len, "%.2f", static_cast<double>(clean));
  }
  else if (aw < 1000.0f)
  {
    std::snprintf(buf, len, "%.1f", static_cast<double>(clean));
  }
  else
  {
    std::snprintf(buf, len, "%.0f", static_cast<double>(clean));
  }
}

void FormatEnergyValue(char* buf, size_t len, double val)
{
  if (!std::isfinite(val))
  {
    std::snprintf(buf, len, "---.-");
    return;
  }
  const double av = std::fabs(val);
  if (av < 1000.0)
  {
    std::snprintf(buf, len, "%.2f", val);
  }
  else if (av < 100000.0)
  {
    std::snprintf(buf, len, "%.1f", val);
  }
  else
  {
    std::snprintf(buf, len, "%.0f", val);
  }
}

void FormatDurationHms(char* buf, size_t len, uint32_t ms)
{
  const uint32_t total_sec = ms / 1000u;
  const uint32_t hours = total_sec / 3600u;
  const uint32_t mins = (total_sec % 3600u) / 60u;
  const uint32_t secs = total_sec % 60u;
  std::snprintf(buf, len, "%02lu:%02lu:%02lu", static_cast<unsigned long>(hours),
                static_cast<unsigned long>(mins), static_cast<unsigned long>(secs));
}

void FormatAxisTick(char* buf, size_t len, float val)
{
  if (!std::isfinite(val))
  {
    std::snprintf(buf, len, "--");
    return;
  }
  const float av = std::fabs(val);
  if (av >= 100.0f)
  {
    std::snprintf(buf, len, "%.0f", static_cast<double>(val));
  }
  else if (av >= 10.0f)
  {
    std::snprintf(buf, len, "%.1f", static_cast<double>(val));
  }
  else
  {
    std::snprintf(buf, len, "%.2f", static_cast<double>(val));
  }
}

}  // namespace

UIManager::UIManager(ST7789& display, IAppFacade& facade, const Config& config)
    : display_(display), facade_(facade), config_(config)
{
}

UIManager::UIManager(ST7789& display, IAppFacade& facade)
    : UIManager(display, facade, Config{})
{
}

bool UIManager::Start()
{
  bool expected = false;
  if (!started_.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
  {
    return false;
  }
  running_.store(true, std::memory_order_release);
  const size_t stack =
      (config_.thread_stack_bytes >= 3072u) ? config_.thread_stack_bytes : 4096u;
  thread_.Create(this, &UIManager::TaskEntry, "ui_manager", stack,
                 LibXR::Thread::Priority::LOW);
  return true;
}

void UIManager::Stop() { running_.store(false, std::memory_order_release); }

DisplayStats UIManager::GetStats() const
{
  return {IsDisplayReady(),
          static_cast<uint8_t>(GetScreenMode()),
          static_cast<uint8_t>(GetCurrentPage()),
          GetMeasuredFps(),
          GetLastFrameTimeMs(),
          frames_.load(),
          errors_.load(),
          last_error_.load(),
          failed_y_.load()};
}

bool UIManager::CheckDisplay(LibXR::ErrorCode result, int y)
{
  if (result == LibXR::ErrorCode::OK)
  {
    return true;
  }
  if (!display_.IsReady())
  {
    display_ready_.store(false, std::memory_order_release);
  }
  last_error_.store(static_cast<int>(result));
  failed_y_.store(y);
  ++errors_;
  return false;
}

void UIManager::TaskEntry(UIManager* self)
{
  if (self != nullptr)
  {
    self->TaskLoop();
  }
}

ST7789::Rotation UIManager::ToDriverRotation(DisplayRotation rot)
{
  return (rot == DisplayRotation::DEG_270) ? ST7789::Rotation::DEG_270
                                           : ST7789::Rotation::DEG_90;
}

void UIManager::SyncSnapshots(bool need_waveform)
{
  snap_ = facade_.GetPowerSnapshot();
  settings_ = facade_.GetSettings();
  net_ = facade_.GetNetStatus();
  if (need_waveform)
  {
    facade_.GetWaveformSnapshot(wave_snap_);
  }

  // Edge-detect fault latch so user immediately sees fault details on Page 0
  if (snap_.state == PowerState::FAULT_LATCHED &&
      prev_power_state_ != PowerState::FAULT_LATCHED)
  {
    current_page_.store(static_cast<uint8_t>(UiPage::REALTIME_MAIN),
                        std::memory_order_release);
    if (GetScreenMode() == ScreenMode::DIAGNOSTIC)
    {
      screen_mode_.store(static_cast<uint8_t>(ScreenMode::NORMAL_PAGES),
                         std::memory_order_release);
    }
  }
  prev_power_state_ = snap_.state;

  // Apply external rotation changes (e.g. from settings loaded at boot or HTTP/USB)
  if (display_.IsReady() && settings_.rotation != active_rotation_)
  {
    ApplyRotationIfNeeded(settings_.rotation, false);
  }
}

void UIManager::ApplyRotationIfNeeded(DisplayRotation target, bool persist_change)
{
  if (display_.IsReady() &&
      (target != active_rotation_ || display_.GetRotation() != ToDriverRotation(target)))
  {
    if (CheckDisplay(display_.SetRotation(ToDriverRotation(target))))
    {
      active_rotation_ = target;
      canvas_.SetViewport(display_.Width(), display_.Height());
    }
  }
  if (persist_change)
  {
    SettingsData updated = facade_.GetSettings();
    if (updated.rotation != target)
    {
      updated.rotation = target;
      (void)facade_.UpdateSettings(updated, CommandSource::LOCAL_UI);
    }
  }
}

bool UIManager::DrainEvents(bool in_splash)
{
  bool splash_interrupted = false;
  UiEvent ev{};
  while (facade_.PollUiEvent(ev))
  {
    if (ev.type == UiEventType::NONE)
    {
      continue;
    }
    if (in_splash)
    {
      splash_interrupted = true;
      // Preserve explicit actions (rotation/diagnostic/fault) even while skipping splash
      if (ev.type == UiEventType::ROTATE_TOGGLE ||
          ev.type == UiEventType::ENTER_DIAGNOSTIC ||
          ev.type == UiEventType::TOGGLE_DIAGNOSTIC ||
          ev.type == UiEventType::FAULT_OR_ESTOP_INTERRUPT)
      {
        HandleEvent(ev);
      }
      continue;
    }
    HandleEvent(ev);
  }
  return splash_interrupted;
}

void UIManager::HandleEvent(const UiEvent& ev)
{
  const ScreenMode mode = GetScreenMode();
  const uint8_t page_count = static_cast<uint8_t>(UiPage::COUNT);
  uint8_t page = current_page_.load(std::memory_order_acquire);

  switch (ev.type)
  {
    case UiEventType::PAGE_PREV:
      if (mode == ScreenMode::DIAGNOSTIC)
      {
        screen_mode_.store(static_cast<uint8_t>(ScreenMode::NORMAL_PAGES),
                           std::memory_order_release);
      }
      else
      {
        page = static_cast<uint8_t>((page + page_count - 1u) % page_count);
        current_page_.store(page, std::memory_order_release);
      }
      break;

    case UiEventType::PAGE_NEXT:
      if (mode == ScreenMode::DIAGNOSTIC)
      {
        screen_mode_.store(static_cast<uint8_t>(ScreenMode::NORMAL_PAGES),
                           std::memory_order_release);
      }
      else
      {
        page = static_cast<uint8_t>((page + 1u) % page_count);
        current_page_.store(page, std::memory_order_release);
      }
      break;

    case UiEventType::ROTATE_TOGGLE:
    {
      const DisplayRotation next_rot = (active_rotation_ == DisplayRotation::DEG_90)
                                           ? DisplayRotation::DEG_270
                                           : DisplayRotation::DEG_90;
      ApplyRotationIfNeeded(next_rot, true);
      break;
    }

    case UiEventType::SKIP_SPLASH:
      if (mode == ScreenMode::BOOT_SPLASH)
      {
        screen_mode_.store(static_cast<uint8_t>(ScreenMode::NORMAL_PAGES),
                           std::memory_order_release);
      }
      break;

    case UiEventType::FAULT_OR_ESTOP_INTERRUPT:
      current_page_.store(static_cast<uint8_t>(UiPage::REALTIME_MAIN),
                          std::memory_order_release);
      screen_mode_.store(static_cast<uint8_t>(ScreenMode::NORMAL_PAGES),
                         std::memory_order_release);
      break;

    case UiEventType::LOCAL_CONFIRM:
      if (mode == ScreenMode::DIAGNOSTIC)
      {
        screen_mode_.store(static_cast<uint8_t>(ScreenMode::NORMAL_PAGES),
                           std::memory_order_release);
      }
      else if (snap_.state == PowerState::FAULT_LATCHED)
      {
        ControlCommand cmd{};
        cmd.type = CommandType::CLEAR_FAULT;
        cmd.source = CommandSource::LOCAL_UI;
        cmd.local_confirmed = true;
        cmd.timestamp_ms = facade_.NowMs();
        (void)facade_.SubmitCommandAsync(cmd);
      }
      else if (static_cast<UiPage>(page) == UiPage::NETWORK_INFO)
      {
        (void)facade_.ToggleLocalWifi();
      }
      else if (static_cast<UiPage>(page) == UiPage::WAVEFORM)
      {
        const uint8_t next_m =
            static_cast<uint8_t>((static_cast<uint8_t>(wave_metric_) + 1u) %
                                 static_cast<uint8_t>(WaveformMetric::COUNT));
        wave_metric_ = static_cast<WaveformMetric>(next_m);
      }
      break;

    case UiEventType::TOGGLE_MUTE:
    {
      ControlCommand cmd{};
      cmd.type = CommandType::MUTE_BUZZER;
      cmd.source = CommandSource::LOCAL_UI;
      cmd.enabled = !snap_.buzzer_muted;
      cmd.timestamp_ms = facade_.NowMs();
      (void)facade_.SubmitCommandAsync(cmd);
      break;
    }

    case UiEventType::TOGGLE_WIFI:
      (void)facade_.ToggleLocalWifi();
      break;

    case UiEventType::TOGGLE_DIAGNOSTIC:
      screen_mode_.store(
          static_cast<uint8_t>((mode == ScreenMode::DIAGNOSTIC) ? ScreenMode::NORMAL_PAGES
                                                                : ScreenMode::DIAGNOSTIC),
          std::memory_order_release);
      break;

    case UiEventType::ENTER_DIAGNOSTIC:
      screen_mode_.store(static_cast<uint8_t>(ScreenMode::DIAGNOSTIC),
                         std::memory_order_release);
      break;

    case UiEventType::EXIT_DIAGNOSTIC:
      if (mode == ScreenMode::DIAGNOSTIC)
      {
        screen_mode_.store(static_cast<uint8_t>(ScreenMode::NORMAL_PAGES),
                           std::memory_order_release);
      }
      break;

    case UiEventType::START_PAIRING:
      (void)facade_.RequestEspNowPairing(!net_.remote.pairing_active,
                                         CommandSource::LOCAL_UI);
      break;

    case UiEventType::RESET_ENERGY:
      (void)facade_.ResetEnergy(CommandSource::LOCAL_UI);
      break;

    case UiEventType::REINIT_DISPLAY:
      display_ready_.store(false, std::memory_order_release);
      break;

    default:
      break;
  }
}

void UIManager::RunBootSplash()
{
  screen_mode_.store(static_cast<uint8_t>(ScreenMode::BOOT_SPLASH),
                     std::memory_order_release);
  const uint32_t start_ms = facade_.NowMs();

  while (running_.load(std::memory_order_acquire))
  {
    const uint32_t now_ms = facade_.NowMs();
    const uint32_t elapsed = now_ms - start_ms;

    // Immediate abort on key press, fault latch, or emergency-off
    if (DrainEvents(true))
    {
      break;
    }
    const PowerSnapshot cur = facade_.GetPowerSnapshot();
    if (cur.state == PowerState::FAULT_LATCHED || cur.fault.code != FaultCode::NONE)
    {
      current_page_.store(static_cast<uint8_t>(UiPage::REALTIME_MAIN),
                          std::memory_order_release);
      break;
    }

    // Stream MeterSplash row-by-row batched into 16-row strip transfers
    bool aborted = false;
    const uint16_t screen_h = canvas_.ScreenHeight();
    const uint16_t screen_w = canvas_.Width();
    for (uint16_t y = 0u; y < screen_h;
         y = static_cast<uint16_t>(y + StripCanvas::STRIP_HEIGHT))
    {
      if (!running_.load(std::memory_order_acquire) || DrainEvents(true))
      {
        aborted = true;
        break;
      }
      const PowerSnapshot mid_check = facade_.GetPowerSnapshot();
      if (mid_check.state == PowerState::FAULT_LATCHED ||
          mid_check.fault.code != FaultCode::NONE)
      {
        current_page_.store(static_cast<uint8_t>(UiPage::REALTIME_MAIN),
                            std::memory_order_release);
        aborted = true;
        break;
      }

      const uint16_t h = std::min<uint16_t>(StripCanvas::STRIP_HEIGHT,
                                            static_cast<uint16_t>(screen_h - y));
      canvas_.BeginStrip(static_cast<int16_t>(y), h, palette::BLACK);
      uint8_t* dst = canvas_.MutableData();
      const size_t row_bytes = static_cast<size_t>(screen_w) * 2u;
      for (uint16_t local_y = 0u; local_y < h; ++local_y)
      {
        MeterSplash::RenderRow(elapsed, static_cast<unsigned>(y + local_y), splash_row_);
        const size_t copy_bytes = std::min<size_t>(row_bytes, sizeof(splash_row_));
        std::memcpy(dst + static_cast<size_t>(local_y) * row_bytes, splash_row_,
                    copy_bytes);
      }
      if (!CheckDisplay(
              display_.WriteRect(0u, y, screen_w, h, canvas_.Data(), canvas_.DataSize()),
              y))
      {
        aborted = true;
        break;
      }
    }

    if (aborted || elapsed >= MeterSplash::DURATION_MS)
    {
      break;
    }
    LibXR::Thread::Sleep(1u);
  }

  if (GetScreenMode() == ScreenMode::BOOT_SPLASH)
  {
    screen_mode_.store(static_cast<uint8_t>(ScreenMode::NORMAL_PAGES),
                       std::memory_order_release);
  }
}

bool UIManager::RestoreDisplay()
{
  // Only the UI task touches the controller. Publish readiness after MADCTL succeeds.
  if (!CheckDisplay(display_.Init()))
  {
    return false;
  }
  const auto target = facade_.GetSettings().rotation;
  const auto rotation = ToDriverRotation(target);
  if (display_.GetRotation() != rotation && !CheckDisplay(display_.SetRotation(rotation)))
  {
    return false;
  }
  active_rotation_ = target;
  canvas_.SetViewport(display_.Width(), display_.Height());
  display_ready_.store(true, std::memory_order_release);
  return true;
}

void UIManager::TaskLoop()
{
  while (running_.load(std::memory_order_acquire) && !RestoreDisplay())
  {
    LibXR::Thread::Sleep(500u);
  }
  if (!running_.load(std::memory_order_acquire))
  {
    return;
  }

  if (config_.play_splash_on_boot)
  {
    RunBootSplash();
  }
  else
  {
    screen_mode_.store(static_cast<uint8_t>(ScreenMode::NORMAL_PAGES),
                       std::memory_order_release);
  }

  fps_window_start_ms_ = facade_.NowMs();
  fps_frame_count_ = 0u;

  while (running_.load(std::memory_order_acquire))
  {
    const uint32_t frame_start = facade_.NowMs();
    (void)DrainEvents(false);

    const ScreenMode mode = GetScreenMode();
    const UiPage page = GetCurrentPage();
    const bool need_wave = (mode == ScreenMode::NORMAL_PAGES && page == UiPage::WAVEFORM);
    SyncSnapshots(need_wave);
    if (!IsDisplayReady() && !RestoreDisplay())
    {
      LibXR::Thread::Sleep(500u);
      continue;
    }
    if (need_wave)
    {
      PrepareWaveformData();
    }

    const bool complete = RenderActiveFrame();

    const uint32_t frame_end = facade_.NowMs();
    const uint32_t frame_ms = frame_end - frame_start;
    UpdateFpsStats(frame_end, frame_ms, complete);

    // Yield cooperatively: in diagnostic mode run full-speed (1 ms yield) for FPS bench
    if (mode == ScreenMode::DIAGNOSTIC)
    {
      LibXR::Thread::Sleep(1u);
    }
    else if (config_.target_frame_ms > frame_ms)
    {
      const uint32_t sleep_ms = config_.target_frame_ms - frame_ms;
      LibXR::Thread::Sleep((sleep_ms > 1u) ? sleep_ms : 1u);
    }
    else
    {
      LibXR::Thread::Sleep(1u);
    }
  }
}

void UIManager::UpdateFpsStats(uint32_t now_ms, uint32_t frame_ms, bool complete)
{
  last_frame_ms_.store(frame_ms, std::memory_order_release);
  if (complete)
  {
    ++frames_;
    ++fps_frame_count_;
  }
  const uint32_t elapsed = now_ms - fps_window_start_ms_;
  if (elapsed >= 500u)
  {
    const float fps =
        (static_cast<float>(fps_frame_count_) * 1000.0f) / static_cast<float>(elapsed);
    measured_fps_.store(fps, std::memory_order_release);
    fps_window_start_ms_ = now_ms;
    fps_frame_count_ = 0u;
  }
}

void UIManager::PrepareWaveformData()
{
  const size_t n = std::min<size_t>(wave_snap_.count, WAVEFORM_BUCKET_COUNT);
  wave_count_ = n;

  bool has_any = false;
  float lo = 0.0f;
  float hi = 0.0f;
  float peak_abs = 0.0f;

  for (size_t i = 0u; i < n; ++i)
  {
    const WaveformBucket& b = wave_snap_.buckets[i];
    WaveformSample& dst = wave_samples_[i];
    dst.valid = b.valid;
    if (!b.valid)
    {
      dst.min_val = 0.0f;
      dst.max_val = 0.0f;
      continue;
    }

    switch (wave_metric_)
    {
      case WaveformMetric::POWER_W:
        dst.min_val = b.min_power_w;
        dst.max_val = b.max_power_w;
        break;
      case WaveformMetric::VOLTAGE_V:
        dst.min_val = b.min_voltage_v;
        dst.max_val = b.max_voltage_v;
        break;
      default:
        dst.min_val = b.min_current_a;
        dst.max_val = b.max_current_a;
        break;
    }

    if (!std::isfinite(dst.min_val) || !std::isfinite(dst.max_val))
    {
      dst.valid = false;
      continue;
    }

    const float b_lo = std::min(dst.min_val, dst.max_val);
    const float b_hi = std::max(dst.min_val, dst.max_val);
    const float b_abs = std::max(std::fabs(b_lo), std::fabs(b_hi));
    if (b_abs > peak_abs)
    {
      peak_abs = b_abs;
    }
    if (!has_any)
    {
      lo = b_lo;
      hi = b_hi;
      has_any = true;
    }
    else
    {
      if (b_lo < lo)
      {
        lo = b_lo;
      }
      if (b_hi > hi)
      {
        hi = b_hi;
      }
    }
  }

  wave_peak_abs_ = peak_abs;

  float min_span = 0.5f;
  if (wave_metric_ == WaveformMetric::POWER_W)
  {
    min_span = 2.0f;
  }
  else if (wave_metric_ == WaveformMetric::VOLTAGE_V)
  {
    min_span = 1.0f;
  }

  if (!has_any)
  {
    wave_y_min_ = 0.0f;
    wave_y_max_ = min_span;
    return;
  }

  // Anchor bottom at 0 for non-negative signals so magnitudes are intuitive
  if (lo >= 0.0f && wave_metric_ != WaveformMetric::VOLTAGE_V)
  {
    lo = 0.0f;
  }

  float span = hi - lo;
  if (span < min_span)
  {
    const float pad = (min_span - span) * 0.5f;
    if (lo == 0.0f && wave_metric_ != WaveformMetric::VOLTAGE_V)
    {
      hi = lo + min_span;
    }
    else
    {
      lo -= pad;
      hi += pad;
    }
    span = hi - lo;
  }

  const float margin = span * 0.1f;
  wave_y_min_ =
      (lo == 0.0f && wave_metric_ != WaveformMetric::VOLTAGE_V) ? 0.0f : (lo - margin);
  wave_y_max_ = hi + margin;
}

bool UIManager::RenderActiveFrame()
{
  const ScreenMode mode = GetScreenMode();
  const UiPage page = GetCurrentPage();

  const uint16_t bg = (mode == ScreenMode::DIAGNOSTIC) ? palette::BLACK : palette::BG;
  return canvas_.RenderFrame(
      bg,
      [this, mode, page](StripCanvas& c)
      {
        if (mode == ScreenMode::DIAGNOSTIC)
        {
          DrawPageDiagnostic(c);
          return;
        }
        switch (page)
        {
          case UiPage::REALTIME_MAIN:
            DrawPageMain(c);
            break;
          case UiPage::ENERGY_RUNTIME:
            DrawPageEnergy(c);
            break;
          case UiPage::WAVEFORM:
            DrawPageWaveform(c);
            break;
          case UiPage::PROTECTION_SETTINGS:
            DrawPageProtection(c);
            break;
          case UiPage::NETWORK_INFO:
            DrawPageNetwork(c);
            break;
          default:
            DrawPageMain(c);
            break;
        }
      },
      [this](uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint8_t* pixels,
             size_t size)
      { return CheckDisplay(display_.WriteRect(x, y, w, h, pixels, size), y); });
}

void UIManager::DrawHeader(StripCanvas& c, const char* page_title) const
{
  c.FillRect(0, 0, 240, 19, palette::HEADER);
  c.DrawHLine(0, 19, 240, palette::BORDER);

  // State badge
  uint16_t badge_bg = palette::STATE_OFF;
  const char* badge_text = "OFF";
  switch (snap_.state)
  {
    case PowerState::ON:
      badge_bg = palette::STATE_ON;
      badge_text = "ON";
      break;
    case PowerState::FAULT_LATCHED:
      badge_bg = palette::STATE_FAULT;
      badge_text = "FAULT";
      break;
    case PowerState::BOOT_SELF_TEST:
      badge_bg = palette::STATE_BOOT;
      badge_text = "BOOT";
      break;
    default:
      badge_bg = palette::STATE_OFF;
      badge_text = "OFF";
      break;
  }
  c.DrawBadge(4, 3, 44, 13, badge_text, badge_bg, palette::WHITE);

  // Compact status icons (x = 54..106)
  int16_t icon_x = 54;
  if (snap_.fault.code != FaultCode::NONE || !snap_.sensor_online)
  {
    c.DrawIcon(icon_x, 4, font::IconId::WARNING, palette::STATE_FAULT);
    icon_x = static_cast<int16_t>(icon_x + 13);
  }
  c.DrawIcon(icon_x, 4, font::IconId::WIFI,
             net_.wifi_enabled ? palette::ACCENT : palette::DIM);
  icon_x = static_cast<int16_t>(icon_x + 13);

  uint16_t rem_color = palette::DIM;
  if (net_.remote.pairing_active)
  {
    rem_color = palette::STATE_WARN;
  }
  else if (snap_.remote_lease_active || net_.remote.link_alive)
  {
    rem_color = palette::PWR;
  }
  else if (net_.remote.paired)
  {
    rem_color = palette::MUTED;
  }
  c.DrawIcon(icon_x, 4, font::IconId::REMOTE, rem_color);
  icon_x = static_cast<int16_t>(icon_x + 13);

  c.DrawIcon(icon_x, 4, snap_.buzzer_muted ? font::IconId::MUTE : font::IconId::SOUND,
             snap_.buzzer_muted ? palette::STATE_WARN : palette::MUTED);

  // Page title
  c.DrawText(118, 6, page_title, palette::TEXT, 1u, FontStyle::SMALL_6X8);

  // 5-page dot indicator on right
  const uint8_t cur_page = current_page_.load(std::memory_order_acquire);
  int16_t dot_x = 194;
  for (uint8_t i = 0u; i < static_cast<uint8_t>(UiPage::COUNT); ++i)
  {
    const bool active = (i == cur_page);
    const int16_t dot_w = active ? 10 : 4;
    c.FillRoundRect(dot_x, 7, dot_w, 5, 2, active ? palette::ACCENT : palette::BORDER);
    dot_x = static_cast<int16_t>(dot_x + dot_w + 3);
  }
}

void UIManager::DrawPageMain(StripCanvas& c) const
{
  DrawHeader(c, "MAIN");

  char val_buf[24] = {};
  char aux_buf[40] = {};

  // Voltage card (y = 22..47)
  c.FillRoundRect(4, 22, 232, 26, 3, palette::PANEL);
  c.FillRect(4, 24, 3, 22, palette::VOLT);
  c.DrawText(11, 25, "BUS", palette::MUTED);
  c.DrawText(11, 36, (snap_.board_variant == BoardVariant::PRO_INA228) ? "PRO" : "NRM",
             palette::DIM);
  FormatVoltage(val_buf, sizeof(val_buf), snap_.sample.bus_voltage_v);
  c.DrawLargeNumberRight(212, 23, val_buf, palette::VOLT);
  c.DrawText(218, 28, "V", palette::VOLT, 1u, FontStyle::MEDIUM_8X16);

  // Current card (y = 51..76)
  c.FillRoundRect(4, 51, 232, 26, 3, palette::PANEL);
  c.FillRect(4, 53, 3, 22, palette::CURR);
  c.DrawText(11, 54, "CUR", palette::MUTED);
  const bool reverse_i =
      std::isfinite(snap_.sample.current_a) && snap_.sample.current_a < -0.005f;
  c.DrawText(11, 65, reverse_i ? "REV" : "FWD",
             reverse_i ? palette::STATE_WARN : palette::DIM);
  FormatCurrent(val_buf, sizeof(val_buf), snap_.sample.current_a);
  c.DrawLargeNumberRight(212, 52, val_buf, palette::CURR);
  c.DrawText(218, 57, "A", palette::CURR, 1u, FontStyle::MEDIUM_8X16);

  // Power card (y = 80..105)
  c.FillRoundRect(4, 80, 232, 26, 3, palette::PANEL);
  c.FillRect(4, 82, 3, 22, palette::PWR);
  c.DrawText(11, 83, "PWR", palette::MUTED);
  if (snap_.sample.has_die_temp && std::isfinite(snap_.sample.die_temp_c))
  {
    std::snprintf(aux_buf, sizeof(aux_buf), "%.0fC",
                  static_cast<double>(snap_.sample.die_temp_c));
    c.DrawText(11, 94, aux_buf, palette::DIM);
  }
  else
  {
    c.DrawText(11, 94, ToString(snap_.sample.source), palette::DIM);
  }
  FormatPower(val_buf, sizeof(val_buf), snap_.sample.power_w);
  c.DrawLargeNumberRight(212, 81, val_buf, palette::PWR);
  c.DrawText(218, 86, "W", palette::PWR, 1u, FontStyle::MEDIUM_8X16);

  // Bottom fault / telemetry footer (y = 109..132)
  if (snap_.state == PowerState::FAULT_LATCHED || snap_.fault.code != FaultCode::NONE)
  {
    c.FillRoundRect(4, 109, 232, 23, 3, palette::STATE_FAULT);
    c.DrawRect(4, 109, 232, 23, palette::WHITE, 1u);
    std::snprintf(aux_buf, sizeof(aux_buf), "FLT:%s", ShortFaultName(snap_.fault.code));
    c.DrawText(10, 112, aux_buf, palette::WHITE);
    if (snap_.fault.condition_cleared)
    {
      c.DrawText(10, 122, "CLEARED: CONFIRM LOCAL TO RESET", palette::YELLOW);
    }
    else
    {
      c.DrawText(10, 122, "CONDITION ACTIVE - OUTPUT LOCKED", palette::WHITE);
    }
    return;
  }

  c.FillRoundRect(4, 109, 232, 23, 3, palette::PANEL_ALT);
  c.DrawRect(4, 109, 232, 23, palette::BORDER, 1u);

  std::snprintf(aux_buf, sizeof(aux_buf), "SRC:%s  EP:%lu",
                ShortSourceName(snap_.last_control_source),
                static_cast<unsigned long>(snap_.enable_epoch));
  c.DrawText(10, 112, aux_buf, palette::TEXT);

  if (!snap_.sensor_online)
  {
    c.DrawTextRight(230, 112, "SENSOR OFFLINE", palette::STATE_FAULT);
  }
  else
  {
    const uint16_t age_col =
        (snap_.sample_age_ms > 150u) ? palette::STATE_WARN : palette::MUTED;
    std::snprintf(aux_buf, sizeof(aux_buf), "AGE:%lums",
                  static_cast<unsigned long>(snap_.sample_age_ms));
    c.DrawTextRight(230, 112, aux_buf, age_col);
  }

  if (snap_.remote_lease_active)
  {
    std::snprintf(
        aux_buf, sizeof(aux_buf), "LEASE:%lu.%lus",
        static_cast<unsigned long>(snap_.remote_lease_remaining_ms / 1000u),
        static_cast<unsigned long>((snap_.remote_lease_remaining_ms % 1000u) / 100u));
    c.DrawText(10, 122, aux_buf, palette::PWR);
  }
  else
  {
    c.DrawText(10, 122, "MID:OFF  HOLD1S:ON  L1S:ROT", palette::DIM);
  }

  std::snprintf(aux_buf, sizeof(aux_buf), "%.0fHz",
                static_cast<double>(snap_.energy.effective_sample_hz));
  c.DrawTextRight(230, 122, aux_buf, palette::ACCENT);
}

void UIManager::DrawPageEnergy(StripCanvas& c) const
{
  DrawHeader(c, "ENERGY");

  char buf[32] = {};

  // Charge (mAh) card
  c.FillRoundRect(4, 23, 114, 41, 3, palette::PANEL);
  c.FillRect(4, 25, 3, 37, palette::ENERGY);
  c.DrawText(11, 27, "CHARGE (mAh)", palette::MUTED);
  FormatEnergyValue(buf, sizeof(buf), snap_.energy.mah);
  c.DrawText(11, 41, buf, palette::ENERGY, 1u, FontStyle::MEDIUM_8X16);

  // Energy (mWh) card
  c.FillRoundRect(122, 23, 114, 41, 3, palette::PANEL);
  c.FillRect(122, 25, 3, 37, palette::PWR);
  c.DrawText(129, 27, "ENERGY (mWh)", palette::MUTED);
  FormatEnergyValue(buf, sizeof(buf), snap_.energy.mwh);
  c.DrawText(129, 41, buf, palette::PWR, 1u, FontStyle::MEDIUM_8X16);

  // Peak V / I / P panel
  c.FillRoundRect(4, 68, 232, 34, 3, palette::PANEL);
  c.DrawRect(4, 68, 232, 34, palette::BORDER, 1u);
  c.DrawVLine(81, 72, 26, palette::BORDER);
  c.DrawVLine(158, 72, 26, palette::BORDER);

  c.DrawText(10, 72, "PEAK V", palette::MUTED);
  std::snprintf(buf, sizeof(buf), "%.2fV",
                static_cast<double>(snap_.energy.peak_voltage_v));
  c.DrawText(10, 84, buf, palette::VOLT, 1u, FontStyle::SMALL_6X8);

  c.DrawText(87, 72, "PEAK I", palette::MUTED);
  std::snprintf(buf, sizeof(buf), "%.2fA",
                static_cast<double>(snap_.energy.peak_current_a));
  c.DrawText(87, 84, buf, palette::CURR, 1u, FontStyle::SMALL_6X8);

  c.DrawText(164, 72, "PEAK P", palette::MUTED);
  std::snprintf(buf, sizeof(buf), "%.1fW",
                static_cast<double>(snap_.energy.peak_power_w));
  c.DrawText(164, 84, buf, palette::PWR, 1u, FontStyle::SMALL_6X8);

  // Session runtime & sampling panel
  c.FillRoundRect(4, 106, 232, 26, 3, palette::PANEL_ALT);
  c.DrawRect(4, 106, 232, 26, palette::BORDER, 1u);

  char on_hms[16] = {};
  char act_hms[16] = {};
  FormatDurationHms(on_hms, sizeof(on_hms), snap_.on_duration_ms);
  FormatDurationHms(act_hms, sizeof(act_hms), snap_.energy.active_runtime_ms);
  std::snprintf(buf, sizeof(buf), "ON %s", on_hms);
  c.DrawText(10, 110, buf, palette::TEXT);
  std::snprintf(buf, sizeof(buf), "SES %s", act_hms);
  c.DrawTextRight(230, 110, buf, palette::MUTED);

  std::snprintf(buf, sizeof(buf), "N:%lu  %.1fHz",
                static_cast<unsigned long>(snap_.energy.valid_samples),
                static_cast<double>(snap_.energy.effective_sample_hz));
  c.DrawText(10, 121, buf, palette::ACCENT);
  c.DrawTextRight(230, 121, "DOUBLE TRAPZ", palette::DIM);
}

void UIManager::DrawPageWaveform(StripCanvas& c) const
{
  DrawHeader(c, "WAVE");

  const char* metric_tag = "I(A)";
  const char* unit = "A";
  float live_val = snap_.sample.current_a;
  uint16_t band_col = Color565(170, 128, 28);
  uint16_t peak_col = palette::CURR;

  if (wave_metric_ == WaveformMetric::POWER_W)
  {
    metric_tag = "P(W)";
    unit = "W";
    live_val = snap_.sample.power_w;
    band_col = Color565(32, 148, 92);
    peak_col = palette::PWR;
  }
  else if (wave_metric_ == WaveformMetric::VOLTAGE_V)
  {
    metric_tag = "V(V)";
    unit = "V";
    live_val = snap_.sample.bus_voltage_v;
    band_col = Color565(30, 122, 168);
    peak_col = palette::VOLT;
  }

  // Top waveform summary bar (y = 22..34)
  c.DrawBadge(4, 22, 34, 12, metric_tag, palette::PANEL_ALT, peak_col, peak_col, true);

  char buf[36] = {};
  if (std::isfinite(live_val))
  {
    std::snprintf(buf, sizeof(buf), "NOW:%.2f%s", static_cast<double>(live_val), unit);
  }
  else
  {
    std::snprintf(buf, sizeof(buf), "NOW:--%s", unit);
  }
  c.DrawText(44, 24, buf, peak_col);

  std::snprintf(buf, sizeof(buf), "PK:%.2f%s", static_cast<double>(wave_peak_abs_), unit);
  c.DrawTextRight(236, 24, buf, palette::TEXT);

  // Y-axis scale ticks (x = 2..34)
  FormatAxisTick(buf, sizeof(buf), wave_y_max_);
  c.DrawTextRight(34, 38, buf, palette::MUTED);
  FormatAxisTick(buf, sizeof(buf), (wave_y_min_ + wave_y_max_) * 0.5f);
  c.DrawTextRight(34, 73, buf, palette::DIM);
  FormatAxisTick(buf, sizeof(buf), wave_y_min_);
  c.DrawTextRight(34, 108, buf, palette::MUTED);

  // Plot frame (x = 37, y = 37, w = 199, h = 80)
  c.FillRect(37, 37, 199, 80, palette::PANEL);
  c.DrawRect(37, 37, 199, 80, palette::BORDER, 1u);
  c.DrawWaveformBand(38, 38, 197, 78, wave_samples_, wave_count_, wave_y_min_,
                     wave_y_max_, band_col, peak_col, palette::GRID, true);

  if (wave_count_ == 0u)
  {
    c.DrawText(88, 73, "WAITING SAMPLES", palette::DIM);
  }

  // Footer (y = 122..132)
  const uint32_t span_ms =
      static_cast<uint32_t>(wave_snap_.count) * wave_snap_.bucket_span_ms;
  std::snprintf(buf, sizeof(buf), "SPAN:%lu.%lus MIN/MAX",
                static_cast<unsigned long>(span_ms / 1000u),
                static_cast<unsigned long>((span_ms % 1000u) / 100u));
  c.DrawText(4, 122, buf, palette::MUTED);

  std::snprintf(buf, sizeof(buf), "%u/%u", static_cast<unsigned>(wave_count_),
                static_cast<unsigned>(WAVEFORM_BUCKET_COUNT));
  c.DrawTextRight(236, 122, buf, palette::DIM);
}

void UIManager::DrawPageProtection(StripCanvas& c) const
{
  DrawHeader(c, "LIMITS");

  const ProtectionConfig& p = settings_.protection;
  char buf[40] = {};

  // OVP card
  c.FillRoundRect(4, 23, 114, 25, 3, palette::PANEL);
  c.FillRect(4, 25, 3, 21, palette::VOLT);
  c.DrawText(11, 26, "OVP LIMIT", palette::MUTED);
  std::snprintf(buf, sizeof(buf), "%.1f V", static_cast<double>(p.ovp_limit_v));
  c.DrawTextRight(112, 36, buf, palette::VOLT);

  // UVP card
  c.FillRoundRect(122, 23, 114, 25, 3, palette::PANEL);
  c.FillRect(122, 25, 3, 21, p.uvp_enabled ? palette::ACCENT : palette::DIM);
  c.DrawText(129, 26, "UVP LIMIT", palette::MUTED);
  if (p.uvp_enabled && p.uvp_limit_v > 0.0f)
  {
    std::snprintf(buf, sizeof(buf), "%.1f V", static_cast<double>(p.uvp_limit_v));
    c.DrawTextRight(230, 36, buf, palette::ACCENT);
  }
  else
  {
    c.DrawTextRight(230, 36, "OFF", palette::DIM);
  }

  // OCP card
  c.FillRoundRect(4, 51, 114, 25, 3, palette::PANEL);
  c.FillRect(4, 53, 3, 21, palette::CURR);
  c.DrawText(11, 54, "OCP LIMIT", palette::MUTED);
  std::snprintf(buf, sizeof(buf), "%.1f A", static_cast<double>(p.ocp_limit_a));
  c.DrawTextRight(112, 64, buf, palette::CURR);

  // OTP card
  c.FillRoundRect(122, 51, 114, 25, 3, palette::PANEL);
  c.FillRect(122, 53, 3, 21, palette::STATE_WARN);
  c.DrawText(129, 54, "OTP DIE/EXT", palette::MUTED);
  std::snprintf(buf, sizeof(buf), "%.0f/%.0fC", static_cast<double>(p.otp_die_limit_c),
                static_cast<double>(p.otp_ext_limit_c));
  c.DrawTextRight(230, 64, buf, palette::STATE_WARN);

  // Local settings row: Buzzer Mute & Wi-Fi toggle status (y = 80..105)
  c.FillRoundRect(4, 80, 114, 25, 3, palette::PANEL_ALT);
  c.DrawText(10, 89, "BUZZER", palette::TEXT);
  c.DrawBadge(64, 86, 48, 13, snap_.buzzer_muted ? "MUTE" : "ON",
              snap_.buzzer_muted ? palette::STATE_WARN : palette::STATE_ON,
              palette::WHITE);

  c.FillRoundRect(122, 80, 114, 25, 3, palette::PANEL_ALT);
  c.DrawText(128, 89, "WI-FI", palette::TEXT);
  const char* wifi_badge = "OFF";
  uint16_t wifi_bg = palette::STATE_OFF;
  if (net_.wifi_enabled)
  {
    wifi_badge = (net_.mode == WifiMode::STA) ? "STA" : "AP";
    wifi_bg = palette::ACCENT;
  }
  c.DrawBadge(182, 86, 48, 13, wifi_badge, wifi_bg, palette::WHITE);

  // Bottom hint / fault-clear guidance (y = 109..132)
  if (snap_.state == PowerState::FAULT_LATCHED)
  {
    c.FillRoundRect(4, 109, 232, 23, 3, palette::STATE_FAULT);
    std::snprintf(buf, sizeof(buf), "FAULT: %s", ShortFaultName(snap_.fault.code));
    c.DrawText(10, 112, buf, palette::WHITE);
    c.DrawText(10, 122,
               snap_.fault.condition_cleared ? "PRESS LOCAL CONFIRM TO CLEAR"
                                             : "WAIT FOR FAULT CONDITION CLEAR",
               palette::YELLOW);
  }
  else
  {
    c.FillRoundRect(4, 109, 232, 23, 3, palette::PANEL_ALT);
    c.DrawRect(4, 109, 232, 23, palette::BORDER, 1u);
    std::snprintf(buf, sizeof(buf), "STALE:%lums  LEASE:%lums",
                  static_cast<unsigned long>(p.sensor_stale_timeout_ms),
                  static_cast<unsigned long>(p.remote_lease_timeout_ms));
    c.DrawText(10, 112, buf, palette::MUTED);
    std::snprintf(buf, sizeof(buf), "REM-EN:%s  REM-CLR:%s  ROT:%s",
                  settings_.allow_remote_enable ? "Y" : "N",
                  settings_.allow_remote_fault_clear ? "Y" : "N",
                  (active_rotation_ == DisplayRotation::DEG_270) ? "270" : "90");
    c.DrawText(10, 122, buf, palette::DIM);
  }
}

void UIManager::DrawPageNetwork(StripCanvas& c) const
{
  DrawHeader(c, "INFO");

  char buf[44] = {};

  // Card 1: Board & Sensor & UI FPS (y = 23..56)
  c.FillRoundRect(4, 23, 232, 33, 3, palette::PANEL);
  c.FillRect(4, 25, 3, 29, palette::VOLT);
  std::snprintf(buf, sizeof(buf), "BRD:%s  SNS:%s",
                (snap_.board_variant == BoardVariant::PRO_INA228) ? "PRO" : "NORMAL",
                ToString(snap_.sample.source));
  c.DrawText(11, 27, buf, palette::TEXT);
  std::snprintf(buf, sizeof(buf), "%.0fFPS", static_cast<double>(GetMeasuredFps()));
  c.DrawTextRight(230, 27, buf, palette::PWR);

  std::snprintf(buf, sizeof(buf), "EFF:%.1fHz  POLL:%.0fHz",
                static_cast<double>(snap_.energy.effective_sample_hz),
                static_cast<double>(snap_.energy.poll_hz));
  c.DrawText(11, 41, buf, palette::MUTED);
  c.DrawTextRight(230, 41, snap_.sensor_online ? "ONLINE" : "OFFLINE",
                  snap_.sensor_online ? palette::STATE_ON : palette::STATE_FAULT);

  // Card 2: Wi-Fi AP/STA & HTTP status (y = 60..94)
  c.FillRoundRect(4, 60, 232, 34, 3, palette::PANEL);
  c.FillRect(4, 62, 3, 30, net_.wifi_enabled ? palette::ACCENT : palette::DIM);
  std::snprintf(buf, sizeof(buf), "WIFI:%s %s",
                ToString(net_.wifi_enabled ? net_.mode : settings_.wifi_mode),
                net_.wifi_enabled
                    ? (net_.connected || net_.ap_running ? "[UP]" : "[INIT]")
                    : "[OFF]");
  c.DrawText(11, 64, buf, palette::TEXT);
  if (snap_.state != PowerState::FAULT_LATCHED)
    c.DrawText(116, 64, "R:1s", palette::ACCENT);
  c.DrawTextRight(230, 64, net_.http_running ? "HTTP:ON" : "HTTP:OFF",
                  net_.http_running ? palette::STATE_ON : palette::DIM);

  std::snprintf(buf, sizeof(buf), "IP:%s", net_.ip);
  c.DrawText(11, 79, buf, net_.wifi_enabled ? palette::VOLT : palette::DIM);
  std::snprintf(buf, sizeof(buf), "CH:%u C:%u", static_cast<unsigned>(net_.channel),
                static_cast<unsigned>(net_.sta_clients));
  c.DrawTextRight(230, 79, buf, palette::MUTED);

  // Card 3: ESP-NOW Remote & Lease (y = 98..132)
  c.FillRoundRect(4, 98, 232, 34, 3, palette::PANEL);
  const uint16_t rem_bar = net_.remote.pairing_active
                               ? palette::STATE_WARN
                               : (net_.remote.link_alive ? palette::PWR : palette::DIM);
  c.FillRect(4, 100, 3, 30, rem_bar);

  if (net_.remote.pairing_active)
  {
    c.DrawText(11, 102, "ESPNOW: PAIRING...", palette::STATE_WARN);
  }
  else if (net_.remote.paired)
  {
    std::snprintf(buf, sizeof(buf), "REM:%s %s", ToString(net_.remote.mode),
                  net_.remote.link_alive ? "[LINK]" : "[IDLE]");
    c.DrawText(11, 102, buf, palette::TEXT);
  }
  else
  {
    c.DrawText(11, 102, "ESPNOW: UNPAIRED", palette::MUTED);
  }

  if (snap_.remote_lease_active)
  {
    std::snprintf(buf, sizeof(buf), "LSE:%lums",
                  static_cast<unsigned long>(snap_.remote_lease_remaining_ms));
    c.DrawTextRight(230, 102, buf, palette::PWR);
  }
  else if (net_.remote.paired)
  {
    std::snprintf(buf, sizeof(buf), "RSSI:%ddB", static_cast<int>(net_.remote.last_rssi));
    c.DrawTextRight(230, 102, buf, palette::MUTED);
  }

  if (net_.remote.paired)
  {
    std::snprintf(buf, sizeof(buf), "PEER:%02X:%02X:%02X:%02X:%02X:%02X",
                  net_.remote.peer_mac[0], net_.remote.peer_mac[1],
                  net_.remote.peer_mac[2], net_.remote.peer_mac[3],
                  net_.remote.peer_mac[4], net_.remote.peer_mac[5]);
    c.DrawText(11, 117, buf, palette::MUTED);
  }
  else
  {
    std::snprintf(buf, sizeof(buf), "MAC:%s", net_.mac);
    c.DrawText(11, 117, buf, palette::DIM);
  }
}

void UIManager::DrawPageDiagnostic(StripCanvas& c) const
{
  const int16_t w = static_cast<int16_t>(c.Width());
  const int16_t h = static_cast<int16_t>(c.ScreenHeight());

  // 8 vertical SMPTE/RGB color bars
  static constexpr uint16_t BARS[8] = {
      palette::WHITE,   palette::YELLOW, palette::CYAN, palette::GREEN,
      palette::MAGENTA, palette::RED,    palette::BLUE, palette::BLACK,
  };
  for (int i = 0; i < 8; ++i)
  {
    const int16_t bx0 = static_cast<int16_t>((w * i) / 8);
    const int16_t bx1 = static_cast<int16_t>((w * (i + 1)) / 8);
    c.FillRect(bx0, 0, static_cast<int16_t>(bx1 - bx0), h, BARS[i]);
  }

  // Exact 1px outer viewport frame to verify ST7789 x/y offset alignment
  c.DrawRect(0, 0, w, h, palette::WHITE, 1u);

  // 4-corner L-shaped high-contrast offset markers (14 px arms, 2 px thick)
  // Top-Left (0, 0) - RED
  c.FillRect(0, 0, 14, 2, palette::RED);
  c.FillRect(0, 0, 2, 14, palette::RED);
  // Top-Right (w-1, 0) - GREEN
  c.FillRect(static_cast<int16_t>(w - 14), 0, 14, 2, palette::GREEN);
  c.FillRect(static_cast<int16_t>(w - 2), 0, 2, 14, palette::GREEN);
  // Bottom-Left (0, h-1) - BLUE
  c.FillRect(0, static_cast<int16_t>(h - 2), 14, 2, palette::BLUE);
  c.FillRect(0, static_cast<int16_t>(h - 14), 2, 14, palette::BLUE);
  // Bottom-Right (w-1, h-1) - YELLOW
  c.FillRect(static_cast<int16_t>(w - 14), static_cast<int16_t>(h - 2), 14, 2,
             palette::YELLOW);
  c.FillRect(static_cast<int16_t>(w - 2), static_cast<int16_t>(h - 14), 2, 14,
             palette::YELLOW);

  // Corner labels
  c.FillRect(4, 4, 34, 10, palette::BLACK);
  c.DrawText(6, 5, "0,0", palette::WHITE);
  c.FillRect(static_cast<int16_t>(w - 48), static_cast<int16_t>(h - 14), 44, 10,
             palette::BLACK);
  char corner_buf[16] = {};
  std::snprintf(corner_buf, sizeof(corner_buf), "%d,%d", static_cast<int>(w - 1),
                static_cast<int>(h - 1));
  c.DrawText(static_cast<int16_t>(w - 46), static_cast<int16_t>(h - 13), corner_buf,
             palette::YELLOW);

  // Center telemetry & FPS benchmark overlay
  c.FillRoundRect(26, 30, 188, 74, 4, palette::BG);
  c.DrawRect(26, 30, 188, 74, palette::WHITE, 1u);
  c.DrawText(36, 36, "ST7789 P1 DIAG / BENCH", palette::VOLT);

  char buf[40] = {};
  std::snprintf(buf, sizeof(buf), "ROT:%s  %dx%d",
                (active_rotation_ == DisplayRotation::DEG_270) ? "DEG_270" : "DEG_90",
                static_cast<int>(w), static_cast<int>(h));
  c.DrawText(36, 50, buf, palette::TEXT);

  std::snprintf(buf, sizeof(buf), "FPS:%5.1f  FRAME:%lums",
                static_cast<double>(GetMeasuredFps()),
                static_cast<unsigned long>(GetLastFrameTimeMs()));
  c.DrawText(36, 64, buf, palette::PWR);

  std::snprintf(buf, sizeof(buf), "STRIP:%ux%u (%uB)",
                static_cast<unsigned>(StripCanvas::SCREEN_WIDTH),
                static_cast<unsigned>(StripCanvas::STRIP_HEIGHT),
                static_cast<unsigned>(StripCanvas::BUFFER_BYTES));
  c.DrawText(36, 78, buf, palette::MUTED);

  c.DrawText(36, 92, "TAP KEY TO EXIT DIAG", palette::CURR);
}

}  // namespace power_meter::ui
