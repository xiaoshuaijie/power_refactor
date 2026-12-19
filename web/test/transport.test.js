import test from 'node:test'
import assert from 'node:assert/strict'
import {SerialTransport} from '../src/transport-serial.js'
import {HttpTransport, detectMixedContent, mergeWaveform, defaultDeviceIp,
  loadRecentIps, saveRecentIp, usbDeviceIp, verifyWifiTarget} from '../src/transport-http.js'
import {DemoTransport, DEMO_SCENARIOS} from '../src/demo-sim.js'

const tick = () => new Promise(resolve => setImmediate(resolve))
const status = {valid: true, v_v: 24, i_a: 1, p_w: 24, state: 'ON', output_enabled: true}
const diagnostics = {uptime_ms: 2345, mode: 1, page: 3, low_samples: [0, 1, 2, 3], rotation: 270,
  gpio10_command: true, gpio10_level: false}
const wifi = {enabled: true, mode: 'sta', sta_ssid: '测试', sta_pass: '12345678', ap_pass: 'abcdefgh'}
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
      const response = {status, diagnostics, settings: {ocp_a: 20},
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
  await assert.rejects(usb.updateSettings({wifi_mode: 'invalid'}))
  await assert.rejects(usb.updateSettings({ocp_a: 15, ovp_v: NaN}))
  await assert.rejects(usb.updateCalibration({shunt_gain: Infinity, voltage_gain: 1}))
  assert.equal(port.commands.length, sent)
  await usb.disconnect()
  assert.equal(port.commands.at(-1).mode, 'off')
  assert.equal(port.closed, true)
})

test('USB reset releases BOOT and RTS and closes the port even on failure', async () => {
  for (const fail of [false, true]) {
    const port = new FakePort(), signals = []
    const usb = new SerialTransport()
    await usb.connect({port})
    port.setSignals = async value => {
      assert.equal(port.closed, false)
      signals.push(value)
      if (fail && value.requestToSend) throw new Error('no RTS')
    }
    if (fail) await assert.rejects(usb.disconnect(true, true), /no RTS/)
    else await usb.disconnect(true, true)
    assert.equal(port.closed, true)
    assert.deepEqual(signals, [true,false].map(requestToSend => ({dataTerminalReady:false, requestToSend})))
  }
})

