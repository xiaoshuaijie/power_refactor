// Keys are the wire strings returned by app_types.hpp::ToString.
export const COMMAND_RESULT_LABELS = Object.freeze({
  OK: '执行成功', FAULT_LATCHED: '故障已锁存', FAULT_ACTIVE: '故障条件尚未消除',
  LOCAL_CONFIRM_REQUIRED: '需要本机确认', STALE_EPOCH: '开通代次已过期，请刷新状态',
  RATE_LIMITED: '开通请求过于频繁', NOT_READY: '系统未就绪或正在自检',
  INVALID_ARG: '参数无效', FORBIDDEN: '控制策略禁止此操作', QUEUE_FULL: '指令队列已满',
  TIMEOUT: '设备执行超时', STORAGE_ERR: '持久化存储失败',
})

export const FAULT_CODE_LABELS = Object.freeze({
  NONE: '无故障，无需处理',
  OVER_CURRENT: '过流保护，请检查负载短路和启动电流',
  OVER_VOLTAGE: '过压保护，请核对电源电压和过压阈值',
  UNDER_VOLTAGE: '欠压保护，请检查电池余量和线缆压降',
  OVER_TEMP_DIE: '芯片结温过高，请检查散热和负载',
  OVER_TEMP_EXT: '外部温度过高，请检查探头和散热',
  SENSOR_OFFLINE: '传感器离线，请检查供电和总线连接',
  SENSOR_STALE: '采样超时，请检查传感器通信和采样频率',
  REMOTE_LEASE_TIMEOUT: '遥控租约超时，请检查遥控器电源和无线链路',
  REMOTE_ESTOP: '遥控急停，请排查急停原因并在本机确认',
  SELF_TEST_FAILED: '上电自检失败，请检查板型和传感器连接',
  SENSOR_OVERFLOW: '计量数据溢出，请核对负载和传感器量程',
  SENSOR_MEMORY: '传感器内部校验失败，请检查供电和传感器',
  SENSOR_ID: '传感器型号不匹配，请核对板型、器件型号和 I²C 地址',
})
const faults = Object.keys(FAULT_CODE_LABELS)
const num = (value, fallback = 0) => Number.isFinite(value) ? value : fallback
export const DISPLAY_ACTIONS = Object.freeze(['prev', 'next', 'rotate', 'diag_on', 'diag_off', 'diag_toggle', 'reinit', 'beep'])

export function validateDisplayAction(action) {
  if (!DISPLAY_ACTIONS.includes(action)) throw new Error('无效的屏幕操作，请选择：' + DISPLAY_ACTIONS.join('、'))
  return action
}

export function normalizeDiagnostics(raw = {}) {
  return {
    uptimeMs: num(raw.uptime_ms), ready: !!raw.ready, mode: num(raw.mode), page: num(raw.page),
    fps: num(raw.fps), frameMs: num(raw.frame_ms), frames: num(raw.frames), errors: num(raw.errors),
    lastError: num(raw.last_error), failedY: num(raw.failed_y, -1), resetReason: num(raw.reset_reason),
    leftClicks: num(raw.left_clicks), rightClicks: num(raw.right_clicks),
    uiStackFree: num(raw.ui_stack_free), inputStackFree: num(raw.input_stack_free),
    lowMask: num(raw.low_mask), lowSamples: Array.from({length: 4}, (_, i) => num(raw.low_samples?.[i])),
    gpio10Command: typeof raw.gpio10_command === 'boolean' ? raw.gpio10_command : null,
    gpio10Level: typeof raw.gpio10_level === 'boolean' ? raw.gpio10_level : null,
    rotation: raw.rotation === 270 ? 270 : 90,
  }
}

