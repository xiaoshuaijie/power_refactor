import {checkResponse, normalizeCalibration, normalizeDiagnostics, normalizeTelemetry,
  settingsPatch, validateDisplayAction, wifiConfigPatch} from './protocol.js'
import {validateCalibration} from './calibration.js'

export const DEMO_SCENARIOS = Object.freeze({
  motor_burst: '6S 电池与无刷电机',
  pulse_load: '周期脉冲负载',
  steady_dc: '恒流放电',
  ocp_fault: '过流保护演示',
})

const stepMs = 20
const normalMode = 1, diagnosticMode = 2, pageCount = 5
const ok = () => ({result: 'OK'})
const reject = result => checkResponse({result})

function loadCurrent(scenario, ms) {
  const t = ms / 1000
  switch (scenario) {
    case 'pulse_load': return ms % 2000 < 1000 ? 8 : 1
    case 'steady_dc': return 2 + 0.001 * Math.sin(13 * t)
    case 'ocp_fault': return ms >= 1000 && ms < 1200 ? 54 : 3
    case 'motor_burst': {
      const phase = t % 6
      if (phase >= 4) return 0.08
      // Startup inrush, varying shaft load and sampled PWM ripple.
      return 7 + 20 * Math.exp(-phase / 0.18) + 2 * Math.sin(4 * phase)
        + 0.45 * Math.sin(2 * Math.PI * 16013 * t)
    }
  }
}

function validSettings(s) {
  return s.ovp_v > 0 && s.ovp_v <= 100 && s.uvp_v >= 0 && s.uvp_v < s.ovp_v &&
    s.ocp_a > 0 && s.ocp_a <= 500 && s.otp_c > 0 && s.otp_c <= 150 &&
    Number.isInteger(s.remote_lease_ms) && s.remote_lease_ms >= 200 && s.remote_lease_ms <= 60000 &&
    Number.isInteger(s.espnow_channel) && s.espnow_channel >= 1 && s.espnow_channel <= 14 &&
    ['ap', 'sta', 'off'].includes(s.wifi_mode)
}

function newMonitor(limits = {}, session = 0) {
  const channel = key => ({limit:limits[key] ?? null, peak:0, count:0, above:false, over_ms:0, over_samples:0, events:[]})
  return {running:limits.action === 'start', session, samples:0, power:channel('power'),
    voltage:channel('voltage'), current:channel('current')}
}

function finishEvent(channel) {
  if (!channel.above) return
  channel.events.push(channel.active)
  channel.active.push(channel.active[0]+channel.active[1])
  delete channel.active
  channel.above = false
}

export class DemoTransport {
  constructor({onTelemetry, onText, scenario = 'motor_burst'} = {}) {
    Object.assign(this, {onTelemetry, onText, scenario})
    this.settings = {
      ovp_v: 60, uvp_v: 0, uvp_enabled: false, ocp_a: 40, otp_c: 85, remote_lease_ms: 1500,
      buzzer_mute: false, allow_remote_enable: true, allow_remote_fault_clear: false,
      espnow_channel: 1, remote_estop_lease_required: false, wifi_mode: 'off',
      rotation: 90, ap_ssid: 'PowerMeter', sta_ssid: '', has_ap_pass: true, has_sta_pass: false,
      otp_ext_c: 80, ocp_debounce_ms: 0, ovp_debounce_ms: 0, uvp_debounce_ms: 50,
      sensor_stale_timeout_ms: 250, enable_min_interval_ms: 300,
    }
    this.calibration = {shunt_gain: 1, voltage_gain: 1, current_offset_a: 0, voltage_offset_v: 0}
    this.device = {
      monitor: newMonitor(),
      board: 'pro', valid: true, ts_ms: 0, seq: 0, hz: 50, die_temp_c: 26, mah: 0, mwh: 0,
      state: 'ON', output_enabled: true, enable_epoch: 1, source: 'local_ui', fault: 'NONE',
      sensor: 'INA228', sensor_online: true, poll_hz: 500, valid_samples: 1,
      on_duration_ms: 0, active_runtime_ms: 0, wifi: 'off', mac: 'AA:BB:CC:DD:EE:01',
      pairing_active: false, remote_paired: false, remote_linked: false, remote_mode: 'none',
      remote_mac: '', remote_rssi: 0, remote_session_id: 0,
      remote_lease_active: false, remote_lease_remaining_ms: 0,
    }
    this.display = {
      ready: true, mode: normalMode, page: 0, fps: 25, frame_ms: 40, reset_reason: 1,
      ui_stack_free: 4096, input_stack_free: 2048, left_clicks: 0, right_clicks: 0,
      errors: 0, last_error: 0, failed_y: -1, low_mask: 0, low_samples: [0, 0, 0, 0],
    }
    this.tracker = {}
    this.startMs = 0
  }

