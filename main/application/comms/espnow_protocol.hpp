#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

#if defined(_MSC_VER)
#define PM_ESPNOW_PACKED_BEGIN __pragma(pack(push, 1))
#define PM_ESPNOW_PACKED_END __pragma(pack(pop))
#define PM_ESPNOW_PACKED
#elif defined(__clang__) || defined(__GNUC__)
#define PM_ESPNOW_PACKED_BEGIN _Pragma("pack(push, 1)")
#define PM_ESPNOW_PACKED_END _Pragma("pack(pop)")
#define PM_ESPNOW_PACKED __attribute__((packed))
#else
#define PM_ESPNOW_PACKED_BEGIN
#define PM_ESPNOW_PACKED_END
#define PM_ESPNOW_PACKED
#endif

namespace power_meter::espnow
{

/// @brief 协议帧魔数 ('P', 'M') / Protocol frame magic number ('P', 'M').
inline constexpr uint16_t kMagic = 0x504Du;

/// @brief 当前协议版本 / Current ESP-NOW protocol version.
inline constexpr uint8_t kProtocolVersion = 1u;

/// @brief 帧载荷最大字节数 / Maximum payload size in bytes.
inline constexpr size_t kMaxPayloadBytes = 32u;

/// @brief ESP-NOW 加密密钥长度 / ESP-NOW Local Master Key length in bytes.
inline constexpr size_t kLmkSize = 16u;

/// @brief 帧标志位 / Frame header flag bits.
inline constexpr uint8_t kFlagEncrypted = 1u << 0u;
inline constexpr uint8_t kFlagAckRequested = 1u << 1u;

/// @brief 消息类型 / Protocol message type.
enum class MsgType : uint8_t
{
  PAIR_REQ = 0x01u,
  PAIR_ACK = 0x02u,
  CMD_OUTPUT = 0x03u,
  HEARTBEAT = 0x04u,
  ESTOP = 0x05u,
  STATUS_ACK = 0x06u,
};

/// @brief 遥控器工作角色 / Remote controller operating role.
enum class RemoteRole : uint8_t
{
  UNKNOWN = 0x00u,
  PORTABLE_BUTTON = 0x01u,
  ALWAYS_ON_ESTOP = 0x02u,
};

/// @brief 配对应答状态 / Pairing acknowledgement status.
enum class PairStatus : uint8_t
{
  ACCEPTED = 0x00u,
  REJECTED_NOT_PAIRING = 0x01u,
  REJECTED_INVALID = 0x02u,
};

/// @brief 输出命令动作 / Output control action.
enum class OutputAction : uint8_t
{
  OFF = 0x00u,
  ON = 0x01u,
  QUERY = 0x02u,
};

/// @brief 急停原因 / Emergency-stop trigger reason.
enum class EstopReason : uint8_t
{
  BUTTON_PRESS = 0x00u,
  REMOTE_FAULT = 0x01u,
  BATTERY_CRITICAL = 0x02u,
};

/// @brief 编解码校验结果 / Frame encode/decode status code.
enum class DecodeError : uint8_t
{
  OK = 0u,
  INVALID_LENGTH = 1u,
  INVALID_MAGIC = 2u,
  UNSUPPORTED_VERSION = 3u,
  INVALID_MSG_TYPE = 4u,
  PAYLOAD_LENGTH_MISMATCH = 5u,
  CRC_MISMATCH = 6u,
  BUFFER_TOO_SMALL = 7u,
};

/// @brief 重放保护校验结果 / Replay-window validation result.
enum class ReplayResult : uint8_t
{
  OK = 0u,
  NOT_INITIALIZED = 1u,
  SESSION_MISMATCH = 2u,
  INVALID_SEQ = 3u,
  REPLAY_DUPLICATE = 4u,
  REPLAY_OUT_OF_ORDER = 5u,
  SEQ_JUMP_TOO_LARGE = 6u,
};

PM_ESPNOW_PACKED_BEGIN

/// @brief 固定长度协议帧头（16 字节） / Fixed-width protocol frame header (16 bytes).
struct PM_ESPNOW_PACKED FrameHeader
{
  uint16_t magic = kMagic;
  uint8_t protocol_version = kProtocolVersion;
  uint8_t msg_type = 0u;
  uint8_t flags = 0u;
  uint8_t payload_len = 0u;
  uint16_t reserved = 0u;
  uint32_t session_id = 0u;
  uint32_t seq = 0u;
};

/// @brief 配对请求载荷（20 字节） / Pairing request payload (20 bytes).
struct PM_ESPNOW_PACKED PairReqPayload
{
  uint8_t role = static_cast<uint8_t>(RemoteRole::PORTABLE_BUTTON);
  uint8_t wifi_channel = 1u;
  uint16_t lease_timeout_ms = 0u;
  uint8_t lmk[kLmkSize] = {};
};

/// @brief 配对应答载荷（24 字节） / Pairing acknowledgement payload (24 bytes).
struct PM_ESPNOW_PACKED PairAckPayload
{
  uint8_t status = static_cast<uint8_t>(PairStatus::REJECTED_NOT_PAIRING);
  uint8_t wifi_channel = 1u;
  uint16_t lease_timeout_ms = 0u;
  uint32_t assigned_session_id = 0u;
  uint8_t lmk[kLmkSize] = {};
};

/// @brief 输出控制命令载荷（8 字节） / Output control command payload (8 bytes).
/// @note enabled=1 表示请求开通，enabled=0 表示请求关断，全系统语义一致。
struct PM_ESPNOW_PACKED CmdOutputPayload
{
  uint8_t enabled = 0u;
  uint8_t action = static_cast<uint8_t>(OutputAction::OFF);
  uint16_t flags = 0u;
  uint32_t request_id = 0u;
};

/// @brief 租约心跳载荷（12 字节） / Lease heartbeat payload (12 bytes).
struct PM_ESPNOW_PACKED HeartbeatPayload
{
  uint8_t role = static_cast<uint8_t>(RemoteRole::ALWAYS_ON_ESTOP);
  uint8_t estop_asserted = 0u;
  uint16_t battery_mv = 0u;
  uint32_t uptime_ms = 0u;
  uint32_t lease_ms = 0u;
};

/// @brief 急停通知载荷（8 字节） / Emergency-stop payload (8 bytes).
struct PM_ESPNOW_PACKED EstopPayload
{
  uint8_t reason = static_cast<uint8_t>(EstopReason::BUTTON_PRESS);
  uint8_t latched = 1u;
  uint16_t reserved = 0u;
  uint32_t request_id = 0u;
};

/// @brief 主机状态回执载荷（24 字节） / Host authoritative status receipt (24 bytes).
struct PM_ESPNOW_PACKED StatusAckPayload
{
  uint8_t output_enabled = 0u;
  uint8_t power_state = 0u;
  uint8_t fault_code = 0u;
  uint8_t cmd_result = 0u;
  uint32_t ack_seq = 0u;
  uint32_t request_id = 0u;
  int32_t voltage_mv = 0;
  int32_t current_ma = 0;
  int32_t power_mw = 0;
};

/// @brief 固定长度 ESP-NOW v1 线缆帧（52 字节） / Fixed-width wire frame (52 bytes).
struct PM_ESPNOW_PACKED Frame
{
  FrameHeader header = {};
  uint8_t payload[kMaxPayloadBytes] = {};
  uint32_t crc32 = 0u;
};

PM_ESPNOW_PACKED_END

static_assert(sizeof(FrameHeader) == 16u, "FrameHeader must be 16 bytes");
static_assert(sizeof(PairReqPayload) == 20u, "PairReqPayload must be 20 bytes");
static_assert(sizeof(PairAckPayload) == 24u, "PairAckPayload must be 24 bytes");
static_assert(sizeof(CmdOutputPayload) == 8u, "CmdOutputPayload must be 8 bytes");
static_assert(sizeof(HeartbeatPayload) == 12u, "HeartbeatPayload must be 12 bytes");
static_assert(sizeof(EstopPayload) == 8u, "EstopPayload must be 8 bytes");
static_assert(sizeof(StatusAckPayload) == 24u, "StatusAckPayload must be 24 bytes");
static_assert(sizeof(Frame) == 52u, "ESP-NOW v1 wire Frame must be 52 bytes");
static_assert(std::is_trivially_copyable_v<Frame>, "Frame must be trivially copyable");

/// @brief 线缆帧固定字节长度 / Fixed wire frame length in bytes.
inline constexpr size_t kWireFrameSize = sizeof(Frame);

/// @brief CRC 覆盖的前缀长度（帧头 + 定长载荷区） / Byte count covered by CRC32.
inline constexpr size_t kCrcCoverageBytes = sizeof(FrameHeader) + kMaxPayloadBytes;

static_assert(kCrcCoverageBytes == 48u, "CRC32 covers header + 32-byte payload");

/// @brief 校验消息类型是否有效 / Check whether raw message type is defined.
[[nodiscard]] inline constexpr bool IsValidMsgType(uint8_t raw_type) noexcept
{
  switch (static_cast<MsgType>(raw_type))
  {
    case MsgType::PAIR_REQ:
    case MsgType::PAIR_ACK:
    case MsgType::CMD_OUTPUT:
    case MsgType::HEARTBEAT:
    case MsgType::ESTOP:
    case MsgType::STATUS_ACK:
      return true;
    default:
      return false;
  }
}

/// @brief 返回各消息类型对应的固定载荷长度 / Return expected payload size for msg_type.
[[nodiscard]] inline constexpr uint8_t ExpectedPayloadSize(MsgType type) noexcept
{
  switch (type)
  {
    case MsgType::PAIR_REQ:
      return static_cast<uint8_t>(sizeof(PairReqPayload));
    case MsgType::PAIR_ACK:
      return static_cast<uint8_t>(sizeof(PairAckPayload));
    case MsgType::CMD_OUTPUT:
      return static_cast<uint8_t>(sizeof(CmdOutputPayload));
    case MsgType::HEARTBEAT:
      return static_cast<uint8_t>(sizeof(HeartbeatPayload));
    case MsgType::ESTOP:
      return static_cast<uint8_t>(sizeof(EstopPayload));
    case MsgType::STATUS_ACK:
      return static_cast<uint8_t>(sizeof(StatusAckPayload));
    default:
      return 0u;
  }
}

/// @brief 计算 IEEE 802.3 CRC32（多项式 0xEDB88320） / Compute IEEE 802.3 CRC32.
[[nodiscard]] inline uint32_t ComputeCrc32(const uint8_t* data, size_t len) noexcept
{
  uint32_t crc = 0xFFFFFFFFu;
  if (data == nullptr)
  {
    return 0u;
  }
  for (size_t i = 0; i < len; ++i)
  {
    crc ^= static_cast<uint32_t>(data[i]);
    for (uint8_t bit = 0; bit < 8u; ++bit)
    {
      const uint32_t mask = static_cast<uint32_t>(-(static_cast<int32_t>(crc & 1u)));
      crc = (crc >> 1u) ^ (0xEDB88320u & mask);
    }
  }
  return ~crc;
}

/// @brief 填充校验和并构造完整帧 / Finalize frame header and compute CRC32.
template <typename PayloadT>
[[nodiscard]] inline Frame MakeFrame(MsgType type, uint32_t session_id, uint32_t seq,
                                     const PayloadT& payload_data,
                                     uint8_t flags = 0u) noexcept
{
  static_assert(std::is_trivially_copyable_v<PayloadT>,
                "PayloadT must be trivially copyable");
  static_assert(sizeof(PayloadT) <= kMaxPayloadBytes,
                "PayloadT exceeds kMaxPayloadBytes");

  Frame frame{};
  frame.header.magic = kMagic;
  frame.header.protocol_version = kProtocolVersion;
  frame.header.msg_type = static_cast<uint8_t>(type);
  frame.header.flags = flags;
  frame.header.payload_len = static_cast<uint8_t>(sizeof(PayloadT));
  frame.header.reserved = 0u;
  frame.header.session_id = session_id;
  frame.header.seq = seq;

  std::memset(frame.payload, 0, sizeof(frame.payload));
  std::memcpy(frame.payload, &payload_data, sizeof(PayloadT));

  uint8_t raw[kCrcCoverageBytes] = {};
  std::memcpy(raw, &frame, kCrcCoverageBytes);
  frame.crc32 = ComputeCrc32(raw, kCrcCoverageBytes);
  return frame;
}

/// @brief 构造配对请求帧 / Build a PAIR_REQ frame.
[[nodiscard]] inline Frame BuildPairReq(uint32_t seq, const PairReqPayload& payload,
                                        uint8_t flags = kFlagAckRequested) noexcept
{
  return MakeFrame(MsgType::PAIR_REQ, 0u, seq, payload, flags);
}

/// @brief 构造配对应答帧 / Build a PAIR_ACK frame.
[[nodiscard]] inline Frame BuildPairAck(uint32_t session_id, uint32_t seq,
                                        const PairAckPayload& payload,
                                        uint8_t flags = 0u) noexcept
{
  return MakeFrame(MsgType::PAIR_ACK, session_id, seq, payload, flags);
}

/// @brief 构造输出控制命令帧 / Build a CMD_OUTPUT frame.
[[nodiscard]] inline Frame BuildCmdOutput(uint32_t session_id, uint32_t seq,
                                          const CmdOutputPayload& payload,
                                          uint8_t flags = kFlagEncrypted |
                                                          kFlagAckRequested) noexcept
{
  return MakeFrame(MsgType::CMD_OUTPUT, session_id, seq, payload, flags);
}

/// @brief 构造心跳帧 / Build a HEARTBEAT frame.
[[nodiscard]] inline Frame BuildHeartbeat(uint32_t session_id, uint32_t seq,
                                          const HeartbeatPayload& payload,
                                          uint8_t flags = kFlagEncrypted) noexcept
{
  return MakeFrame(MsgType::HEARTBEAT, session_id, seq, payload, flags);
}

/// @brief 构造急停帧 / Build an ESTOP frame.
[[nodiscard]] inline Frame BuildEstop(uint32_t session_id, uint32_t seq,
                                      const EstopPayload& payload,
                                      uint8_t flags = kFlagEncrypted |
                                                      kFlagAckRequested) noexcept
{
  return MakeFrame(MsgType::ESTOP, session_id, seq, payload, flags);
}

/// @brief 构造主机状态回执帧 / Build a STATUS_ACK frame.
[[nodiscard]] inline Frame BuildStatusAck(uint32_t session_id, uint32_t seq,
                                          const StatusAckPayload& payload,
                                          uint8_t flags = kFlagEncrypted) noexcept
{
  return MakeFrame(MsgType::STATUS_ACK, session_id, seq, payload, flags);
}

/// @brief 将帧编码为定长线缆字节流（重算 CRC32） / Encode a Frame into wire bytes.
[[nodiscard]] inline DecodeError EncodeFrame(const Frame& input, uint8_t* out_buf,
                                             size_t out_capacity,
                                             size_t* out_len = nullptr) noexcept
{
  if (out_buf == nullptr || out_capacity < kWireFrameSize)
  {
    return DecodeError::BUFFER_TOO_SMALL;
  }
  if (input.header.magic != kMagic)
  {
    return DecodeError::INVALID_MAGIC;
  }
  if (input.header.protocol_version != kProtocolVersion)
  {
    return DecodeError::UNSUPPORTED_VERSION;
  }
  if (!IsValidMsgType(input.header.msg_type))
  {
    return DecodeError::INVALID_MSG_TYPE;
  }
  const MsgType type = static_cast<MsgType>(input.header.msg_type);
  if (input.header.payload_len != ExpectedPayloadSize(type))
  {
    return DecodeError::PAYLOAD_LENGTH_MISMATCH;
  }

  Frame copy = input;
  if (copy.header.payload_len < kMaxPayloadBytes)
  {
    std::memset(copy.payload + copy.header.payload_len, 0,
                kMaxPayloadBytes - copy.header.payload_len);
  }
  uint8_t raw[kCrcCoverageBytes] = {};
  std::memcpy(raw, &copy, kCrcCoverageBytes);
  copy.crc32 = ComputeCrc32(raw, kCrcCoverageBytes);

  std::memcpy(out_buf, &copy, kWireFrameSize);
  if (out_len != nullptr)
  {
    *out_len = kWireFrameSize;
  }
  return DecodeError::OK;
}

/// @brief 校验并解码定长线缆字节流 / Validate and decode wire bytes into a Frame.
[[nodiscard]] inline DecodeError DecodeFrame(const uint8_t* data, size_t len,
                                             Frame& out_frame) noexcept
{
  if (data == nullptr || len != kWireFrameSize)
  {
    return DecodeError::INVALID_LENGTH;
  }

  Frame candidate{};
  std::memcpy(&candidate, data, kWireFrameSize);

  if (candidate.header.magic != kMagic)
  {
    return DecodeError::INVALID_MAGIC;
  }
  if (candidate.header.protocol_version != kProtocolVersion)
  {
    return DecodeError::UNSUPPORTED_VERSION;
  }
  if (!IsValidMsgType(candidate.header.msg_type))
  {
    return DecodeError::INVALID_MSG_TYPE;
  }
  const MsgType type = static_cast<MsgType>(candidate.header.msg_type);
  if (candidate.header.payload_len != ExpectedPayloadSize(type))
  {
    return DecodeError::PAYLOAD_LENGTH_MISMATCH;
  }

  const uint32_t expected_crc = ComputeCrc32(data, kCrcCoverageBytes);
  if (candidate.crc32 != expected_crc)
  {
    return DecodeError::CRC_MISMATCH;
  }

  out_frame = candidate;
  return DecodeError::OK;
}

/// @brief 安全提取类型化载荷（避免未对齐访问） / Safely extract a typed payload.
template <typename PayloadT>
[[nodiscard]] inline bool ExtractPayload(const Frame& frame, PayloadT& out) noexcept
{
  static_assert(std::is_trivially_copyable_v<PayloadT>,
                "PayloadT must be trivially copyable");
  static_assert(sizeof(PayloadT) <= kMaxPayloadBytes,
                "PayloadT exceeds kMaxPayloadBytes");

  if (frame.header.payload_len != sizeof(PayloadT))
  {
    return false;
  }
  std::memcpy(&out, frame.payload, sizeof(PayloadT));
  return true;
}

// One physical press owns a stable request ID. Retry an ON only as a receipt query.
// Even a receiver that has rebooted and lost its replay window cannot execute a query.
inline constexpr uint16_t kReceiptOnly = 1U;

[[nodiscard]] inline CmdOutputPayload OutputAttempt(CmdOutputPayload cmd,
                                                    uint32_t request_id,
                                                    bool retry) noexcept
{
  cmd.request_id = request_id;
  if (retry && cmd.action == static_cast<uint8_t>(OutputAction::ON))
  {
    cmd.action = static_cast<uint8_t>(OutputAction::QUERY);
    cmd.enabled = 0;
    cmd.flags |= kReceiptOnly;
  }
  return cmd;
}

[[nodiscard]] inline bool MatchesReceipt(const StatusAckPayload& ack, uint32_t seq,
                                         uint32_t request_id) noexcept
{
  return ack.ack_seq == seq && ack.request_id == request_id;
}

struct OutputReceipt
{
  uint32_t session = 0;
  uint32_t request = 0;
  uint8_t result = 0;
  bool Matches(uint32_t session_id, uint32_t request_id) const noexcept
  {
    return session != 0 && session == session_id && request == request_id;
  }
};

/// @brief 会话防重放与单调序号校验器 / Session and monotonic sequence replay guard.
///
/// 针对安全控制链路，默认强制单调递增序号，同时拒绝重复帧与迟到乱序帧，
/// 防止延迟到达的旧开通命令覆盖新关断状态。
/// Enforces strictly monotonic sequence numbers per session, rejecting duplicates
/// and out-of-order stale frames so delayed ON commands cannot override newer OFF.
class ReplayWindow
{
 public:
  static constexpr uint32_t kDefaultMaxForwardGap = 0x7FFFFFFFu;

