#pragma once

#include <atomic>
#include <cstdint>

#include "app_types.hpp"

namespace power_meter
{

/**
 * @brief PowerControl 硬件与事件回调绑定 / Hardware and event hooks for PowerControl.
 */
struct PowerControlHooks
{
  void* ctx = nullptr;

  /// @brief 独占写入 GPIO10 负载输出使能 / Exclusively drive GPIO10 load switch.
  void (*write_output)(void* ctx, bool enabled) = nullptr;

  /// @brief 立即唤醒 PowerControl 任务（可从任意任务或回调调用）。
  ///        Immediately wake PowerControl task (safe from any thread or callback).
  void (*wake_control)(void* ctx) = nullptr;

  /// @brief 投递非阻塞蜂鸣器提示音事件 / Emit a non-blocking buzzer alarm event.
  void (*on_alarm)(void* ctx, const AlarmEvent& ev) = nullptr;

  /// @brief 投递高优先级界面中断事件（故障/急停打断动画）/ Emit UI interrupt event.
  void (*on_ui_event)(void* ctx, const UiEvent& ev) = nullptr;

  /// @brief 指令完成通知回调（用于同步等待）/ Completion callback for sync commands.
  void (*on_command_done)(void* ctx, int8_t completion_slot,
                          CommandResult result) = nullptr;
};

/**
 * @brief PowerControl 配置参数 / Startup configuration for PowerControl.
 */
struct PowerControlConfig
{
  BoardVariant board_variant = BoardVariant::NORMAL_INA226;
  ProtectionConfig protection{};
  uint32_t self_test_timeout_ms = 2000U;
  uint8_t self_test_required_samples = 1U;
  bool allow_remote_enable = true;
  bool allow_remote_fault_clear = false;
  bool remote_lease_required = false;
  bool buzzer_muted = false;
};

// The queue owns a cancelled slot until the consumer discards that exact command.
// A successful claim commits execution. Only then can the completion semaphore fire.
class CommandGate
{
 public:
  bool Reserve() noexcept { return Change(FREE, WAITING); }
  bool Cancel() noexcept { return Change(WAITING, CANCELLED); }
  void Release() noexcept { state_.store(FREE, std::memory_order_release); }
  bool Begin() noexcept
  {
    if (Change(WAITING, RUNNING))
    {
      return true;
    }
    // No completion will be posted for a cancelled command.
    (void)Change(CANCELLED, FREE);
    return false;
  }

 private:
  enum State : uint32_t
  {
    FREE,
    WAITING,
    RUNNING,
    CANCELLED
  };
  bool Change(State expected, State next) noexcept
  {
    return state_.compare_exchange_strong(expected, next, std::memory_order_acq_rel);
  }
  std::atomic<State> state_{FREE};
};

/**
 * @brief 最高优先级功率安全控制状态机（独占 GPIO10）。
 *        Highest-priority safety state machine and exclusive owner of GPIO10.
 *
 * 状态转移 / State transitions:
 * - BOOT_SELF_TEST -> OFF (after valid self-test samples, never auto-ON)
 * - OFF <-> ON (explicit enable/disable; OFF is unconditional and never rate-limited)
 * - Any state -> FAULT_LATCHED (on OCP/OVP/UVP/OTP/sensor offline/stale/lease timeout)
 * - FAULT_LATCHED -> OFF (only after fault condition cleared + local confirm)
 *
 * 严格约束 / Invariants:
 * - 永不在上电、清故障、重连、心跳或松开按键时自动开通。
 * - 任意关断/急停立即置位原子标志并递增 enable_epoch，作废队列中旧开通指令。
 * - 控制路径零阻塞 I/O、零 NVS 写入、零显示调用、零动态内存分配。
 */
class PowerControl
{
 public:
  explicit PowerControl(const PowerControlConfig& config,
                        const PowerControlHooks& hooks = PowerControlHooks{});