// A tracker belongs to one device session. Reset it after reset_energy.
export function normalizeTelemetry(raw, transportSource = 'usb', prevTracker = {}, now = () => performance.now()) {
  const p = raw.power ?? raw
  const m = raw.meter ?? raw
  const n = raw.net ?? raw
  const v = m.v_v ?? m.bus_voltage_v
  const i = m.i_a ?? m.current_a
  const w = m.p_w ?? m.power_w
  const valid = m.valid === true && [v, i, w].every(Number.isFinite)
  const wifiMode = n.mode ?? n.wifi ?? 'off'
  const fault = p.fault ?? faults[p.fault_code] ?? 'NONE'
  const ts = m.ts_ms ?? raw.ts_ms
  const tracker = prevTracker ?? {}
  const peak = (reported, last, value) => num(reported, Math.max(num(last), valid ? value : 0))
  const peaks = {
    peakV: peak(m.peak_v, tracker.peakV, v),
    peakI: peak(m.peak_i, tracker.peakI, Math.abs(i)),
    peakP: peak(m.peak_p, tracker.peakP, Math.abs(w)),
  }
  Object.assign(tracker, peaks)
  const hasDieTemp = m.has_die_temp !== false && Number.isFinite(m.die_temp_c)
  return {
    tsMs: Number.isFinite(ts) ? ts : num(now()), seq: num(m.seq), valid,
    board: raw.board ?? 'unknown', state: p.state ?? 'UNKNOWN',
    outputEnabled: p.output_enabled === true, enableEpoch: num(p.enable_epoch),
    source: p.last_source ?? p.source ?? 'none', fault, faultCode: num(p.fault_code, faults.indexOf(fault)),
    faultPeak: num(p.fault_peak), faultThreshold: num(p.fault_threshold),
    conditionCleared: !!p.condition_cleared, localConfirmed: !!p.local_confirmed,
    buzzerMuted: !!p.buzzer_muted, remoteLeaseActive: !!p.remote_lease_active,
    remoteLeaseRemainingMs: num(p.remote_lease_remaining_ms),
    sensor: m.sensor ?? 'NONE', sensorOnline: !!(p.sensor_online ?? m.sensor_online ?? valid),
    shuntVoltageV: num(m.shunt_voltage_v ?? m.shunt_v),
    onDurationMs: num(p.on_duration_ms ?? raw.on_duration_ms),
    activeRuntimeMs: num(m.active_runtime_ms ?? raw.active_runtime_ms),
    pollHz: num(m.poll_hz ?? raw.poll_hz), validSamples: num(m.valid_samples ?? raw.valid_samples),
    rotation: raw.rotation === 270 || p.rotation === 270 ? 270 : 90,
    voltageV: num(v), currentA: num(i), powerW: num(w),
    dieTempC: hasDieTemp ? m.die_temp_c : null, hasDieTemp,
    chargeMah: num(m.mah ?? m.charge_mah), energyMwh: num(m.mwh ?? m.energy_mwh),
    sampleAgeMs: num(m.age_ms ?? m.sample_age_ms), effectiveHz: num(m.hz ?? m.effective_hz),
    monitor: raw.monitor, ...peaks, wifiEnabled: n.wifi_enabled ?? wifiMode !== 'off', wifiMode,
    mac: n.mac ?? '', ssid: n.ssid ?? '', rssi: num(n.rssi), staClients: num(n.sta_clients),
    apRunning: !!n.ap_running, httpRunning: !!n.http_running, espnowReady: !!n.espnow_ready,
    pairingActive: !!n.pairing_active, remoteMac: n.remote_mac ?? '',
    remoteRssi: num(n.remote_rssi), remoteSessionId: num(n.remote_session_id),
    ip: n.ip ?? '', channel: num(n.channel), remotePaired: !!n.remote_paired,
    remoteLinked: !!n.remote_linked, remoteMode: n.remote_mode ?? 'none', transportSource,
  }
}

// Keep configuration in wire units and spelling for both read and write.
// Passwords are write-only. Older firmware may omit individual settings.
const commonSettings = ['ovp_v', 'uvp_v', 'uvp_enabled', 'ocp_a', 'otp_c', 'remote_lease_ms',
  'buzzer_mute', 'allow_remote_enable', 'allow_remote_fault_clear', 'espnow_channel',
  'wifi_mode', 'rotation', 'ap_ssid', 'sta_ssid']
const settingsKeys = [...commonSettings, 'remote_estop_lease_required', 'has_ap_pass', 'has_sta_pass',
  'otp_ext_c', 'ocp_debounce_ms', 'ovp_debounce_ms', 'uvp_debounce_ms', 'sensor_stale_timeout_ms',
  'enable_min_interval_ms']
