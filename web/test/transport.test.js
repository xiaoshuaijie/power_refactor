import test from 'node:test'
import assert from 'node:assert/strict'
import {SerialTransport} from '../src/transport-serial.js'
import {HttpTransport, detectMixedContent, mergeWaveform} from '../src/transport-http.js'
import {DemoTransport, DEMO_SCENARIOS} from '../src/demo-sim.js'

const tick = () => new Promise(resolve => setImmediate(resolve))
const status = {valid: true, v_v: 24, i_a: 1, p_w: 24, state: 'ON', output_enabled: true}
class FakePort extends EventTarget {
  commands = []
  async open(options) {
    this.options = options
    this.closed = false
    this.readable = new ReadableStream({start: source => { this.source = source }})
    this.writable = new WritableStream({write: async chunk => {
      const line = new TextDecoder().decode(chunk)
      assert.ok(line.endsWith('\n'))
      if (!line.startsWith('{')) {
        this.commands.push(line.trim())
        return this.block
      }
      const data = JSON.parse(line)
      this.commands.push(data)
      if (this.skip === data.cmd) return
      const response = {status, settings: {ocp_a: 20},
        calibrate: data.shunt_gain == null ? {ok: false, result: 'INVALID_ARG'} : {result: 'OK'}}[data.cmd]
      this.emit(JSON.stringify({ok: true, request_id: data.request_id, ...response}) + '\r\n')
    }})
  }
  emit(str) {
    for (const byte of new TextEncoder().encode(str)) this.source.enqueue(Uint8Array.of(byte))
  }
  async close() {
    assert.equal(this.readable.locked, false)
    assert.equal(this.writable.locked, false)
    this.closed = true
  }
}

test('serial handshake, optional unsupported calibration, UTF-8 framing, commands and release', async () => {
  const port = new FakePort(), cli = [], samples = []
  const usb = new SerialTransport({serialApi: {requestPort: async () => port},
    onText: line => cli.push(line), onTelemetry: data => samples.push(data)})
  assert.ok(usb.isSupported())
  const init = await usb.connect({intervalMs: 20})
  assert.deepEqual(port.options, {baudRate: 115200, dataBits: 8, stopBits: 1, parity: 'none'})
  assert.equal(init.settings.ocp_a, 20)
  assert.equal(init.calibration, null)
  assert.deepEqual(port.commands.map(c => c.cmd), ['status', 'settings', 'calibrate', 'stream'])
  assert.equal(port.commands[3].interval_ms, 20)
  port.emit('电流\r' + JSON.stringify({...status, request_id: 0, ts_ms: 5}) + '\n')
  await usb.setWifi('ap')
  await usb.setPairing(true)
  await usb.sendBench('lcd')
  await usb.clearFault()
  await usb.resetEnergy()
  await usb.updateSettings({ocp_a: 18})
  await usb.updateCalibration({shunt_gain: 1})
  assert.equal(samples.at(-1).tsMs, 5)
  assert.equal(cli.at(-1), '电流')
  assert.equal(port.commands[6], 'bench lcd')
  assert.equal(port.commands.at(-1).shunt_gain, 1)
  const sent = port.commands.length
  await assert.rejects(usb.updateSettings({wifi_mode: 'ap'}))
  await assert.rejects(usb.updateSettings({ocp_a: 15, ovp_v: NaN}))
  await assert.rejects(usb.updateCalibration({shunt_gain: Infinity, voltage_gain: 1}))
  assert.equal(port.commands.length, sent)
  await usb.disconnect()
  assert.equal(port.commands.at(-1).mode, 'off')
  assert.equal(port.closed, true)
})

test('serial stop supersedes queued ON, hot unplug rejects pending RPC and unlocks port', async () => {
  const port = new FakePort()
  let disconnected
  const done = new Promise(resolve => { disconnected = resolve })
  const usb = new SerialTransport({onDisconnect: disconnected})
  await usb.connect({port})
  let unblock
  port.block = new Promise(resolve => { unblock = resolve })
  const raw = usb.sendRawLine('help')
  const cancelled = assert.rejects(usb.setOutput(true), /取消/)
  const stop = usb.emergencyStop()
  unblock()
  await Promise.all([cancelled, stop, raw])
  assert.deepEqual(port.commands.filter(c => c.cmd === 'output').map(c => c.enabled), [false])
  port.skip = 'status'
  const rejected = assert.rejects(usb.getStatus(), /断开/)
  port.dispatchEvent(new Event('disconnect'))
  await Promise.all([rejected, done])
  assert.equal(port.closed, true)
})