  async connect({scenario = this.scenario, intervalMs = stepMs} = {}) {
    if (this.timer) throw new Error('仿真已连接')
    await this.setScenario(scenario)
    await this.setStreamInterval(intervalMs)
    const status = this.sample(0)
    this.timer = setInterval(() => this.step(), stepMs)
    return {status, settings: {...this.settings}, calibration: {...this.calibration}}
  }
  async disconnect() { clearInterval(this.timer); this.timer = null }
  async setScenario(scenario) {
    if (!Object.hasOwn(DEMO_SCENARIOS, scenario)) reject('INVALID_ARG')
    this.scenario = scenario
    this.startMs = this.device.ts_ms
    this.underMs = 0
    return ok()
  }
  async setStreamInterval(ms) {
    if (!Number.isInteger(ms) || ms < 0) reject('INVALID_ARG')
    this.intervalMs = ms === 0 ? 0 : Math.min(10000, Math.max(stepMs, ms))
    this.untilReport = this.intervalMs
    return ok()
  }

  // Fixed physics step, independent of the requested reporting interval.
  step() {
    this.untilReport -= stepMs
    const report = this.intervalMs > 0 && this.untilReport <= 0
    if (report) this.untilReport += this.intervalMs
    return this.sample(stepMs, report)
  }

  sample(dt, report = true) {
    const d = this.device, c = this.calibration, s = this.settings
    d.ts_ms += dt
    d.seq++
    const amps = d.output_enabled ? loadCurrent(this.scenario, d.ts_ms - this.startMs) : 0
    const volts = 24 - 0.045 * amps - Math.min(4, Math.max(0, d.mah) * 0.0008)
    const i = amps * c.shunt_gain + c.current_offset_a
    const v = volts * c.voltage_gain + c.voltage_offset_v
    const p = v * i
    if (dt) {
      d.active_runtime_ms += dt
      d.valid_samples += dt * d.hz / 1000
      d.mah += (d.i_a + i) * dt / 7200
      d.mwh += (d.p_w + p) * dt / 7200
      d.die_temp_c += (26 + 0.035 * amps * volts - d.die_temp_c) * (1 - Math.exp(-dt / 8000))
    }
    const ap = d.wifi === 'ap', sta = d.wifi === 'sta' && !!s.sta_ssid
    if (d.ts_ms >= this.pairingDeadline) d.pairing_active = false
    Object.assign(d, {i_a: i, v_v: v, p_w: p, shunt_v: i * 0.0005, buzzer_muted: s.buzzer_mute,
      rotation: s.rotation, channel: s.espnow_channel, ip: ap ? '192.168.4.1' : sta ? '192.168.1.42' : '',
      ssid: ap ? s.ap_ssid : sta ? s.sta_ssid : '', rssi: sta ? -48 : 0, sta_clients: ap ? 1 : 0,
      ap_running: ap, http_running: ap || sta, espnow_ready: d.wifi !== 'off' || d.pairing_active || d.remote_linked})
    if (d.monitor.running && dt) {
      const m = d.monitor
      m.samples++
      for (const [channel,value] of [[m.power,Math.abs(p)], [m.voltage,v], [m.current,Math.abs(i)]]) {
        const over = channel.limit != null && value > channel.limit
        if (channel.above) {
          channel.over_ms += dt
          channel.active[1] += dt
          if (!over) finishEvent(channel)
        }
        if (over) {
          if (!channel.above) {
            channel.count++
            channel.active = [d.ts_ms-m.session,0,value,0]
          }
          channel.over_samples++
          channel.active[3]++
          channel.active[2] = Math.max(channel.active[2],value)
        }
        channel.above = over
        channel.peak = Math.max(channel.peak,value)
      }
    }
    this.protect(dt)
    d.on_duration_ms = d.output_enabled ? d.on_duration_ms + dt : 0
    this.status = normalizeTelemetry(d, 'demo', this.tracker)
    if (report || this.justTripped) this.onTelemetry?.(this.status)
    return this.status
  }

