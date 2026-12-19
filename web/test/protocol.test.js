import test from 'node:test'
import assert from 'node:assert/strict'
import {readFileSync} from 'node:fs'
import {COMMAND_RESULT_LABELS, FAULT_CODE_LABELS, normalizeTelemetry, normalizeCalibration,
  normalizeSettings, JsonLineRpcClient, normalizeDiagnostics, settingsPatch, wifiConfigPatch,
  DISPLAY_ACTIONS, validateDisplayAction} from '../src/protocol.js'

const old = {v: 1, request_id: 0, ok: true, board: 'normal', state: 'ON', output_enabled: true,
  enable_epoch: 4, source: 'usb_console', fault: 'NONE', fault_code: 0, valid: true,
  v_v: 20, i_a: -3, p_w: -60, mah: 8, mwh: 160, age_ms: 2, hz: 99, wifi: 'ap',
  ip: '192.168.4.1', remote_paired: true, remote_linked: false}

test('wire keys follow the firmware ToString switches in enum order', () => {
  const cpp = readFileSync(new URL('../../main/application/app_types.hpp', import.meta.url), 'utf8')
  for (const [name, labels, count] of [['CommandResult', COMMAND_RESULT_LABELS, 12], ['FaultCode', FAULT_CODE_LABELS, 14]]) {
    const body = cpp.split('ToString(' + name + ' ')[1].split('default:')[0]
    const keys = [...body.matchAll(/return "([^"]+)"/g)].map(m => m[1])
    assert.equal(keys.length, count)
    assert.deepEqual(Object.keys(labels), keys)
    for (const label of Object.values(labels)) assert.match(label, /[\u4e00-\u9fff]/)
  }
})

