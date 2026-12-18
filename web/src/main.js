import { icon } from './icons.js'
import { initAppearance, toggleTheme } from './appearance.js'
import { initBg } from './bg.js'
import { SerialTransport } from './transport-serial.js'
import { HttpTransport, defaultDeviceIp, detectMixedContent, loadRecentIps, saveRecentIp,
  usbDeviceIp, verifyWifiTarget } from './transport-http.js'
import { DemoTransport, DEMO_SCENARIOS } from './demo-sim.js'
import { FAULT_CODE_LABELS } from './protocol.js'
import { ScopeController, ScopeRingBuffer } from './scope-engine.js'
import { mountPages, download, copyText } from './pages.js'

const $ = selector => document.querySelector(selector)
const mode = $('#transport-select'), interval = $('#interval-select'), ip = $('#device-ip')
const connect = $('#connect-btn'), stop = $('#global-stop'), modal = $('#modal-root')
const nav = [...document.querySelectorAll('.nav-item')]
const prefKey = 'studio.connection.v1'
const previewCommand = $('#mixed-content-banner code').textContent
const transports = {usb: SerialTransport, demo: DemoTransport, http: HttpTransport}
function preferences() {
  let saved
  try { saved = JSON.parse(localStorage.getItem(prefKey)) } catch {}
  return {
    intervalMs: [20,50,100,200].includes(saved?.intervalMs) ? saved.intervalMs : 20,
    capacity: [5000,15000,30000,60000].includes(saved?.capacity) ? saved.capacity : 30000,
    reconnect: saved?.reconnect === true,
  }
}

export class AppStore {
  prefs = preferences()
  buffer = new ScopeRingBuffer(this.prefs.capacity)
  scenario = 'motor_burst'
  logs = []
  settings = {}
  calibration = {}
  frames = 0
  online = false
  busy = false
  flashing = false

  constructor() {
    this.resetSessionData()
    this.setRecentIps(loadRecentIps())
    const address = defaultDeviceIp(globalThis.location)
    if (address !== ip.placeholder) ip.value = address
    interval.value = this.prefs.intervalMs
    this.pages = mountPages(this, ScopeController)
    this.scope = this.pages.scope
    this.bindShell()
    this.sync()
    this.navigate('overview')
    this.record('工作台已就绪')
  }

  record = (message, level = 'info') => {
    const entry = {time: new Date().toISOString(), level, message: String(message)}
    this.logs.push(entry)
    this.pages.appendLog(entry)
  }
  notify = (message, level = 'info') => {
    this.record(message, level)
    const toast = document.createElement('div')
    toast.className = 'f-toast ' + level
    toast.textContent = message
    const stack = $('#toast-stack')
    stack.append(toast)
    if (stack.childElementCount > 4) stack.firstChild.remove()
    setTimeout(() => toast.remove(), 3500)
  }
  diagnose(code, stage, message) {
    this.report = {time: new Date().toISOString(), code, stage, message, transport: mode.value,
      telemetry: this.latest, settings: this.settings, events: this.logs.slice(-20)}
    $('#error-report-code').textContent = code
    $('#error-report-stage').textContent = stage
    $('#error-report-message').textContent = message
    $('#error-report-detail').textContent = JSON.stringify(this.report, null, 2)
    $('#error-report details').open = true
    $('#error-report').hidden = false
    this.record(stage + ' · ' + message, 'error')
  }
  fail = error => {
    const message = error.message || String(error)
    if (error.name === 'NotFoundError') return this.notify('已取消选择串口')
    this.notify(message, 'error')
    if (/Mixed Content|串口|超时|HTTP|fetch|network|abort|断开|timeout/i.test(message)) {
      this.diagnose(error.code || 'LINK', '通信异常', message)
    }
  }
  confirm(message, label) {
    if (this.dismiss) return Promise.resolve(false)
    const previous = document.activeElement
    modal.innerHTML = `<section class="modal" role="dialog" aria-labelledby="confirm-title">
      <h2 id="confirm-title"></h2><p></p><div class="card-actions">
      <button class="f-btn">取消</button><button class="f-btn primary"></button></div></section>`
    modal.querySelector('h2').textContent = label
    modal.querySelector('p').textContent = message
    const [no, yes] = modal.querySelectorAll('button')
    yes.textContent = '确认' + label
    const behind = document.querySelectorAll('body > :not(#modal-root,#titlebar,#toast-stack), #titlebar > :not(#global-stop)')
    for (const el of behind) el.inert = true
    document.body.classList.add('confirming')
    no.focus()
    return new Promise(resolve => {
      const finish = answer => {
        modal.replaceChildren()
        this.dismiss = null
        document.body.classList.remove('confirming')
        for (const el of behind) el.inert = false
        previous?.focus({preventScroll: true})
        resolve(answer)
      }
      no.onclick = this.dismiss = () => finish(false)
      yes.onclick = () => finish(true)
    })
  }
  async enable() {
    const link = this.link, epoch = this.latest?.enableEpoch
    if (!this.online || this.latest?.state !== 'OFF') return
    if (!await this.confirm('请核对接线、负载和保护阈值。确认后设备将立即向负载供电。', '开通输出')) return
    if (!this.online || this.link !== link || this.latest?.state !== 'OFF' || this.latest.enableEpoch !== epoch) {
      throw new Error('设备状态已变化，请重新确认')
    }
    await link.setOutput(true)
    this.notify('开通指令已确认')
  }
  emergencyStop() {
    this.dismiss?.()
    if (!this.link || stop.disabled) return this.notify('未连接设备，无法发送急停', 'warn')
    const link = this.link
    link.emergencyStop().then(() => this.notify('紧急关断指令已确认'), error => {
      this.diagnose('STOP', '急停未确认', error.message)
      this.notify('关断未确认，请立即检查设备', 'error')
    })
    this.notify('正在紧急关断输出', 'warn')
  }

