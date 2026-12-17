#include "input_buzzer.hpp"

namespace power_meter
{

InputBuzzer::InputBuzzer(const InputBuzzerConfig& config, const InputBuzzerHooks& hooks)
    : config_(config), hooks_(hooks)
{
  if (config_.debounce_ms == 0U)
  {
    config_.debounce_ms = 10U;
  }
  if (config_.long_press_ms < 200U)
  {
    config_.long_press_ms = 1000U;
  }
  if (config_.buzzer_duty_cycle <= 0.0f || config_.buzzer_duty_cycle > 1.0f)
  {
    config_.buzzer_duty_cycle = 0.5f;
  }
  ApplyBuzzerOutput(false, 0U);
}

void InputBuzzer::PostAlarm(const AlarmEvent& ev) noexcept
{
  if (ev.type == AlarmEventType::NONE)
  {
    return;
  }
  (void)alarm_queue_.Put(ev);
}

void InputBuzzer::SetMuted(bool muted) noexcept
{
  muted_.store(muted, std::memory_order_release);
}

bool InputBuzzer::IsStuckAtBoot(ButtonId id) const noexcept
{
  return buttons_[static_cast<size_t>(id)].stuck_at_boot;
}

void InputBuzzer::TickActiveLow(uint32_t now_ms, bool left_gpio_level,
                                bool mid_gpio_level, bool right_gpio_level)
{
  Tick(now_ms, !left_gpio_level, !mid_gpio_level, !right_gpio_level);
}

void InputBuzzer::Tick(uint32_t now_ms, bool left_pressed, bool mid_pressed,
                       bool right_pressed)
{
  const bool RAW[3] = {left_pressed, mid_pressed, right_pressed};

  if (!initialized_)
  {
    initialized_ = true;
    for (size_t i = 0; i < 3U; ++i)
    {
      buttons_[i].raw_last = RAW[i];
      buttons_[i].raw_change_ms = now_ms;
      buttons_[i].stable_pressed = RAW[i];
      // Any key already held at power-on must be released before taking effect.
      buttons_[i].stuck_at_boot = RAW[i];
      buttons_[i].long_fired = false;
      buttons_[i].suppress_enable_until_release = RAW[i];
      buttons_[i].press_start_ms = now_ms;
    }
  }
  else
  {
    UpdateButton(ButtonId::LEFT, RAW[0], now_ms);
    UpdateButton(ButtonId::MID, RAW[1], now_ms);
    UpdateButton(ButtonId::RIGHT, RAW[2], now_ms);
  }

  ProcessAlarmQueue(now_ms);
  TickBuzzer(now_ms);
}

void InputBuzzer::UpdateButton(ButtonId id, bool raw_pressed, uint32_t now_ms)
{
  ButtonState& b = buttons_[static_cast<size_t>(id)];

  if (raw_pressed != b.raw_last)
  {
    b.raw_last = raw_pressed;
    b.raw_change_ms = now_ms;
  }

  if (raw_pressed != b.stable_pressed &&
      (now_ms - b.raw_change_ms) >= config_.debounce_ms)
  {
    b.stable_pressed = raw_pressed;
    if (b.stable_pressed)
    {
      if (!b.stuck_at_boot)
      {
        b.press_start_ms = now_ms;
        b.long_fired = false;
        OnButtonPressed(id, now_ms);
      }
    }
    else
    {
      if (b.stuck_at_boot)
      {
        // Released cleanly after boot: arm button for normal use.
        b.stuck_at_boot = false;
        b.suppress_enable_until_release = false;
      }
      else
      {
        OnButtonReleased(id, now_ms);
        b.suppress_enable_until_release = false;
      }
    }
  }

  if (b.stable_pressed && !b.stuck_at_boot && !b.long_fired)
  {
    if ((now_ms - b.press_start_ms) >= config_.long_press_ms)
    {
      b.long_fired = true;
      OnButtonLongPress(id, now_ms);
    }
  }
}

void InputBuzzer::OnButtonPressed(ButtonId id, uint32_t now_ms)
{
  EmitUi(UiEventType::SKIP_SPLASH, now_ms);

  if (id == ButtonId::MID)
  {
    const PowerState CUR_STATE = (hooks_.get_power_state != nullptr)
                                     ? hooks_.get_power_state(hooks_.ctx)
                                     : PowerState::OFF;
    // If output was ON (or faulted/booting) when mid was pressed, do NOT allow
    // holding the same press past 1 s to turn output back ON.
    buttons_[static_cast<size_t>(ButtonId::MID)].suppress_enable_until_release =
        (CUR_STATE != PowerState::OFF);

    // Unconditional immediate emergency-off on middle button press.
    if (hooks_.on_emergency_off != nullptr)
    {
      hooks_.on_emergency_off(hooks_.ctx);
    }
    return;
  }

  PostAlarm({AlarmEventType::KEY_CLICK, now_ms});
}

void InputBuzzer::OnButtonLongPress(ButtonId id, uint32_t now_ms)
{
  switch (id)
  {
    case ButtonId::LEFT:
      EmitUi(UiEventType::ROTATE_TOGGLE, now_ms);
      PostAlarm({AlarmEventType::KEY_CLICK, now_ms});
      break;

    case ButtonId::MID:
    {
      ButtonState& mid = buttons_[static_cast<size_t>(ButtonId::MID)];
      if (!mid.suppress_enable_until_release && hooks_.on_enable_request != nullptr)
      {
        hooks_.on_enable_request(hooks_.ctx);
      }
      break;
    }

    case ButtonId::RIGHT:
    {
      const PowerState CUR_STATE = (hooks_.get_power_state != nullptr)
                                       ? hooks_.get_power_state(hooks_.ctx)
                                       : PowerState::OFF;
      if (CUR_STATE == PowerState::FAULT_LATCHED)
      {
        if (hooks_.on_fault_clear_confirm != nullptr)
        {
          hooks_.on_fault_clear_confirm(hooks_.ctx);
        }
      }
      else
      {
        EmitUi(UiEventType::LOCAL_CONFIRM, now_ms);
        PostAlarm({AlarmEventType::KEY_CLICK, now_ms});
      }
      break;
    }
  }
}

void InputBuzzer::OnButtonReleased(ButtonId id, uint32_t now_ms)
{
  const ButtonState& b = buttons_[static_cast<size_t>(id)];
  if (b.long_fired)
  {
    return;
  }

  if (id == ButtonId::LEFT)
  {
    EmitUi(UiEventType::PAGE_PREV, now_ms);
  }
  else if (id == ButtonId::RIGHT)
  {
    EmitUi(UiEventType::PAGE_NEXT, now_ms);
  }
}

void InputBuzzer::EmitUi(UiEventType type, uint32_t now_ms)
{
  if (hooks_.on_ui_event != nullptr)
  {
    UiEvent ev{};
    ev.type = type;
    ev.source = CommandSource::LOCAL_BUTTON;
    ev.timestamp_ms = now_ms;
    hooks_.on_ui_event(hooks_.ctx, ev);
  }
}

uint8_t InputBuzzer::PatternPriority(AlarmEventType type) noexcept
{
  switch (type)
  {
    case AlarmEventType::FAULT_ALARM:
      return 5U;
    case AlarmEventType::EMERGENCY_OFF:
      return 4U;
    case AlarmEventType::OUTPUT_ON:
    case AlarmEventType::OUTPUT_OFF:
    case AlarmEventType::FAULT_CLEARED:
    case AlarmEventType::REJECTED:
    case AlarmEventType::PAIR_OK:
      return 3U;
    case AlarmEventType::BOOT_OK:
      return 2U;
    case AlarmEventType::KEY_CLICK:
      return 1U;
    default:
      return 0U;
  }
}

void InputBuzzer::ProcessAlarmQueue(uint32_t now_ms)
{
  AlarmEvent ev{};
  while (alarm_queue_.Get(ev))
  {
    if (!buzzer_active_ ||
        PatternPriority(ev.type) >= PatternPriority(current_pattern_type_))
    {
      StartPattern(ev.type, now_ms);
    }
  }
}

void InputBuzzer::StartPattern(AlarmEventType type, uint32_t now_ms)
{
  pattern_len_ = 0U;
  pattern_idx_ = 0U;
  current_pattern_type_ = type;

  switch (type)
  {
    case AlarmEventType::KEY_CLICK:
      pattern_[0] = {2400U, 25U};
      pattern_len_ = 1U;
      break;
    case AlarmEventType::OUTPUT_ON:
      pattern_[0] = {1800U, 50U};
      pattern_[1] = {2600U, 70U};
      pattern_len_ = 2U;
      break;
    case AlarmEventType::OUTPUT_OFF:
      pattern_[0] = {1400U, 60U};
      pattern_len_ = 1U;
      break;
    case AlarmEventType::EMERGENCY_OFF:
      pattern_[0] = {3000U, 60U};
      pattern_[1] = {0U, 40U};
      pattern_[2] = {2200U, 80U};
      pattern_len_ = 3U;
      break;
    case AlarmEventType::FAULT_ALARM:
      pattern_[0] = {3200U, 120U};
      pattern_[1] = {0U, 80U};
      pattern_[2] = {3200U, 120U};
      pattern_[3] = {0U, 80U};
      pattern_[4] = {3200U, 160U};
      pattern_len_ = 5U;
      break;
    case AlarmEventType::FAULT_CLEARED:
      pattern_[0] = {2000U, 40U};
      pattern_[1] = {2800U, 60U};
      pattern_len_ = 2U;
      break;
    case AlarmEventType::REJECTED:
      pattern_[0] = {800U, 60U};
      pattern_[1] = {0U, 40U};
      pattern_[2] = {800U, 60U};
      pattern_len_ = 3U;
      break;
    case AlarmEventType::BOOT_OK:
      pattern_[0] = {1600U, 40U};
      pattern_[1] = {2400U, 50U};
      pattern_len_ = 2U;
      break;
    case AlarmEventType::PAIR_OK:
      pattern_[0] = {1800U, 40U};
      pattern_[1] = {2400U, 40U};
      pattern_[2] = {3200U, 70U};
      pattern_len_ = 3U;
      break;
    default:
      buzzer_active_ = false;
      ApplyBuzzerOutput(false, 0U);
      return;
  }

  buzzer_active_ = (pattern_len_ > 0U);
  step_start_ms_ = now_ms;
  if (buzzer_active_)
  {
    const ToneStep& s = pattern_[0];
    ApplyBuzzerOutput(s.freq_hz > 0U, s.freq_hz);
  }
}

void InputBuzzer::TickBuzzer(uint32_t now_ms)
{
  if (!buzzer_active_)
  {
    return;
  }

  while (buzzer_active_)
  {
    const ToneStep& cur = pattern_[pattern_idx_];
    if ((now_ms - step_start_ms_) < cur.duration_ms)
    {
      ApplyBuzzerOutput(cur.freq_hz > 0U, cur.freq_hz);
      break;
    }
    step_start_ms_ += cur.duration_ms;
    ++pattern_idx_;
    if (pattern_idx_ >= pattern_len_)
    {
      buzzer_active_ = false;
      current_pattern_type_ = AlarmEventType::NONE;
      ApplyBuzzerOutput(false, 0U);
      break;
    }
    const ToneStep& next = pattern_[pattern_idx_];
    ApplyBuzzerOutput(next.freq_hz > 0U, next.freq_hz);
  }
}

void InputBuzzer::ApplyBuzzerOutput(bool active, uint32_t freq_hz)
{
  const bool EFFECTIVE_ON =
      active && (freq_hz > 0U) && !muted_.load(std::memory_order_acquire);

  if (EFFECTIVE_ON == pwm_currently_on_ &&
      (!EFFECTIVE_ON || freq_hz == pwm_current_freq_))
  {
    return;
  }

  pwm_currently_on_ = EFFECTIVE_ON;
  pwm_current_freq_ = EFFECTIVE_ON ? freq_hz : 0U;

  if (hooks_.set_buzzer_pwm != nullptr)
  {
    hooks_.set_buzzer_pwm(hooks_.ctx, EFFECTIVE_ON, pwm_current_freq_,
                          EFFECTIVE_ON ? config_.buzzer_duty_cycle : 0.0f);
  }
}

}  // namespace power_meter