test('numeric and named faults preserve existing IDs and new sensor diagnostics', () => {
  for (const [id, name] of [[8, 'REMOTE_LEASE_TIMEOUT'], [9, 'REMOTE_ESTOP'], [10, 'SELF_TEST_FAILED'],
    [11, 'SENSOR_OVERFLOW'], [12, 'SENSOR_MEMORY'], [13, 'SENSOR_ID']]) {
    assert.equal(normalizeTelemetry({fault_code: id}).fault, name)
    assert.equal(normalizeTelemetry({power: {fault: name}}, 'http').faultCode, id)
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

test('WP1 flat USB and nested HTTP map the same meter, power and network details', () => {
  const power = {sensor_online: false, on_duration_ms: 123, local_confirmed: true,
    remote_lease_active: true, remote_lease_remaining_ms: 900}
  const meter = {sensor: 'INA228', active_runtime_ms: 5000, poll_hz: 500, valid_samples: 135}
  const net = {mac: 'AA:BB:CC:DD:EE:01', ssid: '测试', rssi: -47, sta_clients: 2, ap_running: true,
    http_running: true, espnow_ready: true, pairing_active: true, remote_mode: 'estop',
    remote_mac: 'AA:BB:CC:DD:EE:02', remote_rssi: -50, remote_session_id: 12345}
  const expected = {
    sensor: 'INA228', sensorOnline: false, shuntVoltageV: -0.0015, onDurationMs: 123,
    activeRuntimeMs: 5000, pollHz: 500, validSamples: 135, rotation: 270, mac: net.mac,
    ssid: '测试', rssi: -47, staClients: 2, apRunning: true, httpRunning: true, espnowReady: true,
    pairingActive: true, remoteMac: net.remote_mac, remoteRssi: -50, remoteSessionId: 12345,
    localConfirmed: true, remoteLeaseActive: true, remoteLeaseRemainingMs: 900, remoteMode: 'estop',
  }
  const usb = normalizeTelemetry({...old, ...power, ...meter, ...net, rotation: 270, shunt_v: -0.0015})
  const http = normalizeTelemetry({power, net, rotation: 270, meter: {...meter, sensor_online: true,
    valid: true, bus_voltage_v: 20, current_a: -3, power_w: -60, shunt_voltage_v: -0.0015}}, 'http')
  for (const point of [usb, http]) {
    assert.equal(point.valid, true)
    for (const [key, value] of Object.entries(expected)) assert.equal(point[key], value, key)
    assert.ok(!Object.values(point).some(Number.isNaN))
  }
})

test('legacy and partial telemetry use safe defaults and preserve explicit zeroes', () => {
  const point = normalizeTelemetry(old)
  assert.equal(point.sensor, 'NONE')
  assert.equal(point.sensorOnline, true)
  assert.equal(point.rotation, 90)
  for (const key of ['mac', 'ssid', 'remoteMac']) assert.equal(point[key], '')
  for (const key of ['apRunning', 'httpRunning', 'espnowReady', 'pairingActive']) assert.equal(point[key], false)
  for (const key of ['shuntVoltageV', 'onDurationMs', 'activeRuntimeMs', 'pollHz', 'validSamples',
    'rssi', 'staClients', 'remoteRssi', 'remoteSessionId']) assert.equal(point[key], 0)
  const partial = normalizeTelemetry({power: {rotation: 270}, meter: {sensor_online: true,
    shunt_voltage_v: NaN, valid_samples: 0}, net: {rssi: Infinity, remote_rssi: NaN},
    valid_samples: 42, poll_hz: 500, active_runtime_ms: 34, on_duration_ms: 12})
  assert.deepEqual([partial.sensorOnline, partial.rotation, partial.validSamples, partial.pollHz,
    partial.activeRuntimeMs, partial.onDurationMs], [true, 270, 0, 500, 34, 12])
  assert.ok(!Object.values(partial).some(Number.isNaN))
})

test('settings separate readable, writable and password fields for both transports', () => {
  const readonly = {remote_estop_lease_required: true, has_ap_pass: true, has_sta_pass: false,
    otp_ext_c: 80, ocp_debounce_ms: 0, ovp_debounce_ms: 0, uvp_debounce_ms: 50,
    sensor_stale_timeout_ms: 250, enable_min_interval_ms: 300}
  const shared = {ocp_a: 40, rotation: 270, wifi_mode: 'sta', ap_ssid: 'PowerMeter', sta_ssid: ''}
  const passwords = {ap_pass: '', sta_pass: '12345678'}
  const input = Object.freeze({...readonly, ...shared, ...passwords, unknown: 2})
  assert.deepEqual(normalizeSettings(input), {...readonly, ...shared})
  assert.deepEqual(normalizeSettings({settings: input}), {...readonly, ...shared})
  for (const usb of [true, false]) {
    assert.deepEqual(settingsPatch(input, usb), {...shared, ...passwords})
    assert.deepEqual(settingsPatch({rotation: 90, wifi_mode: 'off'}, usb), {rotation: 90, wifi_mode: 'off'})
    assert.throws(() => settingsPatch(readonly, usb))
    for (const bad of [{rotation: 180}, {rotation: '90'}, {wifi_mode: 'auto'}, {espnow_channel: 1.5},
      {ovp_v: NaN}, {uvp_enabled: 1}]) assert.throws(() => settingsPatch({...shared, ...bad}, usb))
  }
})

test('Wi-Fi and settings validate credential lengths in UTF-8 bytes', () => {
  const credentials = {ap_ssid: '测'.repeat(10) + 'ab', sta_ssid: '', ap_pass: '', sta_pass: '密'.repeat(21) + '!'}
  const cfg = {enabled: false, mode: 'ap', ...credentials}
  assert.deepEqual(wifiConfigPatch({...cfg, rotation: 90}), cfg)
  for (const mode of ['ap', 'sta', 'off']) assert.deepEqual(wifiConfigPatch({mode}), {mode})
  for (const invalid of [{}, {enabled: 1}, {mode: 'AP'}, {wifi_mode: 'ap'}, {enabled: undefined}]) {
    assert.throws(() => wifiConfigPatch(invalid))
  }
  for (const validate of [settingsPatch, wifiConfigPatch]) {
    assert.deepEqual(validate(credentials), credentials)
    for (const key of ['ap_ssid', 'sta_ssid']) {
      for (const value of [null, 1, 'x'.repeat(33), '测'.repeat(11)]) {
        assert.throws(() => validate({[key]: value}), new RegExp(key))
      }
    }
    assert.throws(() => validate({ap_ssid: ''}), /ap_ssid/)
    for (const key of ['ap_pass', 'sta_pass']) {
      for (const value of ['', '密码ab', 'a'.repeat(64)]) assert.deepEqual(validate({[key]: value}), {[key]: value})
      for (let n = 1; n <= 7; n++) assert.throws(() => validate({[key]: 'a'.repeat(n)}), new RegExp(key))
      for (const value of [false, '密码a', 'a'.repeat(65), '密'.repeat(22)]) {
        assert.throws(() => validate({[key]: value}), new RegExp(key))
      }
    }
  }
})

test('diagnostics normalize numeric firmware fields and display actions are allowlisted', () => {
  const raw = {uptime_ms: 3210, ready: true, mode: 2, page: 3, fps: 24.9, frame_ms: 40, frames: 80,
    errors: 1, last_error: -2, failed_y: 16, reset_reason: 3, left_clicks: 4, right_clicks: 5,
    ui_stack_free: 2048, input_stack_free: 1024, low_mask: 6, low_samples: [0, 1, 2, 3], rotation: 270}
  assert.deepEqual(normalizeDiagnostics(raw), {uptimeMs: 3210, ready: true, mode: 2, page: 3, fps: 24.9,
    frameMs: 40, frames: 80, errors: 1, lastError: -2, failedY: 16, resetReason: 3,
    leftClicks: 4, rightClicks: 5, uiStackFree: 2048, inputStackFree: 1024,
    lowMask: 6, lowSamples: [0, 1, 2, 3], rotation: 270, gpio10Command: null, gpio10Level: null})
  for (const value of [null, undefined, 'false', 0, 1]) {
    const d = normalizeDiagnostics({gpio10_command: value, gpio10_level: value})
    assert.deepEqual([d.gpio10Command, d.gpio10Level], [null, null])
  }
  const partial = normalizeDiagnostics({fps: NaN, frame_ms: Infinity, low_samples: [1, NaN]})
  assert.deepEqual(partial.lowSamples, [1, 0, 0, 0])
  assert.deepEqual([partial.ready, partial.failedY, partial.rotation], [false, -1, 90])
  assert.ok(!Object.values(partial).flat().some(Number.isNaN))
  assert.ok(Object.isFrozen(DISPLAY_ACTIONS))
  assert.deepEqual(DISPLAY_ACTIONS, ['prev', 'next', 'rotate', 'diag_on', 'diag_off', 'diag_toggle', 'reinit', 'beep'])
  for (const action of DISPLAY_ACTIONS) assert.doesNotThrow(() => validateDisplayAction(action))
  assert.throws(() => validateDisplayAction('on'), /屏幕操作/)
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