  /// @brief 无条件立即急停（原子标志 + 递增急停序号 + 即时唤醒），绝不阻塞。
  ///        Unconditional immediate emergency-off (wait-free, callable from any context).
  void RequestEmergencyOff(CommandSource source, uint32_t request_id = 0U) noexcept;

  /// @brief 异步入队控制指令；关断类指令同时触发原子急停路径。
  ///        Enqueue a command; OFF/EMERGENCY_OFF commands also arm atomic emergency-off.
  CommandResult EnqueueCommand(const ControlCommand& cmd, int8_t completion_slot = -1,
                               CommandGate* gate = nullptr) noexcept;

  /// @brief 由传感器适配层单生产者推入最新有效/无效样本。
  ///        Single-producer SPSC push of latest MeterSample + EnergyStats.
  bool PushSample(const MeterSample& sample, const EnergyStats& energy) noexcept;

  /// @brief 更新策略开关（仅影响远程开通/远程清故障权限，不改变当前输出状态）。
  ///        Update policy flags (never auto-enables output).
  void SetPolicy(bool allow_remote_enable, bool allow_remote_fault_clear) noexcept;

  /// @brief 执行一次完整控制周期（供 REALTIME 线程或确定性主机测试调用）。
  ///        Execute one control cycle (for REALTIME task or deterministic host tests).
  void Step(uint32_t now_ms);

  /// @brief 在当前步骤上下文中直接执行一条指令（供确定性单元测试使用）。
  ///        Execute a single command directly after emergency-off check (host testing).
  CommandResult ProcessCommandImmediate(const ControlCommand& cmd, uint32_t now_ms);

  /// @brief 无锁读取最新权威状态快照 / Lock-free read of authoritative PowerSnapshot.
  PowerSnapshot GetSnapshot() const noexcept;
  // Called once before starting the control task. Never restore output state.
  void RestoreMonitor(const MonitorSession& saved)
  {
    monitor_ = saved;
    monitor_.running = false;
    PublishSnapshot(0);
  }
  MonitorEvent GetMonitorEvent(MonitorInput input, uint32_t number) const noexcept;

  /// @brief 读取当前开通代次 / Read current atomic enable_epoch.
  uint32_t GetEnableEpoch() const noexcept
  {
    return enable_epoch_.load(std::memory_order_acquire);
  }

  /// @brief 读取当前状态机状态 / Read current PowerState (from published snapshot).
  PowerState GetState() const noexcept { return state_; }

  /// @brief 读取当前硬件输出权威状态 / Read authoritative output state.
  bool IsOutputEnabled() const noexcept { return output_enabled_; }

  /// @brief 读取当前故障锁存记录 / Read current fault record.
  FaultRecord GetFaultRecord() const noexcept { return fault_; }

  /// @brief 读取当前保护阈值配置 / Read active protection config.
  ProtectionConfig GetProtectionConfig() const noexcept { return protection_; }

 private:
  struct SamplePacket
  {
    MeterSample sample{};
    EnergyStats energy{};
  };

  struct QueuedCommand
  {
    ControlCommand cmd{};
    uint32_t captured_epoch = 0U;
    uint32_t captured_estop_seq = 0U;
    int8_t completion_slot = -1;
    CommandGate* gate = nullptr;
  };

  void ApplyHardwareOutput(bool enabled);
  void HandlePendingEmergencyOff(uint32_t now_ms);
  void ProcessSample(const SamplePacket& pkt, uint32_t now_ms);
  void EvaluateSampleProtections(uint32_t now_ms);
  void EvaluateTimeProtections(uint32_t now_ms);
  bool IsFaultConditionCleared(FaultCode code, uint32_t now_ms) const;
  bool HasAnyActiveHardFault(uint32_t now_ms, FaultCode& out_code, float& out_val,
                             float& out_limit) const;
  bool IsSensorFresh(uint32_t now_ms) const;
  bool IsRemoteLeaseAlive(uint32_t now_ms) const;
  void EnterFaultLatch(FaultCode code, float trigger_value, float threshold_value,
                       uint32_t now_ms);
  CommandResult ExecuteCommand(const ControlCommand& cmd, uint32_t captured_epoch,
                               uint32_t captured_estop_seq, bool check_capture,
                               uint32_t now_ms);
  void EmitAlarm(AlarmEventType type, uint32_t now_ms);
  void EmitUiInterrupt(uint32_t now_ms);
  void PublishSnapshot(uint32_t now_ms);