  explicit constexpr ReplayWindow(
      uint32_t max_forward_gap = kDefaultMaxForwardGap) noexcept
      : max_forward_gap_(max_forward_gap)
  {
  }

  /// @brief 绑定新会话并清空序号状态 / Bind a new session and reset sequence state.
  void Reset(uint32_t session_id) noexcept
  {
    session_id_ = session_id;
    has_rx_ = false;
    highest_seq_ = 0u;
  }

  /// @brief 清除会话绑定 / Clear active session binding.
  void Clear() noexcept
  {
    session_id_ = 0u;
    has_rx_ = false;
    highest_seq_ = 0u;
  }

  /// @brief 校验会话与序号，通过时推进高水位 / Validate session/seq and advance
  /// watermark.
  [[nodiscard]] ReplayResult ValidateAndAdvance(uint32_t session_id,
                                                uint32_t seq) noexcept
  {
    if (session_id_ == 0u)
    {
      return ReplayResult::NOT_INITIALIZED;
    }
    if (session_id != session_id_)
    {
      return ReplayResult::SESSION_MISMATCH;
    }
    if (seq == 0u)
    {
      return ReplayResult::INVALID_SEQ;
    }

    if (!has_rx_)
    {
      has_rx_ = true;
      highest_seq_ = seq;
      return ReplayResult::OK;
    }

    if (seq == highest_seq_)
    {
      return ReplayResult::REPLAY_DUPLICATE;
    }
    if (seq < highest_seq_)
    {
      return ReplayResult::REPLAY_OUT_OF_ORDER;
    }
    if ((seq - highest_seq_) > max_forward_gap_)
    {
      return ReplayResult::SEQ_JUMP_TOO_LARGE;
    }

    highest_seq_ = seq;
    return ReplayResult::OK;
  }

  [[nodiscard]] bool IsInitialized() const noexcept { return session_id_ != 0u; }
  [[nodiscard]] uint32_t SessionId() const noexcept { return session_id_; }
  [[nodiscard]] uint32_t HighestSeq() const noexcept { return highest_seq_; }

 private:
  uint32_t max_forward_gap_ = kDefaultMaxForwardGap;
  uint32_t session_id_ = 0u;
  uint32_t highest_seq_ = 0u;
  bool has_rx_ = false;
};

}  // namespace power_meter::espnow
