#include <cstdint>
#include <cstring>
#include <limits>

#include "comms/espnow_protocol.hpp"
#include "test_harness.hpp"

namespace
{

using namespace power_meter::espnow;

void TestFixedWidthsAndStaticLayout()
{
  EXPECT_EQ(sizeof(FrameHeader), 16u);
  EXPECT_EQ(sizeof(PairReqPayload), 20u);
  EXPECT_EQ(sizeof(PairAckPayload), 24u);
  EXPECT_EQ(sizeof(CmdOutputPayload), 8u);
  EXPECT_EQ(sizeof(HeartbeatPayload), 12u);
  EXPECT_EQ(sizeof(EstopPayload), 8u);
  EXPECT_EQ(sizeof(StatusAckPayload), 24u);
  EXPECT_EQ(sizeof(Frame), 52u);
  EXPECT_EQ(kWireFrameSize, 52u);
  EXPECT_EQ(kCrcCoverageBytes, 48u);

  EXPECT_TRUE(IsValidMsgType(static_cast<uint8_t>(MsgType::PAIR_REQ)));
  EXPECT_TRUE(IsValidMsgType(static_cast<uint8_t>(MsgType::PAIR_ACK)));
  EXPECT_TRUE(IsValidMsgType(static_cast<uint8_t>(MsgType::CMD_OUTPUT)));
  EXPECT_TRUE(IsValidMsgType(static_cast<uint8_t>(MsgType::HEARTBEAT)));
  EXPECT_TRUE(IsValidMsgType(static_cast<uint8_t>(MsgType::ESTOP)));
  EXPECT_TRUE(IsValidMsgType(static_cast<uint8_t>(MsgType::STATUS_ACK)));
  EXPECT_FALSE(IsValidMsgType(0x00u));
  EXPECT_FALSE(IsValidMsgType(0x07u));
  EXPECT_FALSE(IsValidMsgType(0xFFu));

  // Standard IEEE 802.3 CRC32 check vector: "123456789" -> 0xCBF43926
  const uint8_t check_vec[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  EXPECT_EQ(ComputeCrc32(check_vec, sizeof(check_vec)), 0xCBF43926u);
  EXPECT_EQ(ComputeCrc32(nullptr, 0u), 0u);
}

void TestEncodeDecodeAllMessageTypesRoundTrip()
{
  uint8_t wire[kWireFrameSize] = {};
  size_t wire_len = 0u;

  // 1. PAIR_REQ
  {
    PairReqPayload req{};
    req.role = static_cast<uint8_t>(RemoteRole::ALWAYS_ON_ESTOP);
    req.wifi_channel = 6u;
    req.lease_timeout_ms = 1500u;
    for (size_t i = 0; i < kLmkSize; ++i)
    {
      req.lmk[i] = static_cast<uint8_t>(0xA0u + i);
    }
    const Frame tx = BuildPairReq(1u, req);
    EXPECT_EQ(EncodeFrame(tx, wire, sizeof(wire), &wire_len), DecodeError::OK);
    EXPECT_EQ(wire_len, kWireFrameSize);

    Frame rx{};
    EXPECT_EQ(DecodeFrame(wire, wire_len, rx), DecodeError::OK);
    EXPECT_EQ(rx.header.magic, kMagic);
    EXPECT_EQ(rx.header.protocol_version, kProtocolVersion);
    EXPECT_EQ(rx.header.msg_type, static_cast<uint8_t>(MsgType::PAIR_REQ));
    EXPECT_EQ(rx.header.session_id, 0u);
    EXPECT_EQ(rx.header.seq, 1u);

    PairReqPayload out{};
    EXPECT_TRUE(ExtractPayload(rx, out));
    EXPECT_EQ(out.role, req.role);
    EXPECT_EQ(out.wifi_channel, 6u);
    EXPECT_EQ(out.lease_timeout_ms, 1500u);
    EXPECT_EQ(std::memcmp(out.lmk, req.lmk, kLmkSize), 0);
  }

  // 2. PAIR_ACK
  {
    PairAckPayload ack{};
    ack.status = static_cast<uint8_t>(PairStatus::ACCEPTED);
    ack.wifi_channel = 11u;
    ack.lease_timeout_ms = 1200u;
    ack.assigned_session_id = 0x12345678u;
    for (size_t i = 0; i < kLmkSize; ++i)
    {
      ack.lmk[i] = static_cast<uint8_t>(0x30u + i);
    }
    const Frame tx = BuildPairAck(0x12345678u, 2u, ack);
    EXPECT_EQ(EncodeFrame(tx, wire, sizeof(wire), &wire_len), DecodeError::OK);
    Frame rx{};
    EXPECT_EQ(DecodeFrame(wire, wire_len, rx), DecodeError::OK);
    PairAckPayload out{};
    EXPECT_TRUE(ExtractPayload(rx, out));
    EXPECT_EQ(out.status, static_cast<uint8_t>(PairStatus::ACCEPTED));
    EXPECT_EQ(out.assigned_session_id, 0x12345678u);
    EXPECT_EQ(std::memcmp(out.lmk, ack.lmk, kLmkSize), 0);
  }

  // 3. CMD_OUTPUT (unified enabled=1 ON, enabled=0 OFF)
  {
    CmdOutputPayload cmd{};
    cmd.enabled = 1u;
    cmd.action = static_cast<uint8_t>(OutputAction::ON);
    cmd.request_id = 42u;
    const Frame tx = BuildCmdOutput(0xBEEF0001u, 10u, cmd);
    EXPECT_EQ(EncodeFrame(tx, wire, sizeof(wire), &wire_len), DecodeError::OK);
    Frame rx{};
    EXPECT_EQ(DecodeFrame(wire, wire_len, rx), DecodeError::OK);
    EXPECT_EQ(rx.header.session_id, 0xBEEF0001u);
    EXPECT_EQ(rx.header.seq, 10u);
    CmdOutputPayload out{};
    EXPECT_TRUE(ExtractPayload(rx, out));
    EXPECT_EQ(out.enabled, 1u);
    EXPECT_EQ(out.action, static_cast<uint8_t>(OutputAction::ON));
    EXPECT_EQ(out.request_id, 42u);

    // Wrong payload struct size extraction must fail
    HeartbeatPayload wrong{};
    EXPECT_FALSE(ExtractPayload(rx, wrong));
  }

  // 4. HEARTBEAT
  {
    HeartbeatPayload hb{};
    hb.role = static_cast<uint8_t>(RemoteRole::ALWAYS_ON_ESTOP);
    hb.estop_asserted = 0u;
    hb.battery_mv = 3920u;
    hb.uptime_ms = 987654u;
    hb.lease_ms = 1500u;
    const Frame tx = BuildHeartbeat(0xBEEF0001u, 11u, hb);
    EXPECT_EQ(EncodeFrame(tx, wire, sizeof(wire), &wire_len), DecodeError::OK);
    Frame rx{};
    EXPECT_EQ(DecodeFrame(wire, wire_len, rx), DecodeError::OK);
    HeartbeatPayload out{};
    EXPECT_TRUE(ExtractPayload(rx, out));
    EXPECT_EQ(out.battery_mv, 3920u);
    EXPECT_EQ(out.uptime_ms, 987654u);
    EXPECT_EQ(out.lease_ms, 1500u);
  }

  // 5. ESTOP
  {
    EstopPayload es{};
    es.reason = static_cast<uint8_t>(EstopReason::BUTTON_PRESS);
    es.latched = 1u;
    es.request_id = 777u;
    const Frame tx = BuildEstop(0xBEEF0001u, 12u, es);
    EXPECT_EQ(EncodeFrame(tx, wire, sizeof(wire), &wire_len), DecodeError::OK);
    Frame rx{};
    EXPECT_EQ(DecodeFrame(wire, wire_len, rx), DecodeError::OK);
    EstopPayload out{};
    EXPECT_TRUE(ExtractPayload(rx, out));
    EXPECT_EQ(out.reason, static_cast<uint8_t>(EstopReason::BUTTON_PRESS));
    EXPECT_EQ(out.latched, 1u);
    EXPECT_EQ(out.request_id, 777u);
  }

  // 6. STATUS_ACK (signed negative current/power preserved)
  {
    StatusAckPayload st{};
    st.output_enabled = 1u;
    st.power_state = 2u;
    st.fault_code = 0u;
    st.cmd_result = 0u;
    st.ack_seq = 12u;
    st.request_id = 777u;
    st.voltage_mv = 24015;
    st.current_ma = -4321;
    st.power_mw = -103768;
    const Frame tx = BuildStatusAck(0xBEEF0001u, 13u, st);
    EXPECT_EQ(EncodeFrame(tx, wire, sizeof(wire), &wire_len), DecodeError::OK);
    Frame rx{};
    EXPECT_EQ(DecodeFrame(wire, wire_len, rx), DecodeError::OK);
    StatusAckPayload out{};
    EXPECT_TRUE(ExtractPayload(rx, out));
    EXPECT_EQ(out.output_enabled, 1u);
    EXPECT_EQ(out.voltage_mv, 24015);
    EXPECT_EQ(out.current_ma, -4321);
    EXPECT_EQ(out.power_mw, -103768);
  }
}

void TestCorruptionAndHeaderValidationRejection()
{
  CmdOutputPayload cmd{};
  cmd.enabled = 1u;
  cmd.action = static_cast<uint8_t>(OutputAction::ON);
  cmd.request_id = 99u;
  const Frame tx = BuildCmdOutput(0x11223344u, 5u, cmd);

  uint8_t wire[kWireFrameSize] = {};
  EXPECT_EQ(EncodeFrame(tx, nullptr, sizeof(wire)), DecodeError::BUFFER_TOO_SMALL);
  EXPECT_EQ(EncodeFrame(tx, wire, kWireFrameSize - 1u), DecodeError::BUFFER_TOO_SMALL);
  EXPECT_EQ(EncodeFrame(tx, wire, sizeof(wire)), DecodeError::OK);

  Frame rx{};
  EXPECT_EQ(DecodeFrame(nullptr, kWireFrameSize, rx), DecodeError::INVALID_LENGTH);
  EXPECT_EQ(DecodeFrame(wire, kWireFrameSize - 1u, rx), DecodeError::INVALID_LENGTH);
  EXPECT_EQ(DecodeFrame(wire, kWireFrameSize + 1u, rx), DecodeError::INVALID_LENGTH);

  // Flip every single byte in wire frame and verify DecodeFrame always rejects it.
  for (size_t byte_idx = 0; byte_idx < kWireFrameSize; ++byte_idx)
  {
    uint8_t corrupted[kWireFrameSize] = {};
    std::memcpy(corrupted, wire, kWireFrameSize);
    corrupted[byte_idx] ^= 0x01u;
    const DecodeError err = DecodeFrame(corrupted, kWireFrameSize, rx);
    EXPECT_NE(err, DecodeError::OK);
  }

  // Specific header error codes
  {
    uint8_t bad[kWireFrameSize] = {};
    std::memcpy(bad, wire, kWireFrameSize);
    bad[0] ^= 0xFFu;
    EXPECT_EQ(DecodeFrame(bad, kWireFrameSize, rx), DecodeError::INVALID_MAGIC);
  }
  {
    uint8_t bad[kWireFrameSize] = {};
    std::memcpy(bad, wire, kWireFrameSize);
    bad[2] = 2u;  // unsupported protocol_version
    EXPECT_EQ(DecodeFrame(bad, kWireFrameSize, rx), DecodeError::UNSUPPORTED_VERSION);
  }
  {
    uint8_t bad[kWireFrameSize] = {};
    std::memcpy(bad, wire, kWireFrameSize);
    bad[3] = 0x7Fu;  // unknown msg_type
    EXPECT_EQ(DecodeFrame(bad, kWireFrameSize, rx), DecodeError::INVALID_MSG_TYPE);
  }
  {
    uint8_t bad[kWireFrameSize] = {};
    std::memcpy(bad, wire, kWireFrameSize);
    bad[5] = 4u;  // wrong payload_len for CMD_OUTPUT
    EXPECT_EQ(DecodeFrame(bad, kWireFrameSize, rx), DecodeError::PAYLOAD_LENGTH_MISMATCH);
  }
  {
    uint8_t bad[kWireFrameSize] = {};
    std::memcpy(bad, wire, kWireFrameSize);
    bad[kWireFrameSize - 1u] ^= 0x80u;  // CRC bit flip
    EXPECT_EQ(DecodeFrame(bad, kWireFrameSize, rx), DecodeError::CRC_MISMATCH);
  }

  // EncodeFrame must zero dirty trailing payload bytes before computing CRC.
  Frame dirty = tx;
  dirty.payload[kMaxPayloadBytes - 1u] = 0xEEu;
  EXPECT_EQ(EncodeFrame(dirty, wire, sizeof(wire)), DecodeError::OK);
  EXPECT_EQ(wire[sizeof(FrameHeader) + kMaxPayloadBytes - 1u], 0u);
  EXPECT_EQ(DecodeFrame(wire, kWireFrameSize, rx), DecodeError::OK);
}

void TestReplayWindowProtection()
{
  ReplayWindow rw(1000u);
  EXPECT_FALSE(rw.IsInitialized());
  EXPECT_EQ(rw.ValidateAndAdvance(0x100u, 1u), ReplayResult::NOT_INITIALIZED);

  rw.Reset(0xABCD1234u);
  EXPECT_TRUE(rw.IsInitialized());
  EXPECT_EQ(rw.SessionId(), 0xABCD1234u);

  // Wrong session & invalid seq=0 rejected without modifying watermark
  EXPECT_EQ(rw.ValidateAndAdvance(0xABCD1235u, 1u), ReplayResult::SESSION_MISMATCH);
  EXPECT_EQ(rw.ValidateAndAdvance(0xABCD1234u, 0u), ReplayResult::INVALID_SEQ);
  EXPECT_EQ(rw.HighestSeq(), 0u);

  // First valid seq accepted
  EXPECT_EQ(rw.ValidateAndAdvance(0xABCD1234u, 10u), ReplayResult::OK);
  EXPECT_EQ(rw.HighestSeq(), 10u);

  // Duplicate and out-of-order (delayed old ON packet) strictly rejected
  EXPECT_EQ(rw.ValidateAndAdvance(0xABCD1234u, 10u), ReplayResult::REPLAY_DUPLICATE);
  EXPECT_EQ(rw.ValidateAndAdvance(0xABCD1234u, 9u), ReplayResult::REPLAY_OUT_OF_ORDER);
  EXPECT_EQ(rw.ValidateAndAdvance(0xABCD1234u, 1u), ReplayResult::REPLAY_OUT_OF_ORDER);

  // Forward jump beyond max_forward_gap rejected without advancing watermark
  EXPECT_EQ(rw.ValidateAndAdvance(0xABCD1234u, 1011u), ReplayResult::SEQ_JUMP_TOO_LARGE);
  EXPECT_EQ(rw.HighestSeq(), 10u);

  // Exact boundary forward jump accepted
  EXPECT_EQ(rw.ValidateAndAdvance(0xABCD1234u, 1010u), ReplayResult::OK);
  EXPECT_EQ(rw.HighestSeq(), 1010u);

  // Resetting to a new session restarts sequence tracking cleanly
  rw.Reset(0xCAFEBABEu);
  EXPECT_EQ(rw.ValidateAndAdvance(0xABCD1234u, 1011u), ReplayResult::SESSION_MISMATCH);
  EXPECT_EQ(rw.ValidateAndAdvance(0xCAFEBABEu, 1u), ReplayResult::OK);
  EXPECT_EQ(rw.HighestSeq(), 1u);

  rw.Clear();
  EXPECT_FALSE(rw.IsInitialized());
  EXPECT_EQ(rw.ValidateAndAdvance(0xCAFEBABEu, 2u), ReplayResult::NOT_INITIALIZED);
}

void TestOutputReceiptOnlyRetry()
{
  CmdOutputPayload on{};
  on.enabled = 1;
  on.action = static_cast<uint8_t>(OutputAction::ON);
  const auto first = OutputAttempt(on, 81, false);
  const auto retry = OutputAttempt(on, 81, true);
  EXPECT_EQ(first.action, static_cast<uint8_t>(OutputAction::ON));
  EXPECT_EQ(retry.action, static_cast<uint8_t>(OutputAction::QUERY));
  EXPECT_EQ(retry.enabled, 0);
  EXPECT_EQ(retry.request_id, first.request_id);
  EXPECT_TRUE((retry.flags & kReceiptOnly) != 0);
  CmdOutputPayload off{};
  EXPECT_EQ(OutputAttempt(off, 90, true).action, static_cast<uint8_t>(OutputAction::OFF));
  OutputReceipt receipt{123, 81, 0};
  EXPECT_TRUE(receipt.Matches(123, retry.request_id));
  EXPECT_FALSE(receipt.Matches(124, retry.request_id));
  EXPECT_FALSE(receipt.Matches(123, 82));
  StatusAckPayload ack{};
  ack.ack_seq = 81;
  ack.request_id = 81;
  EXPECT_FALSE(MatchesReceipt(ack, 82, 81));
  ack.ack_seq = 82;
  EXPECT_FALSE(MatchesReceipt(ack, 82, 80));
  EXPECT_TRUE(MatchesReceipt(ack, 82, 81));
}

}  // namespace

int main()
{
  RUN_TEST(TestFixedWidthsAndStaticLayout);
  RUN_TEST(TestEncodeDecodeAllMessageTypesRoundTrip);
  RUN_TEST(TestCorruptionAndHeaderValidationRejection);
  RUN_TEST(TestReplayWindowProtection);
  RUN_TEST(TestOutputReceiptOnlyRetry);
  return test_harness::Finish("espnow_protocol");
}