  setRecentIps(addresses) {
    this.recentIps = [...new Set([...addresses, '192.168.4.1'])]
    $('#recent-ips').replaceChildren(...this.recentIps.map(address => new Option(address, address)))
  }
  getMixedContentState() {
    let message = null
    if (mode.value === 'http') {
      try { message = detectMixedContent(ip.value || ip.placeholder) }
      catch { /* Incomplete addresses are validated on connect. */ }
    }
    return {blocked: !!message, command: previewCommand, message}
  }
  sync() {
    const demo = this.online && mode.value === 'demo'
    const status = this.online ? '已连接' : this.busy ? '处理中' : this.retry ? '等待重连' : '未连接'
    mode.disabled = ip.disabled = this.busy || this.online || this.flashing
    interval.disabled = this.busy
    ip.hidden = mode.value !== 'http' && !usbDeviceIp(this.latest)
    const {blocked, message} = this.getMixedContentState()
    $('#mixed-content-banner').hidden = !blocked
    $('#mixed-content-msg').textContent = message ?? ''
    $('[data-action=switch-usb]').disabled = mode.disabled
    connect.disabled = this.busy || (blocked && !this.online && !this.retry) || this.flashing
    connect.classList.toggle('primary', !this.online)
    connect.textContent = this.online ? '断开监控' : this.retry ? '取消重连' : '连接监控'
    stop.disabled = !this.link || !(this.online || this.latest)
    $('#connection-dot').className = 'connection-dot' + (this.online ? ' online' : this.busy || this.retry ? ' pending' : '')
    $('#link-chip').textContent = this.flashing ? 'USB 烧录模式' : this.online ? (demo ? 'DEMO · ' : '') + this.latest.board : status
    if (!this.online) $('#link-rate').textContent = '— Hz'
    $('#bottom-status').textContent = this.flashing ? 'USB 烧录模式 · 监控已暂停' :
      '监控 · ' + mode.selectedOptions[0].text + ' · ' + status + (demo ? ' · ' + DEMO_SCENARIOS[this.scenario] : '')
    $('#demo-banner').hidden = !demo
    this.pages.sync()
    this.refresh()
  }
  refresh() {
    if (this.frame != null) return
    this.frame = requestAnimationFrame(() => {
      this.frame = null
      this.pages.render(this.page, this.latest)
    })
  }
  resetSessionData() {
    this.waveformEnvelope = []
    this.waveformMeta = null
    this.waveformSource = 'live'
    this.diagnostics = null
    this.diagnosticsError = null
    this.diagnosticsBusy = false
    this.nextDiagnostics = 0
    clearTimeout(this.diagnosticsTimer)
  }
  receiveWaveform(points, meta) {
    this.waveformEnvelope = points
    this.waveformMeta = meta
    this.waveformSource = points.length ? 'envelope' : 'live'
    this.pages.waveform?.(points, meta)
  }
  async refreshDiagnostics(force = false) {
    clearTimeout(this.diagnosticsTimer)
    const link = this.link
    if (!this.online || this.page !== 'calibrate' || this.diagnosticsBusy) return
    const now = performance.now()
    if (force || now >= this.nextDiagnostics) {
      this.diagnosticsBusy = true
      this.nextDiagnostics = now + 1000
      try {
        const diagnostics = await link.getDiagnostics()
        if (link !== this.link) return
        this.diagnostics = diagnostics
        this.diagnosticsError = null
      } catch (error) {
        if (link !== this.link) return
        // Older firmware can reject or ignore this optional command.
        this.diagnosticsError = error.message || String(error)
      } finally {
        if (link === this.link) this.diagnosticsBusy = false
      }
      this.refresh()
    }
    if (this.online && this.page === 'calibrate') {
      this.diagnosticsTimer = setTimeout(() => this.refreshDiagnostics(), Math.max(0, this.nextDiagnostics - performance.now()))
    }
  }
  receive(point) {
    const prev = this.latest
    this.latest = point
    this.frames++
    const address = usbDeviceIp(point)
    if (address !== usbDeviceIp(prev)) {
      ip.value = address
      if (address) this.record('USB 识别到设备 IP · ' + address)
      this.sync()
    } else if (!prev || prev.httpRunning !== point.httpRunning) this.sync()
    if (point.state !== prev?.state || point.fault !== prev?.fault) {
      this.record('输出状态 · ' + point.state)
      if (point.state === 'FAULT_LATCHED') {
        this.diagnose(point.fault + ' · ' + point.faultCode, '故障锁存', FAULT_CODE_LABELS[point.fault] || '请检查设备')
      } else if (prev?.state === 'FAULT_LATCHED') $('#error-report').hidden = true
    }
    if (point.tsMs < this.buffer.getTimeRange()?.endMs) this.pages.resetLive()
    this.scope.push(point)
    this.pages.sample(point)
    this.refresh()
  }
  cancelRetry() {
    clearTimeout(this.retry)
    this.retry = null
  }
  scheduleRetry(port) {
    if (!this.prefs.reconnect || this.flashing || mode.value === 'demo' || (mode.value === 'usb' && !port)) return
    this.retry = setTimeout(() => this.open(port, true), 3000)
  }
  createLink(kind, port) {
    let failures = 0, reconnectPort = port
    const active = () => this.link === link
    const lost = async error => {
      if (!active() || !this.online) return
      this.diagnose('LINK', '连接中断', error.message)
      await this.disconnect()
      this.scheduleRetry(reconnectPort)
      this.sync()
    }
    const link = new transports[kind]({
      onTelemetry: point => {
        if (!active()) return
        reconnectPort ??= link.session?.port
        failures = 0
        this.receive(point)
      },
      onWaveform: (points, meta) => {
        if (active()) this.receiveWaveform(points, meta)
      },
      onLine: this.pages.line,
      onText: line => this.pages.line('rx', line),
      onDisconnect: error => lost(error).catch(this.fail),
      onError: error => {
        if (!active()) return
        if (++failures === 1) this.diagnose('HTTP', '轮询异常', error.message)
        if (failures >= 3) lost(error).catch(this.fail)
      },
    })
    return link
  }
  async switchWifi() {
    const usb = this.link, address = usbDeviceIp(this.latest)
    if (this.busy || !this.online || !address || !this.latest.httpRunning) return
    const http = this.createLink('http')
    this.busy = true
    this.sync()
    try {
      // Keep USB telemetry and emergency stop active until both HTTP reads succeed.
      const initial = await http.connect({baseUrl: address, intervalMs: this.prefs.intervalMs})
      if (this.link !== usb || !usb.session || address !== usbDeviceIp(this.latest) || !this.latest.httpRunning) {
        throw new Error('设备网络状态已变化，请等待 IP 地址稳定后重试。')
      }
      verifyWifiTarget(this.latest, initial.status)
      this.setRecentIps(saveRecentIp(address))
    } catch (error) {
      await http.disconnect()
      if (this.link === usb && usb.session) {
        this.busy = false
        this.sync()
        const message = error.message + ' 已保留 USB 连接。'
        if (this.latest.state === 'FAULT_LATCHED') this.notify(message, 'error')
        else this.diagnose('WIFI', '切换 Wi-Fi 失败', message)
      }
      return
    }
    this.link = http
    mode.value = 'http'
    if (this.report?.code === 'WIFI') $('#error-report').hidden = true
    // USB may have supplied fresher samples while HTTP fetched settings.
    this.latest = {...this.latest, transportSource:'http'}
    this.resetSessionData()
    this.refreshDiagnostics()
    this.notify('已切换到 Wi-Fi · ' + address)
    try {
      await usb.disconnect()
    } catch {
      this.notify('已连接 Wi-Fi，但 USB 端口释放失败。', 'warn')
    } finally {
      if (this.link === http) {
        this.busy = false
        this.sync()
      }
    }
  }
  async open(port, retrying = false) {
    if (this.busy || this.link) return
    this.cancelRetry()
    const kind = mode.value
    if (this.flashing) return this.notify('请先断开烧录连接', 'warn')
    if (kind === 'usb' && !SerialTransport.isSupported()) {
      return this.diagnose('USB', 'Web Serial 不可用', '请在桌面 Chrome / Edge 中通过 HTTPS 或 localhost 打开。')
    }
    this.busy = true
    this.frames = 0
    this.latest = null
    this.resetSessionData()
    $('#error-report').hidden = true
    const link = this.link = this.createLink(kind, port)
    this.sync()
    try {
      const initial = await link.connect({port, baseUrl: ip.value.trim() || ip.placeholder,
        intervalMs: this.prefs.intervalMs, scenario: this.scenario})
      if (kind === 'http') this.setRecentIps(saveRecentIp(link.session.origin))
      this.online = true
      this.settings = initial.settings ?? {}
      this.calibration = initial.calibration ?? {}
      this.pages.connected()
      this.refreshDiagnostics()
      this.notify(mode.selectedOptions[0].text + ' 已连接')
    } catch (error) {
      await link.disconnect().catch(this.fail)
      this.link = this.latest = null
      this.resetSessionData()
      if (error.name === 'NotFoundError') this.fail(error)
      else if (kind === 'usb' && !/[\u4e00-\u9fff]/.test(error.message)) {
        this.diagnose('USB', '串口连接失败', '请检查 USB 数据线、浏览器串口权限，并关闭占用串口的其他程序。')
      } else this.diagnose('LINK', '连接失败', error.message)
      if (retrying) this.scheduleRetry(port)
    } finally {
      this.busy = false
      this.sync()
    }
  }
  async disconnect(reset = false) {
    this.cancelRetry()
    this.dismiss?.()
    const link = this.link
    if (!link) return this.sync()
    this.busy = true
    this.online = false
    this.link = null
    this.latest = null
    this.resetSessionData()
    this.pages.disconnected()
    this.sync()
    try {
      if (reset && link instanceof SerialTransport) await link.disconnect(true, true)
      else await link.disconnect()
      this.record('已断开 ' + mode.selectedOptions[0].text)
    } finally {
      this.busy = false
      this.sync()
    }
  }
  async resetMonitor() {
    const link = this.link
    if (!(link instanceof SerialTransport) || !this.online || this.busy) return
    if (this.latest?.outputEnabled) throw new Error('请先关断负载输出')
    if (!await this.confirm('将停止监控并复位设备。请断开负载，松开 BOOT，复位后重新连接监控。', '复位设备')) return
    if (link !== this.link || !this.online || this.busy || this.latest?.outputEnabled) return
    try {
      await this.disconnect(true)
      this.notify('已发送复位信号。若设备未重启，请松开 BOOT 并短按 RESET')
    } catch (error) {
      throw new Error('复位未确认，请松开 BOOT 并短按 RESET · ' + error.message)
    }
  }
  claimSerial = async () => {
    if (this.busy || this.flashing) throw new Error('连接操作进行中，请稍后再试')
    if (this.link) {
      const powered = () => mode.value !== 'demo' && this.latest?.outputEnabled
      if (powered()) throw new Error('请先关断输出并断开负载，再连接烧录')
      if (!await this.confirm('将停止当前监控，释放连接并选择 USB 烧录串口。请确认已断开负载。', '断开监控')) return false
      if (powered()) throw new Error('输出已开通，请先关断输出')
    }
    this.cancelRetry()
    this.flashing = true
    this.sync()
    if (this.link) await this.disconnect()
    return true
  }
  releaseSerial = () => { this.flashing = false; this.sync() }