test('serial diagnostics, Wi-Fi, pairing, display and 384-byte UTF-8 limit', async t => {
  const port = new FakePort(), logs = []
  const usb = new SerialTransport({onLine: (direction, line) => logs.push(line)})
  await usb.connect({port})
  t.after(() => usb.disconnect())
  const diag = await usb.getDiagnostics()
  assert.deepEqual([diag.gpio10Command, diag.gpio10Level], [true, false])
  assert.equal(diag.uptimeMs, 2345)
  assert.deepEqual(diag.lowSamples, diagnostics.low_samples)
  await usb.updateSettings({rotation: 270, wifi_mode: 'ap', ap_pass: wifi.ap_pass})
  await usb.configureWifi(wifi)
  await usb.setWifi('off')
  await usb.setPairing(1)
  await usb.forgetRemote()
  await usb.controlDisplay('rotate')
  assert.deepEqual(port.commands.slice(4).map(({v, request_id, ...command}) => command), [
    {cmd: 'diagnostics'}, {cmd: 'settings', rotation: 270, wifi_mode: 'ap', ap_pass: wifi.ap_pass},
    {cmd: 'wifi', ...wifi}, {cmd: 'wifi', mode: 'off'}, {cmd: 'pair', enabled: true},
    {cmd: 'pair', enabled: false, clear_peer: true}, {cmd: 'display', action: 'rotate'},
  ])
  assert.ok(!logs.some(line => line.includes(wifi.sta_pass) || line.includes(wifi.ap_pass)))
  const line = '测'.repeat(128)
  await usb.sendRawLine(line)
  assert.equal(port.commands.at(-1), line)
  const sent = port.commands.length
  for (const text of [line + 'a', 'x'.repeat(385), 'ab\ncd', 'ab\rcd']) {
    await assert.rejects(usb.sendRawLine(text), /每条命令限单行 384 字节/)
  }
  await assert.rejects(usb.controlDisplay('off'))
  await assert.rejects(usb.configureWifi({ap_pass: 'short'}))
  assert.equal(port.commands.length, sent)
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

test('only active USB telemetry can fill the Wi-Fi target with a valid device IP', () => {
  const point = {transportSource:'usb', wifiEnabled:true, ip:'10.0.0.42'}
  assert.equal(usbDeviceIp(point), point.ip)
  assert.equal(usbDeviceIp({...point,ip:'192.168.4.1'}), '192.168.4.1')
  assert.equal(usbDeviceIp({...point,wifiEnabled:false}), '')
  for (const transportSource of ['demo','http']) assert.equal(usbDeviceIp({...point,transportSource}), '')
  for (const ip of [null,'','0.0.0.0','127.0.0.1','10.1.2.256','10.1.2.03','10.1.2.3/path']) {
    assert.equal(usbDeviceIp({...point,ip}), '')
  }
})

test('Wi-Fi handoff verifies the USB device identity', () => {
  const usb = {mac:'AA:BB:CC:DD:EE:01'}
  verifyWifiTarget(usb, {mac:usb.mac.toLowerCase()})
  for (const other of [{},{mac:'AA:BB:CC:DD:EE:02'}]) {
    assert.throws(() => verifyWifiTarget(usb,other), /同一块板子/)
  }
})

test('HTTP connection errors explain how to correct the target in Chinese', async () => {
  await assert.rejects(HttpTransport.probe('10.0.0.333'), /设备地址无效/)
  await assert.rejects(HttpTransport.probe('10.0.0.4', {fetchImpl: async () => {
    throw new TypeError('Failed to fetch')
  }}), /无法访问 10\.0\.0\.4.*同一网络/)
  await assert.rejects(HttpTransport.probe('10.0.0.4', {fetchImpl: async () =>
    new Response('<html>wrong device</html>')}), /数据格式异常/)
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

test('device defaults prefer non-loopback HTTP hosts and retain eight distinct recent addresses', () => {
  const data = new Map()
  const storage = {getItem: key => data.get(key), setItem: (key, value) => data.set(key, value)}
  const key = 'studio.http.ips.v1'
  data.set(key, 'broken')
  assert.equal(defaultDeviceIp({}, storage), '192.168.4.1')
  for (let i = 1; i <= 10; i++) saveRecentIp('192.168.0.' + i, storage)
  saveRecentIp('http://192.168.0.6/', storage)
  const expected = [6,10,9,8,7,5,4,3].map(n => '192.168.0.' + n)
  assert.deepEqual(JSON.parse(data.get(key)), expected)
  assert.deepEqual(loadRecentIps(storage), expected)
  for (const origin of ['http://localhost:8175', 'http://127.0.0.1', 'http://[::1]:8175', 'https://studio.test']) {
    assert.equal(defaultDeviceIp(new URL(origin), storage), expected[0])
  }
  assert.equal(defaultDeviceIp(new URL('http://meter.local:8080'), storage), 'meter.local:8080')
  assert.equal(defaultDeviceIp({protocol: 'http:', origin: 'http://192.168.4.1'}, storage), '192.168.4.1')
  saveRecentIp('https://meter.local/path', storage)
  assert.equal(defaultDeviceIp({}, storage), 'https://meter.local')
  assert.deepEqual(loadRecentIps({getItem() { throw new Error('denied') }}), [])
})

test('HTTP probe fetches only status, validates origin and response, and aborts on timeout', async () => {
  const calls = []
  const fetchImpl = async (url, opts) => {
    calls.push([url, opts.method])
    return {ok: true, json: async () => ({meter: {sensor: 'INA228', bus_voltage_v: 23}})}
  }
  const result = await HttpTransport.probe('meter.local:8080/path', {fetchImpl})
  assert.deepEqual([result.ok, result.origin, result.status.sensor, result.status.voltageV, result.status.transportSource],
    [true, 'http://meter.local:8080', 'INA228', 23, 'http'])
  await assert.rejects(HttpTransport.probe('meter.local', {fetchImpl, pageOrigin: 'https://studio.test'}), /Mixed Content/)
  await assert.rejects(HttpTransport.probe('ftp://meter', {fetchImpl}))
  assert.deepEqual(calls, [['http://meter.local:8080/api/v1/status', 'GET']])
  await assert.rejects(HttpTransport.probe('meter', {fetchImpl: async () => ({
    ok: false, json: async () => ({result: 'NOT_READY'}),
  })}), {code: 'NOT_READY'})
  await assert.rejects(HttpTransport.probe('meter', {timeoutMs: 5, fetchImpl: (_, {signal}) =>
    new Promise((_, reject) => signal.addEventListener('abort', () => reject(signal.reason)))}),
    {name:'AbortError',message:/访问 meter 超时.*同一网络/})
})

test('HTTP disconnect aborts outstanding fetch and drops the old session', async () => {
  let signal
  const http = new HttpTransport({fetchImpl: async (_, options) => {
    signal = options.signal
    return new Promise((_, reject) => signal.addEventListener('abort', () => reject(signal.reason)))
  }})
  const request = assert.rejects(http.connect({baseUrl: 'localhost'}), {name:'AbortError',message:/已断开/})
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
  const http = new HttpTransport({pageOrigin: 'http://localhost', onWaveform: (points, meta) => {
    waves.push({points, meta})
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
    assert.deepEqual(waves[0].points.map(p => [p.tsMs, p.voltageV, p.currentA, p.powerW]), [[10,20,-5,-120], [10,24,5,120]])
    assert.deepEqual(waves[0].meta, {seq: 8, bucketSpanMs: 100})
    await http.setStreamInterval(0)
    await http.setOutput(true)
    await http.emergencyStop()
    await assert.rejects(http.clearFault(), {code: 'LOCAL_CONFIRM_REQUIRED'})
    await http.resetEnergy()
    assert.deepEqual(http.session.tracker, {})
    assert.deepEqual(http.session.envelope, [])
    assert.deepEqual(waves.at(-1), {points: [], meta: null})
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

test('HTTP diagnostics, settings, Wi-Fi, remote pairing and display match firmware routes', async t => {
  const calls = []
  const http = new HttpTransport({fetchImpl: async (url, opts) => {
    const path = new URL(url).pathname
    calls.push([path, opts.method, opts.body && JSON.parse(opts.body)])
    return {ok: true, json: async () => path.endsWith('/diagnostics') ? diagnostics : {ok: true}}
  }})
  await http.connect({baseUrl: 'meter.local', intervalMs: 0})
  t.after(() => http.disconnect())
  const diag = await http.getDiagnostics()
  assert.deepEqual([diag.gpio10Command, diag.gpio10Level], [true, false])
  assert.deepEqual([diag.uptimeMs, diag.rotation, diag.lowSamples], [2345, 270, [0, 1, 2, 3]])
  await http.updateSettings({wifi_mode: 'sta', rotation: 90, has_ap_pass: true})
  await http.configureWifi(wifi)
  await http.setWifi('ap')
  await http.setPairing(true)
  await http.setPairing(0)
  await http.forgetRemote()
  await http.controlDisplay('diag_toggle')
  await assert.rejects(http.controlDisplay('invalid'))
  await assert.rejects(http.configureWifi({ap_ssid: ''}))
  assert.deepEqual(calls.slice(2), [
    ['/api/v1/diagnostics', 'GET', undefined],
    ['/api/v1/settings', 'PUT', {wifi_mode: 'sta', rotation: 90}],
    ['/api/v1/wifi', 'POST', wifi], ['/api/v1/wifi', 'POST', {mode: 'ap'}],
    ['/api/v1/remote/pair', 'POST', {enabled: true}], ['/api/v1/remote/pair', 'POST', {enabled: false}],
    ['/api/v1/remote/pair', 'POST', {enabled: false, clear_peer: true}],
    ['/api/v1/display', 'POST', {action: 'diag_toggle'}],
  ])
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

test('demo meter, Wi-Fi credentials, pairing window and peer state follow controls', async t => {
  const demo = new DemoTransport()
  t.after(() => demo.disconnect())
  const {settings} = await demo.connect()
  const point = demo.step()
  assert.deepEqual([point.sensor, point.sensorOnline, point.shuntVoltageV, point.pollHz, point.mac],
    ['INA228', true, point.currentA * 0.0005, 500, 'AA:BB:CC:DD:EE:01'])
  assert.ok(point.onDurationMs > 0 && point.activeRuntimeMs > 0 && point.validSamples > 0)
  await demo.emergencyStop()
  assert.equal((await demo.getStatus()).onDurationMs, 0)
  await demo.resetEnergy()
  assert.equal((await demo.getStatus()).activeRuntimeMs, 0)
  assert.deepEqual([settings.ap_ssid, settings.sta_ssid, settings.has_ap_pass, settings.has_sta_pass],
    ['PowerMeter', '', true, false])
  assert.deepEqual([settings.otp_ext_c, settings.ocp_debounce_ms, settings.ovp_debounce_ms,
    settings.uvp_debounce_ms, settings.sensor_stale_timeout_ms, settings.enable_min_interval_ms],
    [80, 0, 0, 50, 250, 300])
  await demo.configureWifi({...wifi, ap_pass: ''})
  const next = await demo.getSettings(), sta = await demo.getStatus()
  assert.deepEqual([next.wifi_mode, next.has_sta_pass, next.has_ap_pass, sta.ssid, sta.httpRunning],
    ['sta', true, false, wifi.sta_ssid, true])
  assert.ok(sta.rssi < 0 && !('sta_pass' in next) && !('ap_pass' in next))
  await demo.configureWifi({enabled: false})
  assert.equal((await demo.getStatus()).wifiEnabled, false)
  await demo.configureWifi({enabled: true})
  assert.equal((await demo.getStatus()).wifiMode, 'sta')
  await demo.setWifi('ap')
  const ap = await demo.getStatus()
  assert.deepEqual([ap.apRunning, ap.staClients, ap.ssid, ap.espnowReady], [true, 1, 'PowerMeter', true])
  await assert.rejects(demo.configureWifi({ap_pass: 'short'}))
  await demo.setPairing(true)
  const remote = await demo.getStatus()
  assert.ok(remote.pairingActive && remote.remotePaired && remote.remoteLinked)
  assert.ok(remote.remoteMac && remote.remoteRssi < 0 && remote.remoteSessionId)
  await demo.setPairing(false)
  assert.equal((await demo.getStatus()).pairingActive, false)
  assert.equal((await demo.getStatus()).remotePaired, true)
  await demo.forgetRemote()
  const forgotten = await demo.getStatus()
  assert.deepEqual([forgotten.remotePaired, forgotten.remoteLinked, forgotten.remoteMac,
    forgotten.remoteSessionId, forgotten.remoteLeaseActive, forgotten.remoteLeaseRemainingMs],
    [false, false, '', 0, false, 0])
})

test('demo diagnostics follow rotation, five pages and diagnostic mode', async t => {
  const demo = new DemoTransport()
  t.after(() => demo.disconnect())
  await demo.connect()
  demo.step()
  const initial = await demo.getDiagnostics()
  assert.deepEqual([initial.gpio10Command, initial.gpio10Level], [true, null])
  assert.ok(initial.ready && initial.uptimeMs > 0 && initial.fps > 0)
  assert.deepEqual([initial.mode, initial.page, initial.rotation], [1, 0, 90])
  await demo.controlDisplay('rotate')
  assert.equal((await demo.getStatus()).rotation, 270)
  assert.equal((await demo.getDiagnostics()).rotation, 270)
  assert.equal((await demo.getSettings()).rotation, 270)
  await demo.updateSettings({rotation: 90})
  assert.equal((await demo.getDiagnostics()).rotation, 90)
  for (const [action, page, mode] of [['next', 1, 1], ['prev', 0, 1], ['prev', 4, 1], ['next', 0, 1],
    ['diag_on', 0, 2], ['diag_off', 0, 1], ['diag_toggle', 0, 2], ['next', 0, 1]]) {
    await demo.controlDisplay(action)
    const diag = await demo.getDiagnostics()
    assert.deepEqual([diag.page, diag.mode], [page, mode])
  }
  await demo.controlDisplay('reinit')
  await demo.controlDisplay('beep')
  await assert.rejects(demo.controlDisplay('invalid'))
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

test('monitor counts pulse crossings independently of reporting and energy reset', async () => {
  const sim = new DemoTransport({scenario:'pulse_load'})
  sim.sample(0)
  await sim.setStreamInterval(200)
  await sim.setMonitor({action:'start',power:100,current:5})
  for (let i = 0; i < 110; i++) sim.step()
  await sim.resetEnergy()
  await sim.setMonitor({action:'stop'})
  for (let i = 0; i < 110; i++) sim.step()
  const {monitor} = await sim.getStatus()
  assert.equal(monitor.power.count,2)
  assert.equal(monitor.current.count,2)
  assert.equal(monitor.voltage.count,0)
  assert.equal(monitor.samples,110)
  assert.ok(monitor.power.peak > 180)
  await sim.setMonitor({action:'reset'})
  assert.equal((await sim.getStatus()).monitor.samples,0)
})
