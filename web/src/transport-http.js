import { checkResponse, normalizeTelemetry, normalizeSettings, normalizeCalibration,
  normalizeDiagnostics, settingsPatch, calibrationPatch, wifiConfigPatch, validateDisplayAction } from './protocol.js'

const recentKey = 'studio.http.ips.v1'
const loopback = ['localhost', '127.0.0.1', '[::1]']

function originFor(input) {
  const text = String(input ?? '').trim()
  if (!text || /[\s\\]/.test(text)) throw new Error('设备地址无效')
  let url
  try { url = new URL(text.includes('://') ? text : 'http://' + text) }
  catch { throw new Error('设备地址无效，请核对板子 INFO 页显示的 IP 地址。') }
  if (!['http:', 'https:'].includes(url.protocol) || url.username || url.password) {
    throw new Error('请输入 HTTP 或 HTTPS 设备地址')
  }
  return url.origin
}

function deviceAddress(input) {
  const url = new URL(originFor(input))
  return url.protocol === 'http:' ? url.host : url.origin
}

export function loadRecentIps(storage) {
  const ips = []
  try {
    const saved = JSON.parse((storage ?? globalThis.localStorage)?.getItem(recentKey))
    if (!Array.isArray(saved)) return ips
    for (const entry of saved) {
      if (typeof entry !== 'string') continue
      try {
        const ip = deviceAddress(entry)
        if (!ips.includes(ip)) ips.push(ip)
        if (ips.length === 8) break
      } catch { /* Ignore malformed history entries. */ }
    }
  } catch { /* Storage may be disabled or corrupt. */ }
  return ips
}

export function saveRecentIp(ip, storage) {
  const recent = loadRecentIps(storage)
  const address = deviceAddress(ip)
  const ips = [address, ...recent.filter(item => item !== address)].slice(0, 8)
  try { (storage ?? globalThis.localStorage)?.setItem(recentKey, JSON.stringify(ips)) } catch {}
  return ips
}

export function defaultDeviceIp(locationObj = globalThis.location, storage) {
  if (locationObj?.protocol === 'http:' && (locationObj.host || locationObj.origin)) {
    const url = new URL(originFor(locationObj.host || locationObj.origin))
    if (!loopback.includes(url.hostname)) return url.host
  }
  return loadRecentIps(storage)[0] ?? '192.168.4.1'
}

// Only use the numeric IPv4 address reported by the connected board.
export function usbDeviceIp(point) {
  if (point?.transportSource !== 'usb' || !point.wifiEnabled) return ''
  const ip = point.ip
  if (typeof ip !== 'string' || !/^\d{1,3}(?:\.\d{1,3}){3}$/.test(ip)) return ''
  const bytes = ip.split('.').map(Number)
  return bytes.join('.') === ip && bytes.every(n => n <= 255) &&
    bytes[0] > 0 && bytes[0] < 224 && bytes[0] !== 127 ? ip : ''
}

export function verifyWifiTarget(usb, http) {
  if (!usb.mac || !http.mac || usb.mac.toLowerCase() !== http.mac.toLowerCase()) {
    throw new Error('无法确认 Wi-Fi 和 USB 连接的是同一块板子，请核对设备 IP 和 MAC 地址。')
  }
}

export function detectMixedContent(baseUrl, locationProtocol = globalThis.location?.protocol) {
  const url = new URL(originFor(baseUrl))
  if (locationProtocol === 'https:' && url.protocol === 'http:' &&
      !loopback.includes(url.hostname)) {
    return 'HTTPS 页面无法访问 HTTP 设备（Mixed Content）。请使用 USB 或启动本地 HTTP 工作台后打开 http://127.0.0.1:8175/ 重试。'
  }
  return null
}