  async demo(scenario) {
    if (this.busy || this.flashing) return
    if (this.online && mode.value !== 'demo') {
      if (!await this.confirm('将断开当前设备监控，设备输出不会自动关断。', '切换演示')) return
      await this.disconnect()
    }
    this.scenario = scenario
    mode.value = 'demo'
    if (!this.online) return this.open()
    await this.link.setScenario(scenario)
    this.notify('已切换 · ' + DEMO_SCENARIOS[scenario] + (this.latest.outputEnabled ? '' : '，输出仍处于关断状态'))
    this.sync()
  }
  async configure(changes) {
    try {
      if (changes.intervalMs && this.online) await this.link.setStreamInterval(changes.intervalMs)
      if (changes.capacity) this.buffer.setCapacity(changes.capacity)
      if (changes.reconnect === false) this.cancelRetry()
      Object.assign(this.prefs, changes)
      try { localStorage.setItem(prefKey, JSON.stringify(this.prefs)) }
      catch { this.notify('无法持久保存连接策略', 'warn') }
    } finally {
      interval.value = this.prefs.intervalMs
      this.sync()
    }
  }

  positionPill() {
    const active = $('#nav-rail .active')
    $('#nav-pill').style.transform = `translate(${active.offsetLeft}px, ${active.offsetTop}px)`
  }
  navigate(page) {
    this.page = page
    this.refreshDiagnostics()
    for (const el of nav) {
      const selected = el.dataset.page === page
      el.classList.toggle('active', selected)
      el.setAttribute('aria-current', selected ? 'page' : 'false')
      $('#page-' + el.dataset.page).hidden = !selected
    }
    this.positionPill()
    $('#content').scrollTop = 0
    this.scope.invalidate()
    this.refresh()
  }
  bindShell() {
    for (const el of nav) {
      el.innerHTML = icon(el.dataset.page) + `<span>${el.getAttribute('aria-label')}</span>`
      el.onclick = () => this.navigate(el.dataset.page)
    }
    window.addEventListener('resize', () => { this.positionPill(); this.refresh() })
    document.addEventListener('keydown', e => {
      if (e.isComposing || e.repeat) return
      if (e.key === 'Escape') {
        e.preventDefault()
        if (this.dismiss) this.dismiss()
        else this.emergencyStop()
        return
      }
      if (this.dismiss || e.ctrlKey || e.metaKey || e.altKey ||
          e.target.closest('input,textarea,select,[contenteditable]')) return
      if (e.code === 'Space') {
        e.preventDefault()
        this.pages.togglePause()
      } else if (/^[1-9]$/.test(e.key) && +e.key <= nav.length) this.navigate(nav[+e.key - 1].dataset.page)
    }, true)
    mode.onchange = ip.oninput = () => { this.cancelRetry(); this.sync() }
    interval.onchange = () => this.configure({intervalMs: +interval.value}).catch(this.fail)
    connect.onclick = () => (this.link || this.retry ? this.disconnect() : this.open()).catch(this.fail)
    for (const button of document.querySelectorAll('[data-switch-wifi]')) {
      button.onclick = () => this.switchWifi().catch(this.fail)
    }
    stop.onclick = () => this.emergencyStop()
    $('#theme-toggle').onclick = toggleTheme
    $('[data-action=demo-off]').onclick = () => this.disconnect().catch(this.fail)
    $('[data-action=copy-preview]').onclick = () => copyText(previewCommand)
      .then(() => this.notify('本地启动命令已复制'), this.fail)
    $('[data-action=switch-usb]').onclick = () => {
      mode.value = 'usb'
      mode.onchange()
      connect.focus()
    }
    $('[data-action=copy-error]').onclick = () => copyText(JSON.stringify(this.report, null, 2))
      .then(() => this.notify('诊断已复制'), this.fail)
    $('[data-action=export-error]').onclick = () => download('fault.json', this.report)
    $('[data-action=dismiss-error]').onclick = () => { $('#error-report details').open = false }
    let last = performance.now()
    const clock = () => {
      const now = performance.now()
      $('#bottom-clock').textContent = new Date().toLocaleTimeString('zh-CN', {hour12:false})
      if (this.online) $('#link-rate').textContent = Math.round(this.frames * 1000 / (now - last)) + ' Hz'
      if (this.page === 'wireless' && this.latest?.pairingActive) this.refresh()
      last = now
      this.frames = 0
    }
    clock()
    setInterval(clock, 1000)
  }
}

initAppearance()
initBg()
new AppStore()