  PowerControlConfig config_{};
  PowerControlHooks hooks_{};
  ProtectionConfig protection_{};

  PowerState state_ = PowerState::BOOT_SELF_TEST;
  bool output_enabled_ = false;
  std::atomic<uint32_t> enable_epoch_{1U};

  // Wait-free emergency-off mailbox.
  std::atomic<bool> emergency_off_pending_{false};
  std::atomic<uint32_t> emergency_off_seq_{0U};
  std::atomic<uint8_t> emergency_off_source_{static_cast<uint8_t>(CommandSource::SYSTEM)};

  // Policy atomics (updated cleanly without blocking REALTIME task).
  std::atomic<bool> allow_remote_enable_{true};
  std::atomic<bool> allow_remote_fault_clear_{false};

  // Boot self-test tracking.
  bool boot_time_init_ = false;
  uint32_t boot_ms_ = 0U;
  uint8_t self_test_valid_count_ = 0U;

  // Timing & transition tracking.
  CommandSource last_control_source_ = CommandSource::SYSTEM;
  uint32_t last_transition_ms_ = 0U;
  bool has_last_enable_ = false;
  uint32_t last_enable_ms_ = 0U;
  uint32_t on_start_ms_ = 0U;
  uint32_t snapshot_seq_ = 0U;

  // Buzzer mute state (never clears FAULT_LATCHED).
  bool buzzer_muted_ = false;

  // Sensor state.
  MeterSample latest_sample_{};
  EnergyStats latest_energy_{};
  MonitorSession monitor_{};
  LatestSnapshot<MonitorEvent> history_[3][MONITOR_HISTORY_SIZE]{};
  uint32_t monitor_tick_ = 0;
  bool monitor_valid_ = false;
  void AdvanceMonitor(uint32_t time_ms, bool valid);
  void FinishMonitor();
  void CloseEvent(MonitorInput input, MonitorChannel& channel);
  void Observe(MonitorInput input, MonitorChannel& channel, float value, float limit);
  bool has_valid_sample_ = false;
  uint32_t last_valid_sample_ms_ = 0U;
  bool sensor_online_ = false;

  // Protection debounce timers.
  bool ocp_active_ = false;
  uint32_t ocp_start_ms_ = 0U;
  bool ovp_active_ = false;
  uint32_t ovp_start_ms_ = 0U;
  bool uvp_active_ = false;
  uint32_t uvp_start_ms_ = 0U;

  // Remote lease tracking.
  std::atomic<bool> remote_stop_pending_{false};
  bool remote_stop_asserted_ = false;
  bool remote_stop_latched_ = false;
  uint32_t remote_stop_ms_ = 0;
  void LatchRemoteStop(uint32_t now_ms);
  void ConfigureLease(bool required, bool reset_peer);
  bool remote_lease_required_ = false;
  bool has_remote_heartbeat_ = false;
  uint32_t last_remote_heartbeat_ms_ = 0U;

  // Fault latch state.
  FaultRecord fault_{};

  // Lock-free inter-task queues and snapshot.
  SpscRing<SamplePacket, 16U> sample_queue_{};
  AtomicSlotQueue<QueuedCommand, 16U> cmd_queue_{};
  LatestSnapshot<PowerSnapshot> snapshot_{};
};

}  // namespace power_meter