test('failed serial handshake cleans up; missing stream-off reply is bounded', async () => {
  const port = new FakePort(), usb = new SerialTransport({timeoutMs: 40})
  port.skip = 'status'
  await assert.rejects(usb.connect({port}), /超时/)
  assert.equal(port.closed, true)
  port.skip = ''
  usb.timeoutMs = 1500
  await usb.connect({port})
  port.skip = 'stream'
  await usb.disconnect()
  assert.equal(port.closed, true)
})

test('HTTP rejects mixed content before any request and allows local preview', async () => {
  assert.match(detectMixedContent('192.168.4.1', 'https:'), /Mixed Content.*USB.*HTTP/)
  for (const host of ['localhost:8080', '127.0.0.1', 'https://device']) {
    assert.equal(detectMixedContent(host, 'https:'), null)
  }
  const http = new HttpTransport({pageOrigin: 'https://example.org', fetchImpl: () => assert.fail()})
  await assert.rejects(http.connect({baseUrl: '192.168.4.1'}), /Mixed Content/)
  await assert.rejects(http.connect({baseUrl: 'ftp://device'}))
})

test('HTTP disconnect aborts outstanding fetch and drops the old session', async () => {
  let signal
  const http = new HttpTransport({fetchImpl: async (_, options) => {
    signal = options.signal
    return new Promise((_, reject) => signal.addEventListener('abort', () => reject(signal.reason)))
  }})
  const request = assert.rejects(http.connect({baseUrl: 'localhost'}), {name: 'AbortError'})
  await http.disconnect()
  await request
  assert.equal(signal.aborted, true)
})

test('overlapping HTTP buckets replace the open bucket, preserve history and reset on reboot', () => {
  const row = (ts, max) => [ts, 20, 24, 1, max, 20, 24 * max]
  const first = mergeWaveform([], {buckets: [row(100, 5), row(200, 8)]})
  const next = mergeWaveform(first, {buckets: [row(200, 21), row(300, 4)]})
  assert.deepEqual(next.map(p => p.currentA), [1, 5, 1, 21, 1, 4])
  assert.equal(first.at(-1).currentA, 8)
  assert.equal(mergeWaveform(next, {buckets: [row(0, 7)]}).length, 2)
})

test('HTTP polling decodes paired extrema, REST methods, errors and disconnect', {timeout: 2000}, async () => {
  const calls = [], waves = []
  let received
  const first = new Promise(resolve => { received = resolve })
  const http = new HttpTransport({pageOrigin: 'http://localhost', onWaveform: points => {
    waves.push(points)
    received()
  }, fetchImpl: async (url, opts) => {
    assert.ok(url.startsWith('http://192.168.4.1/api/v1/'))
    const path = url.split('/api/v1/')[1]
    calls.push([path, opts.method, opts.body && JSON.parse(opts.body)])
    const payload = {
      status: {meter: {valid: true, bus_voltage_v: 23, current_a: 1, power_w: 23}},
      settings: {settings: {ocp_a: 20}, calibration: {shunt_gain: 1}},
      waveform: {seq: 8, bucket_span_ms: 100, buckets: [[10, 20, 24, -5, 5, -120, 120]]},
      'fault/clear': {result: 'LOCAL_CONFIRM_REQUIRED'},
    }[path] ?? {result: 'OK'}
    return {ok: path !== 'fault/clear', json: async () => payload}
  }})
  try {
    const init = await http.connect({baseUrl: '192.168.4.1/', intervalMs: 10})
    assert.equal(init.status.voltageV, 23)
    assert.equal(init.calibration.shunt_gain, 1)
    await first
    assert.deepEqual(waves[0].map(p => [p.tsMs, p.voltageV, p.currentA, p.powerW]), [[10,20,-5,-120], [10,24,5,120]])
    await http.setStreamInterval(0)
    await http.setOutput(true)
    await http.emergencyStop()
    await assert.rejects(http.clearFault(), {code: 'LOCAL_CONFIRM_REQUIRED'})
    await http.resetEnergy()
    await http.updateSettings({ocp_a: 15})
    await http.updateCalibration({current_offset_a: 0.1})
    assert.deepEqual(calls.slice(-6), [
      ['output','PUT',{enabled:true}], ['output','PUT',{enabled:false}], ['fault/clear','POST',{}],
      ['energy/reset','POST',{}], ['settings','PUT',{ocp_a:15}], ['calibrate','POST',{current_offset_a:0.1}],
    ])
  } finally { await http.disconnect() }
  await assert.rejects(http.getStatus(), /未连接/)
  await tick()
})

