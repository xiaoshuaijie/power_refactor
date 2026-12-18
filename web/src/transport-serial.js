import { JsonLineRpcClient, normalizeTelemetry, normalizeSettings, normalizeCalibration,
  normalizeDiagnostics, settingsPatch, calibrationPatch, wifiConfigPatch, validateDisplayAction } from './protocol.js'

const encoder = new TextEncoder()
const offline = () => new Error('串口已断开')

// Release BOOT (DTR) before pulsing EN (RTS), including on USB Serial/JTAG.
export async function resetUsb(port) {
  try {
    await port.setSignals({dataTerminalReady: false, requestToSend: true})
    await new Promise(resolve => setTimeout(resolve, 100))
  } finally {
    await port.setSignals({dataTerminalReady: false, requestToSend: false})
  }
}

function commandLog(line) {
  if (!line.includes('_pass"')) return line
  const command = JSON.parse(line)
  for (const key of ['ap_pass', 'sta_pass']) {
    if (Object.hasOwn(command, key)) command[key] = '***'
  }
  return JSON.stringify(command)
}

export class SerialTransport {
  constructor({serialApi = globalThis.navigator?.serial, onTelemetry, onText, onLine, onDisconnect, timeoutMs} = {}) {
    Object.assign(this, {serialApi, onTelemetry, onText, onLine, onDisconnect, timeoutMs})
  }

  static isSupported() { return !!globalThis.navigator?.serial }
  isSupported() { return !!this.serialApi }

  async connect({intervalMs = 50, port} = {}) {
    if (this.session || this.closing) throw new Error('串口正忙')
    const s = this.session = {queue: [], tracker: {}}
    try {
      s.port = port ?? await this.serialApi.requestPort()
      if (s !== this.session) throw offline()
      s.opening = s.port.open({baudRate: 115200, dataBits: 8, stopBits: 1, parity: 'none'})
      await s.opening
      if (s !== this.session) throw offline()
      s.writer = s.port.writable.getWriter()
      s.reader = s.port.readable.getReader()
      s.rpc = new JsonLineRpcClient({
        timeoutMs: this.timeoutMs,
        sendLine: (line, options) => this.enqueue(s, line, options),
        onTelemetry: data => this.publish(data, s),
        onText: line => this.onText?.(line),
      })
      s.unplug = event => {
        if ((event.port ?? event.target) === s.port) this.lost(s, offline())
      }
      this.serialApi?.addEventListener?.('disconnect', s.unplug)
      s.port.addEventListener?.('disconnect', s.unplug)
      s.reading = this.readLines(s)
      const status = await this.getStatus()
      const optional = async get => {
        try { return await get() } catch (error) {
          if (s !== this.session || !(error.code === 'INVALID_ARG' || error.message.includes('请求超时'))) throw error
          this.onText?.(error.message)
          return null
        }
      }
      const settings = await optional(() => this.getSettings())
      const calibration = await optional(() => this.getCalibration())
      await this.setStreamInterval(intervalMs)
      return {status, settings, calibration}
    } catch (error) {
      if (s === this.session) await this.disconnect(false)
      throw error
    }
  }

  lost(s, error) {
    if (s !== this.session) return
    this.disconnect(false).then(() => this.onDisconnect?.(error), e => this.onDisconnect?.(e))
  }

  async readLines(s) {
    const decoder = new TextDecoder()
    let tail = ''
    try {
      while (true) {
        const {value, done} = await s.reader.read()
        if (done) break
        const lines = (tail + decoder.decode(value, {stream: true})).split(/[\r\n]+/)
        tail = lines.pop()
        if (tail.length > 8192) throw new Error('串口行过长')
        for (const line of lines) {
          if (line) this.onLine?.('rx', line)
          s.rpc.handleLine(line)
        }
      }
      this.lost(s, offline())
    } catch (error) {
      this.lost(s, error)
    }
  }

