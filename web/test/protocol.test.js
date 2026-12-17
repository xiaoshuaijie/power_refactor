import test from 'node:test'
import assert from 'node:assert/strict'
import {readFileSync} from 'node:fs'
import {COMMAND_RESULT_LABELS, FAULT_CODE_LABELS, normalizeTelemetry, normalizeCalibration,
  normalizeSettings, JsonLineRpcClient} from '../src/protocol.js'

const old = {v: 1, request_id: 0, ok: true, board: 'normal', state: 'ON', output_enabled: true,
  enable_epoch: 4, source: 'usb_console', fault: 'NONE', fault_code: 0, valid: true,
  v_v: 20, i_a: -3, p_w: -60, mah: 8, mwh: 160, age_ms: 2, hz: 99, wifi: 'ap',
  ip: '192.168.4.1', remote_paired: true, remote_linked: false}

test('wire keys follow the firmware ToString switches in enum order', () => {
  const cpp = readFileSync(new URL('../../main/application/app_types.hpp', import.meta.url), 'utf8')
  for (const [name, labels, count] of [['CommandResult', COMMAND_RESULT_LABELS, 12], ['FaultCode', FAULT_CODE_LABELS, 11]]) {
    const body = cpp.split('ToString(' + name + ' ')[1].split('default:')[0]
    const keys = [...body.matchAll(/return "([^"]+)"/g)].map(m => m[1])
    assert.equal(keys.length, count)
    assert.deepEqual(Object.keys(labels), keys)
    for (const label of Object.values(labels)) assert.match(label, /[\u4e00-\u9fff]/)
  }
})

test('legacy status uses monotonic clock and absolute current and power peaks', () => {
  const tracker = {}
  const a = normalizeTelemetry(old, 'usb', tracker, () => 12.75)
  assert.equal(a.tsMs, 12.75)
  assert.equal(a.dieTempC, null)
  assert.equal(a.hasDieTemp, false)
  assert.equal(a.powerW, -60)
  assert.equal(a.source, 'usb_console')
  assert.equal(a.wifiEnabled, true)
  assert.equal(a.energyMwh, 160)
  const b = normalizeTelemetry({...old, v_v: 21, i_a: 2, p_w: 42}, 'usb', tracker)
  assert.deepEqual([b.peakV, b.peakI, b.peakP], [21, 3, 60])
  const bad = normalizeTelemetry({...old, v_v: Infinity, i_a: null, p_w: NaN}, 'usb', tracker)
  assert.equal(bad.valid, false)
  assert.equal(bad.peakV, 21)
  assert.ok(!Object.values(bad).some(Number.isNaN))
})

test('enhanced USB preserves authoritative zeroes, seq and latched details', () => {
  const a = normalizeTelemetry({...old, ts_ms: 0, seq: 45, die_temp_c: 53, has_die_temp: true,
    peak_v: 0, peak_i: 25, peak_p: 500, fault: 'OVER_CURRENT', fault_code: 1,
    fault_peak: 25, fault_threshold: 20, condition_cleared: true, buzzer_muted: true}, 'usb', {peakV: 99})
  assert.deepEqual([a.tsMs, a.seq, a.dieTempC, a.peakV, a.peakI, a.peakP], [0, 45, 53, 0, 25, 500])
  assert.deepEqual([a.fault, a.faultCode, a.faultPeak, a.faultThreshold, a.conditionCleared, a.buzzerMuted],
    ['OVER_CURRENT', 1, 25, 20, true, true])
})

test('REST nested status and settings agree with USB field names', () => {
  const a = normalizeTelemetry({board: 'pro',
    power: {state: 'OFF', last_source: 'http_api', remote_lease_active: true,
      remote_lease_remaining_ms: 800, local_confirmed: true, enable_epoch: 3},
    meter: {valid: true, seq: 8, bus_voltage_v: 24, current_a: 2, power_w: 48,
      sample_age_ms: 17, effective_hz: 350, charge_mah: 5, energy_mwh: 120, has_die_temp: false, die_temp_c: 0},
    net: {wifi_enabled: true, mode: 'sta', ip: '1.2.3.4', channel: 6,
      remote_mode: 'portable', remote_linked: true, remote_paired: true}}, 'http')
  assert.deepEqual([a.source, a.transportSource, a.localConfirmed, a.remoteLeaseRemainingMs, a.enableEpoch],
    ['http_api', 'http', true, 800, 3])
  assert.deepEqual([a.voltageV, a.currentA, a.powerW, a.chargeMah, a.energyMwh, a.sampleAgeMs, a.effectiveHz],
    [24, 2, 48, 5, 120, 17, 350])
  assert.deepEqual([a.wifiMode, a.channel, a.remoteMode, a.remoteLinked, a.hasDieTemp], ['sta', 6, 'portable', true, false])
  const settings = {ocp_a: 30, uvp_enabled: false, buzzer_mute: true}
  const calibration = {shunt_gain: 1.1, current_offset_a: 0}
  assert.deepEqual(normalizeSettings({settings, calibration}), normalizeSettings({...settings, ok: true}))
  assert.deepEqual(normalizeCalibration({settings, calibration}), normalizeCalibration({...calibration, v: 1}))
})

test('RPC handles out-of-order replies, unsolicited telemetry, CLI, rejection and cleanup', async () => {
  const sent = [], streams = [], cli = []
  const rpc = new JsonLineRpcClient({sendLine: line => sent.push(JSON.parse(line)),
    onText: line => cli.push(line), onTelemetry: data => streams.push(data)})
  const first = rpc.request('output', {enabled: true})
  const second = rpc.request('status')
  assert.deepEqual(sent[0], {v: 1, request_id: 1, cmd: 'output', enabled: true})
  rpc.handleLine('启动')
  for (const request_id of [0, 99, 2]) rpc.handleLine(JSON.stringify({...old, request_id}))
  rpc.handleLine('{"request_id":1,"ok":false,"result":"FAULT_LATCHED"}')
  assert.equal((await second).request_id, 2)
  await assert.rejects(first, {code: 'FAULT_LATCHED'})
  assert.deepEqual(streams.map(s => s.request_id), [0, 99])
  assert.deepEqual(cli, ['启动'])
  await assert.rejects(rpc.request('status', {}, {timeoutMs: 5}), /超时/)
  const wait = rpc.request('settings')
  rpc.disconnect()
  await assert.rejects(wait, /断开/)
  assert.equal(rpc.pending.size, 0)
})