// Each tuple contains independent extrema, not simultaneous measurements.
// Keep both at the bucket timestamp. Integrate telemetry, never this envelope.
export function decodeWaveform({buckets}) {
  const points = []
  for (const row of buckets) {
    if (!Array.isArray(row) || row.length !== 7 || !row.every(Number.isFinite)) continue
    const [tsMs, vMin, vMax, iMin, iMax, pMin, pMax] = row
    if (tsMs < points.at(-1)?.tsMs) points.length = 0 // uint32 wrap
    points.push({tsMs, voltageV: vMin, currentA: iMin, powerW: pMin},
                {tsMs, voltageV: vMax, currentA: iMax, powerW: pMax})
  }
  return points
}

// The last bucket is still accumulating. Replace the overlap on every poll,
// retaining history beyond the device's 120 buckets. Publish a full snapshot.
export function mergeWaveform(previous, wave) {
  const incoming = decodeWaveform(wave)
  if (!incoming.length || incoming.at(-1).tsMs < previous.at(-1)?.tsMs) return incoming
  let keep = previous.length
  while (keep && previous[keep - 1].tsMs >= incoming[0].tsMs) keep--
  const start = Math.max(0, keep + incoming.length - 30000)
  return previous.slice(start, keep).concat(incoming)
}

export class HttpTransport {
  constructor({fetchImpl = globalThis.fetch?.bind(globalThis), pageOrigin = globalThis.location?.origin,
               onTelemetry, onWaveform, onError, timeoutMs = 3000} = {}) {
    Object.assign(this, {fetchImpl, pageOrigin, onTelemetry, onWaveform, onError, timeoutMs})
  }

  static async probe(baseUrl, {fetchImpl = globalThis.fetch?.bind(globalThis),
                              pageOrigin = globalThis.location?.origin, timeoutMs = 2000} = {}) {
    const probe = new HttpTransport({fetchImpl, pageOrigin, timeoutMs})
    const {origin} = probe.startSession(baseUrl)
    try {
      return {ok: true, origin, status: await probe.getStatus()}
    } finally {
      await probe.disconnect()
    }
  }

  startSession(baseUrl) {
    if (this.session) throw new Error('HTTP 已连接')
    const origin = originFor(baseUrl)
    const diagnostic = detectMixedContent(origin, this.pageOrigin?.split('/')[0])
    if (diagnostic) throw new Error(diagnostic)
    this.session = {origin, tracker: {}, active: new Set(), nextWave: 0, envelope: []}
    return this.session
  }

  async connect({baseUrl, intervalMs = 100} = {}) {
    const s = this.startSession(baseUrl)
    try {
      const status = await this.getStatus()
      const raw = await this.request('settings')
      await this.setStreamInterval(intervalMs)
      return {status, settings: normalizeSettings(raw), calibration: normalizeCalibration(raw)}
    } catch (error) {
      if (this.session === s) await this.disconnect()
      throw error
    }
  }

  async request(path, method = 'GET', data) {
    const s = this.session
    if (!s) throw new Error('HTTP 未连接')
    const ctl = new AbortController()
    s.active.add(ctl)
    const timer = setTimeout(() => ctl.abort(), this.timeoutMs)
    try {
      const options = {method, signal: ctl.signal, cache: 'no-store'}
      if (data) {
        options.headers = {'Content-Type': 'application/json'}
        options.body = JSON.stringify(data)
      }
      const response = await this.fetchImpl(s.origin + '/api/v1/' + path, options)
      const raw = await response.json()
      if (s !== this.session) throw new Error('HTTP 已断开')
      checkResponse(raw)
      if (!response.ok) throw new Error('设备请求失败（HTTP ' + response.status + '）')
      return raw
    } catch (error) {
      if (error.response) throw error
      const host = new URL(s.origin).host
      const hint = '请确认电脑和板子连接同一网络，并核对板子 INFO 页的 IP。'
      if (ctl.signal.aborted || error.name === 'AbortError') {
        throw new DOMException(s !== this.session ? 'HTTP 连接已断开' :
          '访问 ' + host + ' 超时。' + hint, 'AbortError')
      }
      if (error instanceof SyntaxError) throw new Error(host + ' 返回的数据格式异常，请确认该地址是功率计的 IP。')
      if (error instanceof TypeError) throw new Error('无法访问 ' + host + '。' + hint + '请允许浏览器访问本地网络。')
      throw error
    } finally {
      clearTimeout(timer)
      s.active.delete(ctl)
    }
  }