const writableSettings = [...commonSettings, 'ap_pass', 'sta_pass']
const wifiKeys = ['enabled', 'mode', 'ap_ssid', 'ap_pass', 'sta_ssid', 'sta_pass']
const encoder = new TextEncoder()
const calibrationKeys = ['shunt_gain', 'voltage_gain', 'current_offset_a', 'voltage_offset_v']
function pick(obj, keys) {
  return Object.fromEntries(keys.filter(k => Object.hasOwn(obj, k)).map(k => [k, obj[k]]))
}
export const normalizeSettings = raw => pick(raw.settings ?? raw, settingsKeys)
export const normalizeCalibration = raw => pick(raw.calibration ?? raw, calibrationKeys)

function validField(key, value) {
  switch (key) {
    case 'mode': case 'wifi_mode': return ['ap', 'sta', 'off'].includes(value)
    case 'rotation': return value === 90 || value === 270
    case 'enabled': case 'uvp_enabled': case 'buzzer_mute':
    case 'allow_remote_enable': case 'allow_remote_fault_clear': return typeof value === 'boolean'
    case 'remote_lease_ms': case 'espnow_channel': return Number.isInteger(value)
    case 'ap_ssid': case 'sta_ssid': case 'ap_pass': case 'sta_pass': {
      if (typeof value !== 'string') return false
      const bytes = encoder.encode(value).length
      if (key.endsWith('_pass')) return bytes === 0 || (bytes >= 8 && bytes <= 64)
      return bytes <= 32 && (key === 'sta_ssid' || bytes > 0)
    }
    default: return Number.isFinite(value)
  }
}

// Empty USB patches turn into reads. Validate before JSON turns non-finite numbers into null.
function validatedPatch(input, keys) {
  const fields = pick(input ?? {}, keys)
  if (!Object.keys(fields).length) throw new Error('缺少可写设置')
  for (const [key, value] of Object.entries(fields)) {
    if (!validField(key, value)) throw new Error('无效设置 ' + key)
  }
  return fields
}

export function settingsPatch(patch, usb = false) {
  return validatedPatch(patch?.settings ?? patch, writableSettings)
}

export function wifiConfigPatch(cfg) {
  return validatedPatch(cfg, wifiKeys)
}

export function calibrationPatch(cal) {
  const fields = normalizeCalibration(cal)
  if (!Object.keys(fields).length || !Object.values(fields).every(Number.isFinite)) {
    throw new Error('无效校准参数')
  }
  return fields
}

export function checkResponse(data) {
  if (data.ok === false || data.error || (data.result && data.result !== 'OK')) {
    const message = COMMAND_RESULT_LABELS[data.result] ?? data.result ?? '设备请求失败'
    throw Object.assign(new Error([message, data.error].filter(Boolean).join(' · ')), {
      code: data.result, response: data,
    })
  }
  return data
}

export class JsonLineRpcClient {
  constructor({sendLine, onTelemetry, onText, timeoutMs = 1500}) {
    Object.assign(this, {sendLine, onTelemetry, onText, timeoutMs})
    this.pending = new Map()
    this.nextId = 1
  }

  request(cmd, args = {}, {timeoutMs = this.timeoutMs, priority = false} = {}) {
    const id = this.nextId++
    return new Promise((resolve, reject) => {
      if (this.closed) throw new Error('连接已断开')
      const line = JSON.stringify({...args, v: 1, request_id: id, cmd})
      const fail = error => {
        if (!this.pending.delete(id)) return
        clearTimeout(timer)
        reject(error)
      }
      const timer = setTimeout(() => fail(new Error(cmd + ' 请求超时')), timeoutMs)
      this.pending.set(id, {resolve, fail, timer})
      try {
        Promise.resolve(this.sendLine(line, {priority, id})).catch(fail)
      } catch (error) {
        fail(error)
      }
    })
  }

  handleLine(line) {
    if (!line.trim()) return
    let data
    try { data = JSON.parse(line) } catch { return this.onText?.(line) }
    const call = this.pending.get(data?.request_id)
    if (call) {
      try { checkResponse(data) } catch (error) { return call.fail(error) }
      clearTimeout(call.timer)
      this.pending.delete(data.request_id)
      call.resolve(data)
    } else if (data && typeof data === 'object' && ('valid' in data || data.meter)) {
      this.onTelemetry?.(data)
    } else {
      this.onText?.(line)
    }
  }

  disconnect(error = new Error('连接已断开')) {
    this.closed = true
    for (const call of this.pending.values()) call.fail(error)
  }
}