  protect(dt) {
    const d = this.device, s = this.settings
    const low = s.uvp_enabled && s.uvp_v > 0 && d.v_v < s.uvp_v
    this.underMs = low && d.output_enabled ? this.underMs + dt : 0
    const limits = [
      ['OVER_CURRENT', Math.abs(d.i_a) > s.ocp_a, d.i_a, s.ocp_a],
      ['OVER_VOLTAGE', d.v_v > s.ovp_v, d.v_v, s.ovp_v],
      ['UNDER_VOLTAGE', low, d.v_v, s.uvp_v],
      ['OVER_TEMP_DIE', d.die_temp_c > s.otp_c, d.die_temp_c, s.otp_c],
    ]
    this.justTripped = false
    if (d.state === 'FAULT_LATCHED') {
      d.condition_cleared = !limits.find(([code]) => code === d.fault)[1]
      return
    }
    for (const [fault, active, peak, threshold] of limits) {
      if (!active || (fault === 'UNDER_VOLTAGE' && this.underMs < s.uvp_debounce_ms)) continue
      this.justTripped = true
      d.enable_epoch++
      Object.assign(d, {state: 'FAULT_LATCHED', output_enabled: false, source: 'protection',
        fault, fault_peak: peak, fault_threshold: threshold, condition_cleared: false, local_confirmed: false})
      break
    }
  }

