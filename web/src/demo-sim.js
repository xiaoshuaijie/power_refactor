import {checkResponse, normalizeCalibration, normalizeSettings, normalizeTelemetry} from './protocol.js'
import {validateCalibration} from './calibration.js'

export const DEMO_SCENARIOS = Object.freeze({
  motor_burst: '6S 电池与无刷电机',
  pulse_load: '周期脉冲负载',
  steady_dc: '恒流放电',
  ocp_fault: '过流保护演示',
})

const stepMs = 20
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

export class DemoTransport {
  constructor({onTelemetry, onText, scenario = 'motor_burst'} = {}) {
    Object.assign(this, {onTelemetry, onText, scenario})
    this.settings = {
      ovp_v: 60, uvp_v: 0, uvp_enabled: false, ocp_a: 40, otp_c: 85, remote_lease_ms: 1500,
      buzzer_mute: false, allow_remote_enable: true, allow_remote_fault_clear: false,
      espnow_channel: 1, remote_estop_lease_required: false, wifi_mode: 'off',
    }
    this.calibration = {shunt_gain: 1, voltage_gain: 1, current_offset_a: 0, voltage_offset_v: 0}
    this.device = {
      board: 'pro', valid: true, ts_ms: 0, seq: 0, hz: 50, die_temp_c: 26, mah: 0, mwh: 0,
      state: 'ON', output_enabled: true, enable_epoch: 1, source: 'local_ui', fault: 'NONE',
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
      d.mah += (d.i_a + i) * dt / 7200
      d.mwh += (d.p_w + p) * dt / 7200
      d.die_temp_c += (26 + 0.035 * amps * volts - d.die_temp_c) * (1 - Math.exp(-dt / 8000))
    }
    Object.assign(d, {i_a: i, v_v: v, p_w: p, buzzer_muted: s.buzzer_mute,
      wifi: s.wifi_mode, channel: s.espnow_channel, ip: s.wifi_mode === 'off' ? '' : '192.168.4.1'})
    this.protect(dt)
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
      if (!active || (fault === 'UNDER_VOLTAGE' && this.underMs < 50)) continue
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
    this.device.mah = this.device.mwh = 0
    this.tracker = {}
    this.sample(0)
    return ok()
  }
  async updateSettings(patch) {
    const fields = normalizeSettings(patch)
    if (!Object.keys(fields).length || Object.keys(fields).some(k => typeof fields[k] !== typeof this.settings[k])) {
      reject('INVALID_ARG')
    }
    if ('uvp_v' in fields) fields.uvp_enabled ??= fields.uvp_v > 0
    const next = {...this.settings, ...fields}
    if (!validSettings(next)) reject('INVALID_ARG')
    this.settings = next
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
  setWifi(mode) { return this.updateSettings({wifi_mode: mode}) }
  async setPairing(enabled) {
    this.device.remote_paired = this.device.remote_linked = enabled
    this.device.remote_mode = enabled ? 'portable' : 'none'
    this.sample(0)
    return ok()
  }
  sendBench(subcmd = 'status') { return this.sendRawLine('bench ' + subcmd) }
  async sendRawLine(text) {
    this.onText?.('[Demo] ' + (text === 'status' ? JSON.stringify(this.device) : text))
    return ok()
  }
}
