#pragma once

#include <atomic>
#include <cstdint>

#include "app_types.hpp"

namespace power_meter
{

/**
 * @brief 按键索引 / Physical button indices.
 */
enum class ButtonId : uint8_t
{
  LEFT = 0,   ///< 左键（GPIO9，低有效）/ Left button (GPIO9, active-low)
  MID = 1,    ///< 中键（GPIO21，低有效）/ Middle button (GPIO21, active-low)
  RIGHT = 2,  ///< 右键（GPIO20，低有效）/ Right button (GPIO20, active-low)
};

/**
 * @brief InputBuzzer 配置参数 / Timing configuration for InputBuzzer.
 */
struct InputBuzzerConfig
{
  uint32_t debounce_ms = 10U;      ///< 去抖确认时间 (ms)
  uint32_t long_press_ms = 1000U;  ///< 长按触发时间 (ms)
  float buzzer_duty_cycle = 0.5f;  ///< 蜂鸣器 PWM 占空比 (0.0 - 1.0)
};

/**
 * @brief InputBuzzer 外部动作回调 / External action hooks for InputBuzzer.
 */
struct InputBuzzerHooks
{
  void* ctx = nullptr;

  /// @brief 查询当前输出与故障状态，用于防误开通与故障清除手势区分。
  ///        Query current PowerState (used to suppress re-enable after mid E-stop
  ///        and route right long-press to fault clear vs local confirm).
  PowerState (*get_power_state)(void* ctx) = nullptr;

  /// @brief 中键按下即刻触发无条件原子急停并唤醒 PowerControl。
  ///        Immediate atomic emergency-off on middle button press.
  void (*on_emergency_off)(void* ctx) = nullptr;

  /// @brief 中键长按 1 s 发起开通请求 / Request output ON on 1 s middle long-press.
  void (*on_enable_request)(void* ctx) = nullptr;

  /// @brief 右键长按 1 s 发起独立故障清除本机确认 / Separate fault-clear local confirm.
  void (*on_fault_clear_confirm)(void* ctx) = nullptr;

  /// @brief 向 UIManager 投递按键/旋屏/跳过动画/本机确认事件 / Emit UI event.
  void (*on_ui_event)(void* ctx, const UiEvent& ev) = nullptr;

  /// @brief 驱动无源蜂鸣器 PWM（active=false 表示关闭输出）。
  ///        Drive passive buzzer PWM (active=false disables PWM).
  void (*set_buzzer_pwm)(void* ctx, bool active, uint32_t freq_hz, float duty) = nullptr;
};

/**
 * @brief 按键去抖、上电防卡键、手势识别与非阻塞 PWM 蜂鸣器状态机。
 *        3-button debouncer, power-on stuck-key guard, gesture decoder, and
 *        non-blocking PWM buzzer pattern engine.
 *
 * 手势映射 / Gesture mapping:
 * - 左键短按 / Left short press:   PAGE_PREV (and SKIP_SPLASH)
 * - 左键长按 1 s / Left 1 s hold:  ROTATE_TOGGLE (DEG_90 <-> DEG_270)
 * - 中键按下 / Mid press edge:     立即触发 on_emergency_off()（无条件关断）
 * - 中键长按 1 s / Mid 1 s hold:   仅当按下时为 OFF 且未卡键时发起 on_enable_request()
 * - 右键短按 / Right short press:  PAGE_NEXT (and SKIP_SPLASH)
 * - 右键长按 1 s / Right 1 s hold: 故障锁存时触发 on_fault_clear_confirm()，
 *                                  否则触发 UI LOCAL_CONFIRM（不与开通合并）
 */
class InputBuzzer
{
 public:
  explicit InputBuzzer(const InputBuzzerConfig& config = InputBuzzerConfig{},
                       const InputBuzzerHooks& hooks = InputBuzzerHooks{});

  /// @brief 投递非阻塞蜂鸣器提示音事件（多生产者线程安全）。
  ///        Enqueue a non-blocking buzzer alarm event (thread-safe).
  void PostAlarm(const AlarmEvent& ev) noexcept;

  /// @brief 设置蜂鸣器静音状态（静音仅关闭蜂鸣器，不影响状态机与故障锁存）。
  ///        Publish mute intent. Only the owner tick drives the PWM output.
  void SetMuted(bool muted) noexcept;

  /// @brief 读取当前蜂鸣器静音状态 / Read buzzer mute state.
  bool IsMuted() const noexcept { return muted_.load(std::memory_order_acquire); }

  /// @brief 查询某个按键是否仍处于上电防卡键锁定中。
  ///        Check whether a button is still locked by the power-on stuck-key guard.
  bool IsStuckAtBoot(ButtonId id) const noexcept;

  /// @brief 查询蜂鸣器当前是否正在播放提示音 / Check if buzzer pattern is active.
  bool IsBuzzerPlaying() const noexcept { return buzzer_active_; }

  /// @brief 周期性步进（推荐 10 ms 节拍），传入三个按键的逻辑按下状态（true=按下）。
  ///        Periodic step (10 ms recommended) with active-high logical pressed states.
  void Tick(uint32_t now_ms, bool left_pressed, bool mid_pressed, bool right_pressed);

  /// @brief 便捷重载：直接传入低有效 GPIO 电平（false=按下，true=松开）。
  ///        Convenience overload accepting raw active-low GPIO levels.
  void TickActiveLow(uint32_t now_ms, bool left_gpio_level, bool mid_gpio_level,
                     bool right_gpio_level);

 private:
  struct ToneStep
  {
    uint32_t freq_hz = 0U;
    uint32_t duration_ms = 0U;
  };

  struct ButtonState
  {
    bool raw_last = false;
    uint32_t raw_change_ms = 0U;
    bool stable_pressed = false;
    bool stuck_at_boot = false;
    bool long_fired = false;
    bool suppress_enable_until_release = false;
    uint32_t press_start_ms = 0U;
  };

  void UpdateButton(ButtonId id, bool raw_pressed, uint32_t now_ms);
  void OnButtonPressed(ButtonId id, uint32_t now_ms);
  void OnButtonLongPress(ButtonId id, uint32_t now_ms);
  void OnButtonReleased(ButtonId id, uint32_t now_ms);
  void EmitUi(UiEventType type, uint32_t now_ms);

  void ProcessAlarmQueue(uint32_t now_ms);
  void StartPattern(AlarmEventType type, uint32_t now_ms);
  void TickBuzzer(uint32_t now_ms);
  void ApplyBuzzerOutput(bool active, uint32_t freq_hz);
  static uint8_t PatternPriority(AlarmEventType type) noexcept;

  InputBuzzerConfig config_{};
  InputBuzzerHooks hooks_{};

  bool initialized_ = false;
  ButtonState buttons_[3] = {};

  std::atomic<bool> muted_{false};
  AtomicSlotQueue<AlarmEvent, 16U> alarm_queue_{};

  static constexpr size_t MAX_PATTERN_STEPS = 6U;
  ToneStep pattern_[MAX_PATTERN_STEPS] = {};
  size_t pattern_len_ = 0U;
  size_t pattern_idx_ = 0U;
  uint32_t step_start_ms_ = 0U;
  AlarmEventType current_pattern_type_ = AlarmEventType::NONE;
  bool buzzer_active_ = false;
  bool pwm_currently_on_ = false;
  uint32_t pwm_current_freq_ = 0U;
};

}  // namespace power_meter
