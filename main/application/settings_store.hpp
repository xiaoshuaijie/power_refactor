#pragma once

#include <cstddef>
#include <cstdint>

#include "app_types.hpp"

namespace power_meter
{

/**
 * @brief 持久化底层键值块读写接口（供 ESP32 NVS / LibXR::Database 或主机内存桩实现）。
 *        Storage backend interface for blob persistence (ESP32 NVS / LibXR::Database or
 *        host in-memory mock).
 */
class ISettingsBackend
{
 public:
  virtual ~ISettingsBackend() = default;

  /// @brief 读取定长二进制块；不存在或长度不匹配返回 false。
  ///        Read fixed-size blob; returns false if missing or size mismatches.
  virtual bool ReadBlob(const char* key, void* dst, size_t len) = 0;

  /// @brief 原子写入定长二进制块 / Atomically write fixed-size blob.
  virtual bool WriteBlob(const char* key, const void* src, size_t len) = 0;
};

/**
 * @brief 磁盘/NVS 持久化记录（带魔数、版本、负载尺寸与 IEEE CRC32）。
 *        Persisted record envelope with magic, schema version, size, and CRC32.
 */
struct StoredSettingsRecord
{
  uint32_t magic = 0U;
  uint32_t schema_version = 0U;
  uint32_t payload_size = 0U;
  SettingsData data{};
  uint32_t crc32 = 0U;
};

/**
 * @brief SettingsStore 配置参数 / Configuration for SettingsStore.
 */
struct SettingsStoreConfig
{
  BoardVariant board_variant = BoardVariant::NORMAL_INA226;
  const char* key_name = "cfg_v1";
  uint32_t min_save_interval_ms = 2000U;
};

/**
 * @brief 带版本校验、板型校验、CRC32 保护与写入限频的持久化设置管理器。
 *        Versioned, board-checked, CRC32-protected settings store with write
 *        rate-limiting and automatic safe-default fallback.
 *
 * @note 绝不持久化负载开通状态（SettingsData 不包含输出使能字段）。
 *       Never persists load output ON state.
 */
class SettingsStore
{
 public:
  static constexpr uint32_t RECORD_MAGIC = 0x504D4346U;  // "PMCF"

  SettingsStore(ISettingsBackend& backend, const SettingsStoreConfig& config);

  /// @brief 从底层存储加载并校验记录；若缺失、损坏、版本或板型不符则回退安全默认值。
  ///        Load and validate record from backend; falls back to safe defaults on error.
  /// @return true 表示成功加载有效持久化记录；false 表示回退到了安全默认值。
  bool Load();

  /// @brief 获取当前生效设置 / Get current active settings.
  const SettingsData& Get() const noexcept { return current_; }

  /// @brief
  /// 校验并更新内存设置；若满足写入限频间隔且内容有变更则立即提交，否则标记脏延后写。
  ///        Validate and update settings; writes immediately if rate limit allows and
  ///        data changed, otherwise marks dirty for deferred FlushIfDue().
  /// @return true 表示设置合法并已接纳（可能立即写或延后写）；false
  /// 表示参数非法或写失败。
  bool UpdateAndScheduleSave(const SettingsData& next, uint32_t now_ms);

  /// @brief 检查是否有待写入的脏配置且已过限频窗口，到期则提交到存储。
  ///        Commit pending dirty settings once min_save_interval_ms has elapsed.
  bool FlushIfDue(uint32_t now_ms);

  /// @brief 绕过限频立即提交当前配置（用于恢复出厂或配对提交等关键操作）。
  ///        Force immediate persistence bypassing rate limiting.
  bool ForceSave(uint32_t now_ms);

  /// @brief 恢复当前板型的安全默认配置并立即提交 / Reset to board defaults and save.
  bool ResetToDefaults(uint32_t now_ms);

  /// @brief 是否存在尚未落盘的变更 / Whether unsaved changes are pending.
  bool IsDirty() const noexcept { return dirty_; }

  /// @brief 上次 Load() 是否使用了安全默认值 / Whether Load() fell back to defaults.
  bool UsedDefaultsOnLoad() const noexcept { return used_defaults_on_load_; }

  /// @brief 累计实际写入底层存储的次数（便于磨损监控与测试）。
  ///        Count of actual backend writes performed.
  uint32_t WriteCount() const noexcept { return write_count_; }

  /// @brief 计算 IEEE 802.3 CRC32 校验和 / Compute IEEE 802.3 CRC32 checksum.
  static uint32_t ComputeCrc32(const void* data, size_t len) noexcept;

  /// @brief 规范化 SettingsData（清零所有结构体填充字节，保证 CRC 与 memcmp 确定性）。
  ///        Canonicalize SettingsData with zeroed padding for deterministic CRC/memcmp.
  static SettingsData Canonicalize(const SettingsData& in) noexcept;

  /// @brief 构造完整的持久化记录（含 CRC32）/ Build a complete persisted record.
  static StoredSettingsRecord BuildRecord(const SettingsData& data) noexcept;

  /// @brief 校验持久化记录完整性与板型匹配 / Validate record magic, version, CRC, board.
  static bool ValidateRecord(const StoredSettingsRecord& rec,
                             BoardVariant expected_board) noexcept;

 private:
  bool CommitNow(uint32_t now_ms);

  ISettingsBackend& backend_;
  SettingsStoreConfig config_{};
  SettingsData current_{};
  SettingsData last_persisted_{};
  bool has_persisted_ = false;
  bool dirty_ = false;
  bool used_defaults_on_load_ = true;
  uint32_t last_save_ms_ = 0U;
  uint32_t write_count_ = 0U;
};

}  // namespace power_meter