  async setStreamInterval(intervalMs) {
    if (!Number.isFinite(intervalMs) || intervalMs < 0) throw new RangeError('无效轮询间隔')
    const s = this.session
    if (!s) throw new Error('HTTP 未连接')
    clearInterval(s.timer)
    if (intervalMs > 0) s.timer = setInterval(() => this.poll(s), intervalMs)
  }

  poll(s) {
    if (s !== this.session) return
    const report = error => { if (this.session === s) this.onError?.(error) }
    if (!s.statusBusy) {
      s.statusBusy = true
      this.getStatus().catch(report).finally(() => { s.statusBusy = false })
    }
    if (this.onWaveform && performance.now() >= s.nextWave && !s.waveBusy) {
      const tracker = s.tracker
      s.waveBusy = true
      s.nextWave = performance.now() + 500
      this.request('waveform').then(wave => {
        if (s === this.session && tracker === s.tracker && (wave.seq == null || wave.seq !== s.waveSeq)) {
          s.envelope = mergeWaveform(s.envelope, wave)
          this.onWaveform(s.envelope, {seq: wave.seq, bucketSpanMs: wave.bucket_span_ms})
          s.waveSeq = wave.seq
        }
      }).catch(report).finally(() => { s.waveBusy = false })
    }
  }

  async disconnect() {
    const s = this.session
    if (!s) return
    this.session = null
    clearInterval(s.timer)
    for (const ctl of s.active) ctl.abort()
  }

  async getStatus() {
    const s = this.session
    const tracker = s?.tracker
    const raw = await this.request('status')
    const status = normalizeTelemetry(raw, 'http', tracker)
    if (s === this.session && tracker === s.tracker) this.onTelemetry?.(status)
    return status
  }
  setOutput(enabled) { return this.request('output', 'PUT', {enabled}) }
  emergencyStop() { return this.setOutput(false) }
  clearFault() { return this.request('fault/clear', 'POST', {}) }
  async resetEnergy() {
    const s = this.session
    const result = await this.request('energy/reset', 'POST', {})
    // Ignore pre-reset polls still in flight, including the open waveform bucket.
    s.tracker = {}
    s.envelope = []
    s.waveSeq = undefined
    s.nextWave = 0
    if (this.session === s) this.onWaveform?.(s.envelope, null)
    return result
  }
  async getSettings() { return normalizeSettings(await this.request('settings')) }
  async getCalibration() { return normalizeCalibration(await this.request('settings')) }
  async getDiagnostics() { return normalizeDiagnostics(await this.request('diagnostics')) }
  async updateSettings(patch) { return this.request('settings', 'PUT', settingsPatch(patch)) }
  getMonitorHistory(body) { return this.request('monitor/history','POST',body) }
  setMonitor(body) { return this.request('monitor', 'POST', body) }
  async updateCalibration(cal) { return this.request('calibrate', 'POST', calibrationPatch(cal)) }
  async configureWifi(cfg) { return this.request('wifi', 'POST', wifiConfigPatch(cfg)) }
  async setWifi(mode) { return this.configureWifi({mode}) }
  async setPairing(enabled) { return this.request('remote/pair', 'POST', {enabled: !!enabled}) }
  async forgetRemote() { return this.request('remote/pair', 'POST', {enabled: false, clear_peer: true}) }
  async controlDisplay(action) {
    validateDisplayAction(action)
    return this.request('display', 'POST', {action})
  }
}
