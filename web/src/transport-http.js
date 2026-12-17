import { checkResponse, normalizeTelemetry, normalizeSettings, normalizeCalibration,
  settingsPatch, calibrationPatch } from './protocol.js'

function originFor(input) {
  const text = String(input ?? '').trim()
  if (!text || /[\s\\]/.test(text)) throw new Error('设备地址无效')
  const url = new URL(text.includes('://') ? text : 'http://' + text)
  if (!['http:', 'https:'].includes(url.protocol) || url.username || url.password) {
    throw new Error('请输入 HTTP 或 HTTPS 设备地址')
  }
  return url.origin
}

export function detectMixedContent(baseUrl, locationProtocol = globalThis.location?.protocol) {
  const url = new URL(originFor(baseUrl))
  if (locationProtocol === 'https:' && url.protocol === 'http:' &&
      !['localhost', '127.0.0.1', '[::1]'].includes(url.hostname)) {
    return 'Mixed Content：HTTPS 页面无法访问 HTTP 设备。请使用 USB Web Serial 或本地 HTTP 静态预览。'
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

  async connect({baseUrl, intervalMs = 100} = {}) {
    if (this.session) throw new Error('HTTP 已连接')
    const origin = originFor(baseUrl)
    const diagnostic = detectMixedContent(origin, this.pageOrigin?.split('/')[0])
    if (diagnostic) throw new Error(diagnostic)
    const s = this.session = {origin, tracker: {}, active: new Set(), nextWave: 0, envelope: []}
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
      if (!response.ok) throw new Error('HTTP ' + response.status)
      return raw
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
      s.waveBusy = true
      s.nextWave = performance.now() + 500
      this.request('waveform').then(wave => {
        if (s === this.session && (wave.seq == null || wave.seq !== s.waveSeq)) {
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
    const raw = await this.request('status')
    const status = normalizeTelemetry(raw, 'http', s.tracker)
    if (s === this.session) this.onTelemetry?.(status)
    return status
  }
  setOutput(enabled) { return this.request('output', 'PUT', {enabled}) }
  emergencyStop() { return this.setOutput(false) }
  clearFault() { return this.request('fault/clear', 'POST', {}) }
  resetEnergy() { return this.request('energy/reset', 'POST', {}) }
  async getSettings() { return normalizeSettings(await this.request('settings')) }
  async getCalibration() { return normalizeCalibration(await this.request('settings')) }
  async updateSettings(patch) { return this.request('settings', 'PUT', settingsPatch(patch)) }
  async updateCalibration(cal) { return this.request('calibrate', 'POST', calibrationPatch(cal)) }
  setWifi(mode) { return this.updateSettings({wifi_mode: mode}) }
}