  async getStatus() { return this.status }
  async getSettings() { return {...this.settings} }
  async getCalibration() { return {...this.calibration} }
  async getDiagnostics() {
    const uptime_ms = this.device.ts_ms
    return normalizeDiagnostics({...this.display, uptime_ms, rotation: this.settings.rotation,
      gpio10_command: this.device.output_enabled,
      frames: Math.floor(uptime_ms / this.display.frame_ms)})
  }
  async setOutput(enabled) {
    const d = this.device
    if (typeof enabled !== 'boolean') reject('INVALID_ARG')
    if (enabled && d.state === 'FAULT_LATCHED') reject('FAULT_LATCHED')
    if (enabled && !d.output_enabled) this.startMs = d.ts_ms
    if (!enabled) d.enable_epoch++
    d.output_enabled = enabled
    if (d.state !== 'FAULT_LATCHED') {
      d.state = enabled ? 'ON' : 'OFF'
      d.source = 'local_ui'
    }
    this.sample(0)
    return ok()
  }
  emergencyStop() { return this.setOutput(false) }
  // The demo acts as the local UI. Clearing a latch never re-enables the load.
  async clearFault() {
    const d = this.device
    if (d.state !== 'FAULT_LATCHED') return ok()
    if (!d.condition_cleared) reject('FAULT_ACTIVE')
    d.enable_epoch++
    Object.assign(d, {state: 'OFF', source: 'local_ui', fault: 'NONE', fault_peak: 0,
      fault_threshold: 0, local_confirmed: true})
    this.sample(0)
    return ok()
  }
  async resetEnergy() {
    this.device.mah = this.device.mwh = this.device.active_runtime_ms = 0
    this.tracker = {}
    this.sample(0)
    return ok()
  }
  async updateSettings(patch) {
    let fields
    try { fields = settingsPatch(patch) } catch { reject('INVALID_ARG') }
    return this.applySettings(fields)
  }
  applySettings({ap_pass, sta_pass, ...fields}, enabled) {
    if ('uvp_v' in fields) fields.uvp_enabled ??= fields.uvp_v > 0
    const next = {...this.settings, ...fields}
    if (!validSettings(next)) reject('INVALID_ARG')
    if (ap_pass !== undefined) next.has_ap_pass = !!ap_pass
    if (sta_pass !== undefined) next.has_sta_pass = !!sta_pass
    if (enabled !== undefined || fields.wifi_mode !== undefined) {
      const mode = next.wifi_mode === 'off' ? 'ap' : next.wifi_mode
      this.device.wifi = enabled === false || fields.wifi_mode === 'off' ? 'off' : mode
    }
    this.settings = next
    this.sample(0)
    return ok()
  }
  async getMonitorHistory({channel,session,since=0}) {
    const m = this.device.monitor
    const c = m[channel]
    if (session !== m.session || !c?.events) reject('INVALID_ARG')
    const total = c.count - Number(c.above)
    const next = Math.min(total,since+40)
    return {session,total,next,events:c.events.slice(since,next)}
  }
  async setMonitor(body) {
    const m = this.device.monitor
    if (body.action === 'stop') {
      m.running = false
      for (const c of [m.power,m.voltage,m.current]) finishEvent(c)
    } else {
      if (m.running || !['start','reset'].includes(body.action)) reject('INVALID_ARG')
      this.device.monitor = newMonitor(body,this.device.ts_ms)
    }
    this.sample(0)
    return ok()
  }
  async updateCalibration(cal) {
    const fields = normalizeCalibration(cal)
    const next = {...this.calibration, ...fields}
    if (!Object.keys(fields).length || !validateCalibration(next).valid) reject('INVALID_ARG')
    this.calibration = next
    this.sample(0)
    return ok()
  }
  async configureWifi(cfg) {
    const {enabled, mode, ...fields} = wifiConfigPatch(cfg)
    if (mode !== undefined) fields.wifi_mode = mode
    return this.applySettings(fields, enabled)
  }
  async setWifi(mode) { return this.configureWifi({mode}) }
  async setPairing(enabled) {
    this.device.pairing_active = !!enabled
    this.pairingDeadline = this.device.ts_ms + 30000
    // Simulate a nearby portable remote. Closing the window keeps the peer.
    if (enabled) Object.assign(this.device, {remote_paired: true, remote_linked: true,
      remote_mode: 'portable', remote_mac: 'AA:BB:CC:DD:EE:02', remote_rssi: -42, remote_session_id: 1})
    this.sample(0)
    return ok()
  }
  async forgetRemote() {
    Object.assign(this.device, {remote_paired: false, remote_linked: false, remote_mode: 'none',
      remote_mac: '', remote_rssi: 0, remote_session_id: 0})
    return this.setPairing(false)
  }
  async controlDisplay(action) {
    validateDisplayAction(action)
    const display = this.display
    switch (action) {
      case 'prev': case 'next':
        if (display.mode === diagnosticMode) display.mode = normalMode
        else display.page = (display.page + (action === 'next' ? 1 : -1) + pageCount) % pageCount
        break
      case 'rotate': this.settings.rotation = this.settings.rotation === 90 ? 270 : 90; break
      case 'diag_on': display.mode = diagnosticMode; break
      case 'diag_off': display.mode = normalMode; break
      case 'diag_toggle': display.mode = display.mode === diagnosticMode ? normalMode : diagnosticMode; break
      case 'reinit': Object.assign(display, {ready: true, last_error: 0, failed_y: -1}); break
      case 'beep': this.onText?.('[Demo] 蜂鸣器提示音'); break
    }
    this.sample(0)
    return ok()
  }
  sendBench(subcmd = 'status') { return this.sendRawLine('bench ' + subcmd) }
  async sendRawLine(text) {
    this.onText?.('[Demo] ' + (text === 'status' ? JSON.stringify(this.device) : text))
    return ok()
  }
}