  // Hold one writer lock. Never replay delayed ON or terminal commands after a stop.
  enqueue(s, line, {priority, id} = {}) {
    return new Promise((resolve, reject) => {
      if (!s?.writer || s.closed) throw offline()
      const bytes = encoder.encode(line + '\n')
      if (bytes.length > 385 || /[\r\n]/.test(line)) throw new Error('每条命令限单行 384 字节')
      if (priority) {
        // A subsequent stream-off must never displace a pending emergency stop.
        for (const job of s.queue.splice(0)) {
          if (job.priority) s.queue.push(job)
          else job.reject(new Error('指令已取消'))
        }
      }
      s.queue.push({line, bytes, resolve, reject, id, priority})
      if (!s.writing) this.drain(s)
    })
  }

  async drain(s) {
    s.writing = true
    while (s.queue.length) {
      const job = s.queue.shift()
      if (job.id && !s.rpc.pending.has(job.id)) {
        job.reject(new Error('指令已过期'))
        continue
      }
      try {
        await s.writer.write(job.bytes)
        this.onLine?.('tx', job.id ? commandLog(job.line) : job.line)
        job.resolve()
      } catch (error) {
        job.reject(error)
        this.lost(s, error)
      }
    }
    s.writing = false
  }

  disconnect(stopStream = true, reset = false) {
    if (this.closing) return this.closing
    const s = this.session
    if (!s) return Promise.resolve()
    this.session = null
    this.closing = this.release(s, stopStream, reset).finally(() => { this.closing = null })
    return this.closing
  }

  async release(s, stopStream, reset) {
    if (!s.opening) return
    try { await s.opening } catch { return }
    if (s.unplug) {
      this.serialApi?.removeEventListener?.('disconnect', s.unplug)
      s.port.removeEventListener?.('disconnect', s.unplug)
    }
    if (s.rpc && stopStream) {
      try { await s.rpc.request('stream', {mode: 'off'}, {timeoutMs: 120, priority: true}) }
      catch { /* Legacy firmware or unplugged port. */ }
    }
    s.closed = true
    s.rpc?.disconnect()
    for (const job of s.queue.splice(0)) job.reject(offline())
    await Promise.allSettled([s.reader?.cancel(), s.writing ? s.writer.abort?.() : undefined, s.reading])
    s.reader?.releaseLock()
    s.writer?.releaseLock()
    try {
      if (reset) await resetUsb(s.port)
    } finally {
      await s.port.close()
    }
  }

  publish(raw, s) {
    const status = normalizeTelemetry(raw, 'usb', s.tracker)
    if (this.session === s) this.onTelemetry?.(status)
    return status
  }

  async request(...args) {
    if (!this.session?.rpc) throw offline()
    return this.session.rpc.request(...args)
  }

  async getStatus() {
    const s = this.session
    return this.publish(await this.request('status'), s)
  }
  async getSettings() { return normalizeSettings(await this.request('settings')) }
  async getCalibration() { return normalizeCalibration(await this.request('calibrate')) }
  async getDiagnostics() { return normalizeDiagnostics(await this.request('diagnostics')) }
  async updateSettings(patch) { return this.request('settings', settingsPatch(patch, true)) }
  getMonitorHistory(body) { return this.request('monitor_history',body) }
  setMonitor(body) { return this.request('monitor', body) }
  async updateCalibration(cal) { return this.request('calibrate', calibrationPatch(cal)) }
  setOutput(enabled) { return this.request('output', {enabled}) }
  emergencyStop() { return this.request('output', {enabled: false}, {priority: true}) }
  clearFault() { return this.request('clear_fault') }
  async resetEnergy() {
    const s = this.session
    const result = await this.request('reset_energy')
    s.tracker = {}
    return result
  }
  setStreamInterval(intervalMs) { return this.request('stream', {mode: 'json', interval_ms: intervalMs}) }
  async configureWifi(cfg) { return this.request('wifi', wifiConfigPatch(cfg)) }
  async setWifi(mode) { return this.configureWifi({mode}) }
  async setPairing(enabled) { return this.request('pair', {enabled: !!enabled}) }
  async forgetRemote() { return this.request('pair', {enabled: false, clear_peer: true}) }
  async controlDisplay(action) {
    validateDisplayAction(action)
    return this.request('display', {action})
  }
  sendBench(subcmd = 'status') { return this.sendRawLine('bench ' + subcmd) }
  sendRawLine(text) { return this.enqueue(this.session, text) }
}