test('demo scenes, sample rate, setting bounds, calibration, charge and stop', async t => {
  assert.equal(Object.keys(DEMO_SCENARIOS).length, 4)
  const demo = new DemoTransport()
  t.after(() => demo.disconnect())
  const {status} = await demo.connect()
  assert.ok(status.voltageV < 24 && status.currentA > 20)
  assert.ok(demo.step().dieTempC > status.dieTempC)
  await demo.setScenario('pulse_load')
  assert.equal(demo.step().currentA, 8)
  for (let i = 0; i < 49; i++) demo.step()
  assert.equal((await demo.getStatus()).currentA, 1)
  assert.ok((await demo.getStatus()).energyMwh > 0)
  await demo.resetEnergy()
  assert.equal((await demo.getStatus()).chargeMah, 0)
  await demo.setScenario('steady_dc')
  await demo.updateCalibration({shunt_gain: 2, current_offset_a: 0.5})
  assert.ok(Math.abs(demo.step().currentA - 4.5) < 0.003)
  await assert.rejects(demo.updateCalibration({shunt_gain: 10}), {code:'INVALID_ARG'})
  for (const patch of [{ocp_a: 501}, {uvp_v: 60}, {otp_c: 0}, {espnow_channel: 15}, {remote_lease_ms: 199}]) {
    await assert.rejects(demo.updateSettings(patch), {code:'INVALID_ARG'})
  }
  await demo.emergencyStop()
  assert.equal((await demo.getStatus()).state, 'OFF')
})

test('demo OCP latch records the impulse and clears only to OFF after recovery', async t => {
  const demo = new DemoTransport()
  t.after(() => demo.disconnect())
  await demo.connect({scenario: 'ocp_fault'})
  for (let i = 0; i < 50; i++) demo.step()
  const fault = await demo.getStatus()
  assert.deepEqual([fault.state, fault.fault, fault.faultPeak, fault.faultThreshold, fault.outputEnabled],
    ['FAULT_LATCHED', 'OVER_CURRENT', 54, 40, false])
  await assert.rejects(demo.clearFault(), {code:'FAULT_ACTIVE'})
  assert.equal(demo.step().conditionCleared, true)
  await assert.rejects(demo.setOutput(true), {code:'FAULT_LATCHED'})
  await demo.clearFault()
  assert.equal((await demo.getStatus()).state, 'OFF')
})

test('demo OVP, debounced UVP and OTP track live thresholds', async () => {
  for (const [patch, code] of [[{ovp_v: 21}, 'OVER_VOLTAGE'], [{uvp_v: 25}, 'UNDER_VOLTAGE'], [{otp_c: 24}, 'OVER_TEMP_DIE']]) {
    const demo = new DemoTransport()
    await demo.connect({scenario: 'steady_dc'})
    try {
      await demo.updateSettings(patch)
      if (code === 'UNDER_VOLTAGE') {
        demo.step()
        assert.equal(demo.step().state, 'ON')
      }
      assert.equal(demo.step().fault, code)
      await demo.updateSettings({ovp_v: 60, uvp_v: 0, otp_c: 85})
      await demo.clearFault()
      assert.equal((await demo.getStatus()).state, 'OFF')
    } finally { await demo.disconnect() }
  }
})

test('disconnect preserves queued emergency stop ahead of stream-off', async () => {
  const port = new FakePort(), usb = new SerialTransport()
  await usb.connect({port})
  let unblock
  port.block = new Promise(resolve => { unblock = resolve })
  const raw = usb.sendRawLine('help')
  const stop = usb.emergencyStop()
  const closing = usb.disconnect()
  await tick()
  unblock()
  await Promise.all([raw, stop, closing])
  assert.deepEqual(port.commands.slice(-2).map(c => c.cmd), ['output', 'stream'])
  assert.equal(port.commands.at(-2).enabled, false)
  assert.ok(port.closed)
})
