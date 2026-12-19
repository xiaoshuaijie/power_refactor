import { mountMonitor } from './monitor.js'
import { icon } from './icons.js';
import {
  ACCENT_PRESETS, getAppearance, setTheme, setGlass,
  setAccent, resetAppearance, subscribeAppearance,
} from './appearance.js';
import {
  BG_PRESETS, getBgState, setBgPreset, setBgCustomDataUrl, uploadBgFile,
  setBgBlur, setBgAutoRotate, setBgEnabled, resetBg, subscribeBg,
} from './bg.js';

import { FAULT_CODE_LABELS, settingsPatch, wifiConfigPatch } from './protocol.js'
import { usbDeviceIp } from './transport-http.js'
import { validateCalibration, computeZeroOffsets, computeGainFromReference, verifyCalibration } from './calibration.js'
import { DEMO_SCENARIOS } from './demo-sim.js'
import { EdgeTrigger, ScopeRingBuffer, downsampleMinMax, exportScopeCsv, exportScopeJson,
  parseScopeCsv, parseScopeJson } from './scope-engine.js'
import { mountFlashPanel } from './flash-panel.js'
import { mountSplashPanel } from './splash-panel.js'

const $ = selector => document.querySelector(selector)
const all = selector => document.querySelectorAll(selector)
const format = (n, digits = 3) => Number.isFinite(n) ? n.toFixed(digits) : '—'
export function formatDurationHms(ms) {
  const seconds = Number.isFinite(ms) && ms > 0 ? Math.floor(ms / 1000) : 0
  return [Math.floor(seconds / 3600), Math.floor(seconds / 60) % 60, seconds % 60]
    .map(n => String(n).padStart(2,'0')).join(':')
}

export function boardShuntInfo(board, shuntGain = 1) {
  const type = String(board).toLowerCase()
  const [label, sensorName, nominalMohm] = type === 'normal' ? ['Normal','INA226',2]
    : type === 'pro' ? ['Pro','INA228',0.5] : [board || 'unknown',null,null]
  const equivalentMohm = nominalMohm && Number.isFinite(shuntGain) && shuntGain > 0
    ? nominalMohm / shuntGain : null
  return {label, sensorName, nominalMohm, equivalentMohm}
}

export function buildWifiCredentialPatch({apSsid, apPass = '', clearApPass, staSsid, staPass = '', clearStaPass, baseline = {}}) {
  const patch = {}
  for (const [key, ssid, pass, clear] of [['ap',apSsid,apPass,clearApPass],['sta',staSsid,staPass,clearStaPass]]) {
    const name = key+'_ssid'
    if (ssid !== undefined && ssid !== (baseline[name] ?? '')) patch[name] = ssid
    if (clear || pass !== '') patch[key+'_pass'] = clear ? '' : pass
  }
  return Object.keys(patch).length ? wifiConfigPatch(patch) : {}
}

function put(el, value) {
  const text = String(value ?? '—')
  if (el.textContent === text) return
  if (el.childNodes.length === 1 && el.firstChild.nodeType === Node.TEXT_NODE) el.firstChild.data = text
  else el.textContent = text
}
function saveUrl(name, url) {
  const link = document.createElement('a')
  link.href = url
  link.download = name
  link.click()
}
export function download(name, data) {
  const json = name.endsWith('.json')
  const blob = data instanceof Blob ? data : new Blob([typeof data === 'string' ? data : JSON.stringify(data, null, 2)],
    {type: json ? 'application/json' : 'text/plain;charset=utf-8'})
  const url = URL.createObjectURL(blob)
  saveUrl(name, url)
  setTimeout(() => URL.revokeObjectURL(url), 10000)
}
export async function copyText(text) {
  if (navigator.clipboard) return navigator.clipboard.writeText(text)
  // LAN HTTP pages may lack the async Clipboard API.
  const previous = document.activeElement, field = document.createElement('textarea')
  field.value = text
  field.style.position = 'fixed'
  document.body.append(field)
  try {
    field.select()
    if (!document.execCommand('copy')) throw new Error('无法复制，请在 HTTPS 或 localhost 打开')
  } finally {
    field.remove()
    previous?.focus({preventScroll:true})
  }
}
function button(id, name, cls = '', attrs = '') {
  return `<button class="f-btn ${cls}" data-do="${id}" ${attrs}>${name}</button>`
}
const device = (id, name, cls) => button(id, name, cls, 'data-device')
const heading = (glyph, title, extra = '') => `<h2 class="card-heading"><span>${icon(glyph)} ${title}</span>${extra}</h2>`
const readout = key => `<strong data-read="${key}">—</strong>`
const row = (text, key) => `<div class="f-row"><span>${text}</span>${readout(key)}</div>`
const cells = spec => Object.entries(spec).map(([key,label]) =>
  `<div><span>${label}</span>${readout(key)}</div>`).join('')
const state = '<span class="state-badge" data-read="state">未连接</span>'
function controls() {
  return `<div class="card-actions">
    ${device('enable','开通输出','primary')}${device('stop',icon('stop')+'紧急关断','danger')}
    ${device('clear','清除故障')}${device('mute','蜂鸣器静音')}${device('energy','能量清零')}</div>`
}

const metrics = [
  ['voltage','总线电压','V','zap','voltageV','peakV'],
  ['current','负载电流','A','waveform','currentA','peakI'],
  ['power','实时功率','W','power','powerW','peakP'],
  ['energy','累计电能','mWh','battery','energyMwh','temperature'],
]
function overview() {
  return `<div class="metrics-grid">${metrics.map(([id,title,unit,glyph,key,sub]) => `
    <article class="metric" data-channel="${id}">
      <div class="metric-label">${icon(glyph)} ${title} ${id === 'energy' ? readout('charge') : ''}</div>
      <div class="metric-number">${readout(key)}<small>${unit}</small></div>
      <div class="metric-foot">${readout(sub)}<canvas class="metric-spark" aria-hidden="true"></canvas></div>
    </article>`).join('')}</div>
    <section id="monitor" class="f-card"></section>
    <section class="hw-strip glass" aria-label="硬件与运行摘要">
      ${cells({hardware:'板型与传感器',sensorStatus:'传感器状态',shuntMv:'原始分流电压',
        onDuration:'输出开通时长',sampleRates:'有效采样 / 轮询率',rotation:'屏幕方向'})}
    </section>
    <div class="overview-grid">
      <section class="f-card">
        ${heading('trend','负载趋势 · 30 s',`<span class="chart-legend"><span data-channel="power"><i></i>功率 W</span>
          <span data-channel="current"><i></i>电流 A</span></span>`)}
        <div class="chart-wrap"><canvas aria-label="功率与电流趋势"></canvas><span class="chart-empty">等待采样</span></div>
      </section>
      <section class="f-card safety">
        ${heading('shield','安全状态',state)}
        ${row('输出状态','output')+row('故障锁存','fault')+row('遥控器','remote')+row('Wi-Fi','wifi')}
        ${controls()}
      </section>
      <section class="f-card">${heading('layers','快捷操作')}
        <div class="parameter-grid">${['scope','control','wireless','calibrate','flash'].map(id =>
          `<button class="f-btn shortcut" data-go="${id}">${icon(id)} ${$('[data-page='+id+']').getAttribute('aria-label')} ${icon('chevron')}</button>`).join('')}</div>
      </section>
      <section class="f-card">${heading('message','最近操作','<button class="f-btn" data-go="settings">全部日志</button>')}
        <div class="event-list"></div></section>
    </div>`
}

// One scale per series. The main plot labels power at left, current at right.
function trend(canvas, points, keys, start, span, colors, axes = false) {
  const w = canvas.clientWidth, h = canvas.clientHeight
  if (!w || !h) return
  const ctx = canvas.getContext('2d'), ratio = devicePixelRatio || 1
  if (canvas.width !== Math.round(w*ratio) || canvas.height !== Math.round(h*ratio)) {
    canvas.width = Math.round(w*ratio)
    canvas.height = Math.round(h*ratio)
  }
  ctx.setTransform(ratio,0,0,ratio,0,0)
  ctx.clearRect(0,0,w,h)
  const left = axes ? 44 : 0, top = axes ? 12 : 2
  const width = w - left*2, height = h - top*2 - (axes ? 16 : 0)
  if (axes) {
    ctx.font = '11px monospace'
    ctx.strokeStyle = colors.line
    ctx.lineWidth = 1
    ctx.beginPath()
    ctx.fillStyle = colors.text
    ctx.textAlign = 'center'
    for (let i = 0; i <= 6; i++) {
      const x = left + i*width/6
      ctx.moveTo(x,top)
      ctx.lineTo(x,top+height)
      if (w > 420 || !(i%2)) ctx.fillText((i*5-30)+'s',x,h-3)
    }
    for (let i = 0; i <= 4; i++) {
      ctx.moveTo(left,top+i*height/4)
      ctx.lineTo(left+width,top+i*height/4)
    }
    ctx.stroke()
  }
  if (!points.length) return
  keys.forEach((key,j) => {
    let min = Infinity, max = -Infinity
    for (const p of points) {
      min = Math.min(min,p[key])
      max = Math.max(max,p[key])
    }
    const pad = Math.max(.001,(max-min)*.08)
    min -= pad
    max += pad
    ctx.strokeStyle = ctx.fillStyle = colors[key]
    if (axes) {
      ctx.textAlign = j ? 'left' : 'right'
      for (let i=0; i<=4; i++) ctx.fillText(format(max-i*(max-min)/4,1),j?w-left+5:left-5,top+i*height/4+4,left-6)
    }
    ctx.beginPath()
    ctx.lineWidth = 1.65
    for (const p of points) ctx.lineTo(left+(p.tsMs-start)*width/span, top+(max-p[key])*height/(max-min))
    ctx.stroke()
  })
}

function overviewRenderer(app) {
  const chart = $('.chart-wrap canvas'), empty = $('.chart-empty'), sparks = all('.metric-spark')
  return () => {
    const css = getComputedStyle(chart)
    const colors = {}
    for (const [k,v] of Object.entries({voltageV:'sky',currentA:'emerald',powerW:'accent-text',energyMwh:'amber',line:'line',text:'text-2'})) {
      colors[k] = css.getPropertyValue('--'+v).trim()
    }
    const ring = app.buffer, end = ring.getTimeRange()?.endMs ?? 0
    const points = downsampleMinMax(ring, chart.clientWidth, end-30000, end)
    if (empty.hidden !== !!points.length) empty.hidden = !!points.length
    trend(chart, points, ['powerW','currentA'], end-30000, 30000, colors, true)
    const recent = downsampleMinMax(ring, sparks[0].clientWidth, end-5000, end)
    const start = recent[0]?.tsMs ?? end
    sparks.forEach((canvas,i) => trend(canvas, recent, [metrics[i][4]], start, end-start || 1, colors))
  }
}

const configFields = {
  ovp_v:['过压 OVP','V'], uvp_v:['欠压 UVP','V'], ocp_a:['过流 OCP','A'], otp_c:['结温 OTP','°C'],
  remote_lease_ms:['遥控租约','ms'], espnow_channel:['ESP-NOW 信道','1–14'],
  uvp_enabled:['启用欠压保护'], buzzer_mute:['蜂鸣器静音'],
  allow_remote_enable:['允许远程开通'], allow_remote_fault_clear:['允许远程清故障'],
}
const calFields = {
  shunt_gain:['电流增益','×'], current_offset_a:['电流偏移','A'],
  voltage_gain:['电压增益','×'], voltage_offset_v:['电压偏移','V'],
}
function fields(id, spec) {
  return `<div class="parameter-grid" id="${id}">${Object.entries(spec).map(([key,[name,unit]]) =>
    `<label class="parameter-field"><span>${name}</span>${unit ?
      `<div class="unit-input"><input type="number" step="any" name="${key}"><span>${unit}</span></div>` :
      `<input name="${key}" type="checkbox">`}</label>`).join('')}</div>`
}
export function validateProfile(input) {
  if (!input || typeof input !== 'object' || Array.isArray(input) ||
      Object.keys(input).length !== Object.keys(configFields).length ||
      !Object.keys(configFields).every(key => Object.hasOwn(input,key))) throw new Error('配置档案须包含全部 10 个保护设置字段')
  const s = settingsPatch(input)
  if (!(s.ovp_v > 0 && s.ovp_v <= 100 && s.uvp_v >= 0 && s.uvp_v < s.ovp_v &&
        s.ocp_a > 0 && s.ocp_a <= 500 && s.otp_c > 0 && s.otp_c <= 150 &&
        s.remote_lease_ms >= 200 && s.remote_lease_ms <= 60000 && s.espnow_channel >= 1 && s.espnow_channel <= 14)) {
    throw new Error('请检查保护参数范围，欠压值需低于过压值')
  }
  return s
}
function control() {
  return `<div class="two-columns">
    <section class="f-card">${heading('power','输出状态')}${state}
      ${row('输出状态','output')+row('控制来源','source')+row('遥控器','remote')}${controls()}</section>
    <section class="f-card">${heading('warning','故障锁存',readout('fault'))}
      <p class="card-note">${readout('advice')}</p>${row('触发峰值','faultPeak')+row('触发阈值','faultThreshold')+
        row('条件已消除','cleared')+row('本机确认','confirmed')}
      <div class="card-actions">${device('clear','清除故障')}</div></section>
    </div>
    <section class="f-card">
      ${heading('shield','保护与遥控策略','<span class="pill" id="dirty"></span>')}
      <p class="card-note">0 &lt; OVP ≤ 100 V，0 ≤ UVP &lt; OVP，0 &lt; OCP ≤ 500 A，0 &lt; OTP ≤ 150 °C，租约 200–60000 ms</p>
      ${fields('protection',configFields)}
      <p class="bad" id="config-error"></p>
      <div class="card-actions"><input id="profile" type="file" accept=".json" hidden>
        ${button('import-config','导入 JSON')+button('export-config','导出 JSON')+button('undo','撤销变更')+
          device('read-config','读取设备')+device('write','写入 NVS','primary')}
      </div>
    </section>
    <section class="f-card">${heading('chip','高级保护时序与状态机摘要','<span class="pill">只读</span>')}
      <div class="detail-grid">${cells({
        enableEpoch:'当前开通代次',ocp_debounce_ms:'OCP 去抖',ovp_debounce_ms:'OVP 去抖',uvp_debounce_ms:'UVP 去抖',
        sensor_stale_timeout_ms:'采样过期超时',enable_min_interval_ms:'开通限频间隔',otp_ext_c:'外部 OTP 阈值',
        leaseRequired:'急停租约强制要求',activeRuntime:'累计运行时间',validSamples:'有效样本计数',
      })}</div>
    </section>`
}

const measures = {
  dtSec:'区间时长 · s',sampleCount:'采样点数',avgV:'平均电压 · V',avgI:'平均电流 · A',avgP:'平均功率 · W',peakAbsP:'功率绝对峰值 · W',
  ppV:'Vpp · V',ppI:'Ipp · A',ppP:'Ppp · W',deltaMwh:'ΔmWh',deltaMah:'ΔmAh',
}
function scopeView() {
  return `<div class="scope-toolbar glass">
    <span class="pill" id="scope-source"></span>
    ${button('toggle-envelope','硬件极值包络','','aria-pressed="false" hidden disabled')}
    <div class="seg"><button data-layout="split" aria-pressed="true">四通道分屏</button>
      <button data-layout="overlay">同屏叠加</button></div>
    <select id="fourth" aria-label="第四通道"><option value="dieTempC">芯片结温 °C</option><option value="energyMwh">累计电能 mWh</option></select>
    <span>横轴显示时长</span>
    <div class="seg" aria-label="波形横轴显示时长">${Object.entries({'5s':'5 秒','10s':'10 秒','30s':'30 秒','60s':'1 分钟','5m':'5 分钟',all:'全部缓存'}).map(([k,label]) =>
      `<button data-base="${k}" aria-pressed="${k==='10s'}">${label}</button>`).join('')}</div>
    ${button('pause','暂停')+button('follow','实时跟随')+button('empty','清空缓冲')}
    <label><input type="checkbox" id="refs"> 保护阈值</label>
    <label><input type="checkbox" id="cursors"> 手动 A/B 测量</label>
  </div>
  <div class="toolbar subtle">本次最高功率 ${readout('sessionPeak')} <button class="f-btn" data-go="overview">设置上限与计数</button>
    <span>显示时长只改变可见波形，不影响采样和计数。全部缓存显示当前保留的所有采样点。</span></div>
  <div class="trigger-bar glass">${icon('trigger')} 边沿触发
    <select id="trigger-mode" aria-label="触发模式"><option value="off">关闭</option><option value="normal">常规</option><option value="single">单次锁存</option></select>
    <select id="trigger-channel" aria-label="触发通道"><option value="voltageV">电压 V</option><option value="currentA" selected>电流 A</option><option value="powerW">功率 W</option></select>
    <select id="slope" aria-label="触发沿"><option value="rising">上升沿</option><option value="falling">下降沿</option></select>
    <label>阈值<input type="number" step="any" value="5" id="level"></label>
    ${button('rearm','重新武装 Rearm')}<span id="trigger-lamp" class="pill"></span>
  </div>
  <div class="confirm-bar" id="replay" hidden><span></span>${button('exit-replay','退出回放')}</div>
  <section class="f-card" id="measure" hidden>${heading('cursors','A/B 区间测量','<span class="subtle" id="ab"></span>')}
    <div class="trigger-bar">
      <label>A 起点（秒）<input type="number" min="0" step="any" id="ab-start"></label>
      <label>B 终点（秒）<input type="number" min="0" step="any" id="ab-end"></label>
      ${button('measure-apply','计算区间','primary')+button('measure-window','使用可见区间')}
    </div>
    <p class="card-note">以缓存首个采样点为 0 秒。测量时冻结画面，后台继续采样。也可点击波形放置 A、B，拖动调整。</p>
    <div class="cursor-readings">${Object.entries(measures).map(([key,title]) =>
      `<div>${title}<br><strong id="m-${key}">—</strong></div>`).join('')}</div>
  </section>
  <section class="f-card">
    <div class="card-heading"><span class="chart-legend" id="scope-legend">
      ${['电压 V','电流 A','功率 W','结温 °C'].map((t,i)=>`<span data-channel="${['voltage','current','power','temperature'][i]}"><i></i><b>${t}</b></span>`).join('')}</span>
      <span class="subtle" id="view-status"></span></div>
    <div class="scope-canvas"><canvas aria-label="四通道示波器"></canvas>
      <span class="chart-empty">连接设备或拖入 CSV / JSON</span><output class="scope-hud" hidden></output></div>
    <div class="card-actions">${button('csv','导出 CSV')+button('json','会话 JSON')+button('png','高清 PNG')+
      button('import-scope',icon('upload')+'导入回放')}<input id="session" type="file" accept=".csv,.json" hidden></div>
  </section>`
}
const action = key => $('[data-do="'+key+'"]')
function setupScope(app, ScopeController, actions) {
  const hud = $('.scope-hud'), canvas = $('.scope-canvas canvas'), lamp = $('#trigger-lamp')
  const replay = $('#replay'), pause = action('pause'), bases = all('[data-base]')
  const toggle = action('toggle-envelope'), source = $('#scope-source')
  let history = false, replayEnvelope = false, base = '10s', envelope = null, frozen = false, bucketSpanMs
  const http = () => app.online && app.latest?.transportSource === 'http'
  const extrema = () => history ? replayEnvelope : !!envelope
  const paused = () => envelope && !history ? frozen : scope.paused
  function measure(result, cursors) {
    const range = scope.data.getTimeRange()
    const duration = range ? (range.endMs-range.startMs)/1000 : 0
    put($('#ab'), duration > 0 ? '可输入 0 – '+format(duration,3)+' 秒' : '请先采集至少两个不同时间的样本')
    cursors.forEach((t,i) => {
      const input = i ? $('#ab-end') : $('#ab-start')
      input.value = range && t != null ? +format((t-range.startMs)/1000,6) : ''
    })
    for (const key in measures) {
      // Independent extrema cannot be integrated or averaged as simultaneous samples.
      const unavailable = extrema() && /^(avg|delta)/.test(key)
      put($('#m-'+key),unavailable ? '—' : format(result?.[key],key === 'sampleCount' ? 0 : 5))
    }
  }
  const scope = new ScopeController(canvas, {
    buffer: app.buffer,
    onMeasure: measure,
    onHover: p => {
      hud.hidden = !p
      if (p) put(hud, `${format((p.tsMs-scope.timeOrigin)/1000)} s  ${format(p.voltageV)} V  ${format(p.currentA)} A  ${format(p.powerW)} W  `+
        (extrema() ? '' : scope.fourth === 'dieTempC' ? format(p.dieTempC,2)+' °C' : format(p.energyMwh)+' mWh'))
    },
    onTrigger: update, onPause: () => update(),
  })
  scope.cursorEnabled = false
  function update() {
    const {trigger} = scope
    const active = !!envelope && !history
    toggle.disabled = toggle.hidden = history || !http() || !app.waveformEnvelope.length
    toggle.setAttribute('aria-pressed',active)
    put(source,history ? '离线回放' : !app.online ? '未连接' : active
      ? `Wi-Fi 硬件极值包络 · ${envelope.length/2} 桶 (${bucketSpanMs ?? '—'} ms/桶)`
      : http() ? 'Wi-Fi 轮询' : app.latest.transportSource === 'demo' ? '演示实时流' : `USB 实时流 · ${app.prefs.intervalMs} ms`)
    put(lamp,extrema() ? '包络仅含电压、电流、功率极值' : trigger.triggerTsMs != null ? '● 已触发' : trigger.mode==='off' ? '○ 关闭' : '◉ 等待边沿')
    lamp.classList.toggle('lit', trigger.triggerTsMs != null)
    put(pause,paused()?'继续':'暂停')
    put($('#view-status'),(history?'历史回放':paused()?'已暂停':'实时跟随')+
      (scope.layout==='overlay'?' · 各通道归一化':'')+' · 滚轮缩放 / 拖动平移')
    $('.scope-canvas .chart-empty').hidden = !!scope.data.length
    pause.disabled = action('follow').disabled = history
    action('empty').disabled = action('rearm').disabled = history || active
    // The ring stores missing temperature as null but missing energy as zero.
    const fourth = $('#fourth')
    fourth.hidden = $('#scope-legend span:last-child').hidden = extrema()
    const channel = extrema() ? 'dieTempC' : fourth.value
    if (scope.fourth !== channel) scope.setLayout(scope.layout,channel)
    for (const el of all('.trigger-bar select,.trigger-bar input')) el.disabled = history || active
    for (const el of bases) el.setAttribute('aria-pressed',el.dataset.base === base)
    scope.invalidate()
  }
  function clearCursors() {
    scope.cursorEnabled = $('#cursors').checked = false
    $('#measure').hidden = true
    scope.cursors = [null,null]
    scope.nextCursor = 0
    measure(null,scope.cursors)
    scope.invalidate()
  }
  function refs() { scope.setSettings($('#refs').checked ? app.settings : {}) }
  $('#refs').onchange = refs
  function measureWindow() {
    const range = scope.data.getTimeRange()
    if (!range || range.endMs <= range.startMs) throw new Error('请先采集至少两个不同时间的样本')
    if (!history) envelope ? freezeEnvelope() : scope.pause()
    const {start,end} = scope.window()
    scope.place(0, Math.max(start,range.startMs))
    scope.place(1, end)
  }
  $('#measure').oninput = () => {
    for (const key in measures) put($('#m-'+key),'—')
  }
  actions['measure-window'] = measureWindow
  actions['measure-apply'] = () => {
    scope.setMeasurement($('#ab-start').valueAsNumber,$('#ab-end').valueAsNumber)
    base = null
    update()
  }
  $('#cursors').onchange = e => {
    if (e.target.checked) {
      try { measureWindow() }
      catch (error) { e.target.checked = false; app.fail(error) }
    }
    scope.cursorEnabled = e.target.checked
    $('#measure').hidden = !scope.cursorEnabled
    if (!scope.cursorEnabled) clearCursors()
    scope.invalidate()
  }
  function layout(next) {
    scope.setLayout(next,$('#fourth').value)
    for (const el of all('[data-layout]')) el.setAttribute('aria-pressed',el.dataset.layout===next)
    put($('#scope-legend span:last-child b'),$('#fourth').value==='dieTempC'?'结温 °C':'电能 mWh')
    update()
  }
  $('#fourth').onchange = () => layout(scope.layout)
  for (const el of all('[data-layout]')) el.onclick = () => layout(el.dataset.layout)
  for (const el of bases) el.onclick = () => {
    scope.setTimebase(base = el.dataset.base)
    update()
  }
  function freezeEnvelope() {
    if (envelope && !history && !frozen) {
      frozen = true
      update()
    }
  }
  canvas.addEventListener('wheel', () => { base = null; freezeEnvelope(); update() }, {passive:true})
  canvas.addEventListener('pointermove', () => { if (scope.drag?.moved) freezeEnvelope() })
  function arm() {
    const level = $('#level').valueAsNumber
    const invalid = !Number.isFinite(level)
    scope.trigger = new EdgeTrigger({mode:invalid?'off':$('#trigger-mode').value, channel:$('#trigger-channel').value,
      slope:$('#slope').value,level:invalid?0:level})
    update()
    if (invalid) put(lamp,'请输入有效阈值')
  }
  $('.trigger-bar').oninput = arm
  function waveform(points, meta) {
    if (envelope && (!http() || !points.length)) {
      envelope = null
      if (!history) follow()
    } else if (envelope && !history && !frozen) {
      // WP2 publishes a complete history with a revised last bucket each poll.
      envelope.loadPoints(points)
      bucketSpanMs = meta?.bucketSpanMs
      scope.snapshot = envelope
    }
    update()
  }
  function follow() {
    if (history) return
    clearCursors()
    frozen = false
    scope.resume()
    if (envelope) waveform(app.waveformEnvelope,app.waveformMeta)
  }
  function resetLive() {
    app.buffer.clear()
    if (!history) follow()
  }
  function togglePause() {
    if (history) return
    if (paused()) follow()
    else if (envelope) freezeEnvelope()
    else scope.pause()
    if (app.page !== 'scope') app.notify(paused()?'示波器已暂停':'示波器继续采集')
  }
  async function load(file) {
    if (!file) return
    if (file.size > 24*1024*1024 || !/\.(csv|json)$/i.test(file.name)) throw new Error('请选择 24 MB 以内的 CSV / JSON')
    const text = await file.text()
    const csv = /\.csv$/i.test(file.name)
    const {points,meta} = csv ? {points:parseScopeCsv(text)} : parseScopeJson(text)
    if (!points.length || points.length > 60000) throw new Error('回放须包含 1–60,000 个采样点')
    const snapshot = new ScopeRingBuffer(Math.max(1000,points.length))
    snapshot.loadPoints(points)
    // CSV has no metadata. Our envelope exports contain only min/max timestamp pairs.
    replayEnvelope = csv ? points.length % 2 === 0 && points.every((p,i) =>
      p.tsMs === points[i ^ 1].tsMs && p.dieTempC == null && !p.energyMwh && !p.chargeMah)
      : meta?.source === 'envelope'
    history = true
    scope.snapshot = snapshot
    scope.trigger.rearm()
    scope.setTimebase(base='all')
    clearCursors()
    replay.hidden = false
    put($('#replay span'),'离线回放 · '+file.name+' · '+points.length+' 点，实时数据独立保留')
    update()
  }
  const input = $('#session')
  input.onchange = () => { load(input.files[0]).catch(app.fail); input.value='' }
  canvas.ondragover = e => e.preventDefault()
  canvas.ondrop = e => { e.preventDefault(); load(e.dataTransfer.files[0]).catch(app.fail) }
  Object.assign(actions,{
    'toggle-envelope': () => {
      envelope = envelope ? null : new ScopeRingBuffer()
      follow()
    },
    pause:togglePause, follow, rearm: () => { follow(); arm() },
    empty: () => { resetLive(); app.refresh() },
    'import-scope': () => input.click(),
    'exit-replay': () => { history=false; replay.hidden=true; scope.setTimebase(base='10s'); follow() },
    csv: () => download('scope.csv',exportScopeCsv(scope.data)),
    json: () => download('scope.json',exportScopeJson(scope.data,{
      layout:scope.layout,fourth:scope.fourth,source:extrema()?'envelope':undefined,
    })),
    png: () => saveUrl('scope.png',scope.exportPngDataUrl()),
  })
  update()
  return {scope,refs,resetLive,togglePause,update,layout,waveform}
}

// Keep edits separate from the last readback. Only patch changed fields to
// avoid overwriting unrelated device settings and exceeding a USB line.
function editor(id, spec, baseline, check, errorId, badgeId) {
  const inputs = [...all('#'+id+' input')]
  function values() {
    return Object.fromEntries(inputs.map(el => [el.name,el.type === 'checkbox' ? el.checked : el.valueAsNumber]))
  }
  function changes() {
    return Object.fromEntries(Object.entries(values()).filter(([key,v]) => v !== baseline()[key]))
  }
  function refresh() {
    const diff = changes(), count = Object.keys(diff).length
    const loaded = Object.keys(spec).every(key => Object.hasOwn(baseline(),key))
    for (const el of inputs) el.closest('label').classList.toggle('is-dirty',loaded && el.name in diff)
    put($('#'+badgeId),!loaded ? '未读取' : count ? count+' 项未写入' : '已同步')
    let error = ''
    if (loaded || inputs.some(el => el.type === 'number' && el.value)) {
      try { check(values()) } catch (e) { error = e.message }
    }
    put($('#'+errorId),error)
  }
  function fill(data = baseline(), partial = false) {
    for (const el of inputs) {
      if (partial && !Object.hasOwn(data,el.name)) continue
      if (el.type === 'checkbox') el.checked = !!data[el.name]
      else el.value = data[el.name] ?? ''
    }
    refresh()
  }
  $('#'+id).oninput = refresh
  return {fill,changes,read: () => check(values())}
}

function setupControl(app, actions, wave) {
  const form = editor('protection', configFields, () => app.settings, validateProfile, 'config-error', 'dirty')
  const file = $('#profile')
  file.onchange = async () => {
    const selected = file.files[0], link = app.link
    file.value = ''
    if (!selected) return
    try {
      if (selected.size > 65536) throw new Error('配置文件不能超过 64 KB')
      const profile = validateProfile(JSON.parse(await selected.text()))
      if (link !== app.link) return
      form.fill(profile)
      app.notify('已导入保护参数，请核对后写入')
    } catch (e) { app.fail(e) }
  }
  async function read(link) {
    const next = await link.getSettings()
    if (link !== app.link) return
    app.settings = next
    form.fill()
    wave.refs()
  }
  Object.assign(actions,{
    enable: () => app.enable(),
    clear: async link => {
      await link.clearFault()
      app.notify('已请求清除故障，请核对输出状态')
    },
    energy: async link => {
      if (!await app.confirm('累计电量、电能及峰值会重置。已有波形仍会保留。','能量清零')) return
      if (link !== app.link) return
      await link.resetEnergy()
      app.notify('能量统计已清零')
    },
    mute: async link => {
      const muted = !(app.settings.buzzer_mute ?? app.latest.buzzerMuted)
      await link.updateSettings({buzzer_mute:muted})
      if (link !== app.link) return
      app.settings.buzzer_mute = muted
      form.fill({buzzer_mute:muted},true)
      app.notify(muted ? '蜂鸣器已静音' : '已恢复蜂鸣器')
    },
    'import-config': () => file.click(),
    'export-config': () => download('protection.json',form.read()),
    undo: () => form.fill(),
    'read-config': read,
    write: async link => {
      const profile = form.read(), patch = form.changes()
      if (!Object.keys(patch).length) return app.notify('保护参数没有变更')
      if ('uvp_v' in patch) patch.uvp_enabled = profile.uvp_enabled
      if (!await app.confirm('保护与遥控策略将立即生效并保存到设备，请核对阈值及远程权限。','写入 NVS')) return
      if (link !== app.link) return
      await link.updateSettings(patch)
      await read(link)
      if (link === app.link) app.notify('已写入并重新读取保护参数')
    },
  })
  return form
}

const wifiModes = {off:'关闭 Wi-Fi (OFF)', ap:'开启热点 (AP)', sta:'连接手机热点 / 路由器 (STA)'}
const remoteTypes = {portable:'便携按键',estop:'常在线急停'}
const usableIp = p => p?.ip && p.ip !== '0.0.0.0' ? p.ip : ''

function wireless() {
  return `<div class="two-columns wireless-grid">
    <section class="f-card">${heading('wifi','Wi-Fi 网络配置与状态')}
      ${row('模式','wifiMode')+row('当前 SSID','ssid')}
      <div class="f-row"><span>IP 地址</span><div class="toolbar">${readout('ip')}
        ${button('copy-ip',icon('copy')+'复制 IP','','hidden')}
        <button type="button" class="f-btn primary" data-switch-wifi hidden>切换到 Wi-Fi</button></div></div>
      ${row('本机 MAC','mac')+row('信道','channel')+row('信号 RSSI','rssi')+
        row('AP 已连客户端数','staClients')+row('HTTP 服务','httpStatus')}
      <p class="card-note" id="usb-ip" hidden></p>
      <div class="card-actions">${Object.entries(wifiModes).map(([key,label])=>device('wifi-'+key,label)).join('')}</div>
      <p class="card-note">新版固件会记住 Wi-Fi 开关和模式。板上切到 INFO 页，长按右键 1 秒即可开关 Wi-Fi。故障锁存时右键用于故障确认。</p>
      <form id="wifi-credentials" autocomplete="off">
        <fieldset disabled>
        <legend>网络凭据</legend>
        <p class="card-note">名称最多 32 字节，密码 8–64 字节。密码留空会保留原密码。</p>
        ${['ap','sta'].map((key,i) => `<p class="card-note">${i ?
          'STA · 换手机热点或路由器时只改下面这组。保存后，STA 模式会自动重连。其他模式请再点「连接手机热点 / 路由器 (STA)」。' :
          'AP · 让电脑直接连板子时使用。点「开启热点 (AP)」后，连接下面的热点即可，无需路由器。'}</p>
        <div class="parameter-grid">
          <label class="parameter-field"><span>${i?'手机热点 / 路由器名称 (STA)':'板子自建热点名称 (AP)'}</span>
            <input name="${key}_ssid" spellcheck="false" autocapitalize="none"></label>
          <label class="parameter-field"><span>${i?'手机热点 / 路由器密码 (STA)':'板子自建热点密码 (AP)'}</span>
            <input name="${key}_pass" type="password" autocomplete="new-password"></label>
          <label class="clear-pass"><input name="clear_${key}_pass" type="checkbox">
            清除 ${key.toUpperCase()} 密码${i?'':'（改为开放）'}</label>
        </div>`).join('')}
        <div class="card-actions">${device('wifi-save','保存凭据并应用','primary')}</div>
        </fieldset>
      </form>
    </section>
    <section class="f-card">${heading('network','ESP-NOW 遥控器配对与链路')}
      ${row('配对状态','paired')}
      <div class="f-row"><span>配对窗口</span><strong class="pill" id="pair-window" data-read="pairWindow"></strong></div>
      ${row('遥控器类型','remoteType')+row('对端 MAC','remoteMac')+row('链路状态','remoteLink')+
        row('信号强度','remoteRssi')+row('Session ID','remoteSessionId')+row('ESP-NOW 就绪态','espnow')}
      <div class="lease">
        <div class="slide-head"><label for="lease-progress">心跳租约</label>${readout('lease')}</div>
        <progress id="lease-progress" value="0" max="1"></progress>
      </div>
      <div class="card-actions">${device('pair','开启配对窗口 (30s)','primary')+device('unpair','关闭配对窗口')+
        device('forget-remote','解除遥控配对','danger')}</div>
    </section>
  </div>`
}

function setupWireless(app, actions) {
  const form = $('#wifi-credentials'), inputs = form.elements
  const hint = $('#usb-ip'), progress = $('#lease-progress'), copy = action('copy-ip')
  let pairingUntil = 0, baseline
  for (const key of ['ap','sta']) {
    const clear = inputs['clear_'+key+'_pass'], password = inputs[key+'_pass']
    clear.onchange = () => { password.disabled = clear.checked }
  }
  function fill(settings) {
    baseline = {ap_ssid:settings.ap_ssid, sta_ssid:settings.sta_ssid}
    for (const key of ['ap','sta']) {
      const password = inputs[key+'_pass'], hasPassword = settings['has_'+key+'_pass']
      inputs[key+'_ssid'].value = settings[key+'_ssid'] ?? ''
      inputs['clear_'+key+'_pass'].checked = password.disabled = false
      password.value = ''
      password.placeholder = hasPassword == null ? '留空保持不变' : hasPassword ? '已设置密码，留空保持不变' : '未设置（开放网络）'
    }
  }
  function reset() {
    pairingUntil = 0
    fill(app.online ? app.settings : {})
  }
  async function refreshSettings(link) {
    const settings = await link.getSettings()
    if (link !== app.link) return
    app.settings = settings
    app.refresh()
    return settings
  }
  async function configure(link, patch, label) {
    if (app.latest.transportSource === 'http' &&
        !await app.confirm('修改网络设置可能中断当前 HTTP 连接。请确认能够通过新网络或 USB 重新连接。',label)) return
    if (app.link !== link) return
    await link.configureWifi(patch)
    if (app.link !== link) return
    if (!patch.mode) fill({...app.settings,...patch})
    app.notify(label+' · 已应用')
    const updated = await refreshSettings(link)
    if (updated && !patch.mode) fill(updated)
  }
  for (const mode in wifiModes) {
    actions['wifi-'+mode] = link => configure(link,{enabled:mode !== 'off',mode},wifiModes[mode])
  }
  form.onsubmit = e => { e.preventDefault(); action('wifi-save').click() }
  actions['wifi-save'] = link => {
    const patch = buildWifiCredentialPatch({
      apSsid:inputs.ap_ssid.value, apPass:inputs.ap_pass.value, clearApPass:inputs.clear_ap_pass.checked,
      staSsid:inputs.sta_ssid.value, staPass:inputs.sta_pass.value, clearStaPass:inputs.clear_sta_pass.checked,
      baseline,
    })
    if (!Object.keys(patch).length) return app.notify('网络凭据没有变更')
    return configure(link,patch,'保存凭据并应用')
  }
  actions['copy-ip'] = async () => {
    const ip = usableIp(app.latest)
    if (!ip) return
    await copyText(ip)
    app.notify('已复制 IP 地址')
  }
  for (const key of ['pair','unpair']) actions[key] = async link => {
    const open = key === 'pair'
    await link.setPairing(open)
    if (link !== app.link) return
    pairingUntil = open ? performance.now()+30000 : 0
    app.notify(open ? '已请求开启配对窗口' : '已请求关闭配对窗口')
    app.refresh()
  }
  actions['forget-remote'] = async link => {
    if (!await app.confirm('将关闭配对窗口并删除已保存的遥控器。再次使用前需要重新配对。','解除遥控配对')) return
    if (link !== app.link) return
    await link.forgetRemote()
    if (link !== app.link) return
    pairingUntil = 0
    await refreshSettings(link)
    if (link === app.link) app.notify('已解除遥控配对')
  }
  function render(p) {
    const ip = usableIp(p)
    copy.hidden = !ip
    hint.hidden = p?.transportSource !== 'usb'
    if (!hint.hidden) {
      const network = p.wifiMode === 'ap' ? '请让电脑连接板子发出的热点' : '请让电脑和板子连接同一网络'
      put(hint, !p.wifiEnabled ? '请先开启板子热点 (AP) 或连接手机热点 / 路由器 (STA)。' :
        !usbDeviceIp(p) ? '正在等待板子获取 IP 地址。若长时间未连接，请核对热点名称和密码。' :
        !p.httpRunning ? '已识别设备 IP，正在等待板子启动 HTTP 服务。' :
        network + '，再点「切换到 Wi-Fi」。也可直接打开板载网页 http://'+ip+'/')
    }
    const lease = p?.remoteLeaseActive || p?.remoteMode === 'estop'
    const timeout = app.settings.remote_lease_ms
    progress.hidden = !p || !(timeout > 0)
    if (!progress.hidden) {
      progress.max = timeout
      progress.value = lease ? p.remoteLeaseRemainingMs : 0
    }
    if (!p) return {}
    const remaining = Math.ceil((pairingUntil-performance.now())/1000)
    const type = remoteTypes[p.remoteMode]
    return {
      wifiMode:p.wifiEnabled ? p.wifiMode.toUpperCase() : 'OFF', ssid:p.ssid || null, ip:ip || null,
      mac:p.mac || null, channel:p.channel || app.settings.espnow_channel, rssi:p.rssi ? p.rssi+' dBm' : null,
      staClients:p.staClients, httpStatus:p.httpRunning?'运行中':'已停止',
      paired:p.remotePaired?'已配对':'未配对',
      pairWindow:!p.pairingActive ? '关闭' : remaining > 0 ? `开启中 · 剩余 ${remaining}s` : '开启中',
      remoteType:type ? type+'开关' : '未连接', remoteMac:p.remoteMac || null,
      remoteLink:p.remoteLinked?'在线':'离线', remoteRssi:p.remoteRssi ? p.remoteRssi+' dBm' : null,
      remoteSessionId:p.remoteSessionId, espnow:p.espnowReady?'已就绪':'未就绪',
      lease:lease ? `${p.remoteLeaseRemainingMs} ms / ${timeout ?? '—'} ms`
        : timeout ? `未激活 · 0 ms / ${timeout} ms` : '未激活',
    }
  }
  return {reset,render}
}

const displayActions = {rotate:'屏幕旋转 90°↔270°',prev:'上一页',next:'下一页',
  diag_toggle:'切换彩条诊断',diag_off:'退出诊断',reinit:'LCD 重初始化',beep:'蜂鸣器测试'}
export function gpio10Readings({gpio10Command: command, gpio10Level: level}, demo = false) {
  const comparable = !demo && command != null && level != null
  return {
    gpio10Command: command == null ? '—' : command ? '开通 ON' : '关断 OFF',
    gpio10Level: demo ? '演示无回读' : level == null ? '不可用' : level ? '高电平 HIGH' : '低电平 LOW',
    gpio10Check: comparable ? (command === level ? '一致' : '不一致') :
      !demo && command == null ? '固件未提供' : '无法比对',
    mismatch: comparable && command !== level,
  }
}
function calibrate() {
  return `<section class="f-card">
      ${heading('eq','校准参数','<span class="pill" id="cal-dirty"></span>')}
      <div class="shunt-info detail-grid">${cells({nominal:'标称分流',equivalent:'当前等效分流',shuntMv:'原始分流电压'})}</div>
      ${fields('calibration',calFields)}
      <p class="bad" id="cal-error"></p>
      <div class="card-actions">${device('reset-cal','恢复默认校准 (gain=1, offset=0)')+
        button('undo-cal','撤销变更')+device('read-cal','读取校准')+device('apply-cal','写入校准','primary')}</div>
    </section>
    <div class="wizard-grid">
      <section class="wizard-card"><span class="step-icon">${icon('crosshair')}</span>
        <h2>零点去偏 · 2 s</h2>
        <p class="card-note">确保待校准通道的实际输入为零。关断负载后母线仍可能带电。结果仅填入表单。</p>
        <select id="zero-channel" aria-label="去偏通道"><option value="current">电流 · 0 A</option>
          <option value="voltage">电压 · 0 V</option><option value="both">电流与电压</option></select>
        <output id="zero-result" class="subtle"></output>${device('zero','采样 2 秒')}</section>
      ${['current','voltage'].map((key,i) => `<section class="wizard-card"><span class="step-icon">${icon(i?'zap':'waveform')}</span>
        <h2>${i?'电压':'电流'}增益 · 标准表</h2>
        ${row('实时读数',i?'measuredV':'measuredI')}
        <label class="parameter-field"><span>标准表读数</span><div class="unit-input">
          <input type="number" step="any" id="ref-${key}"><span>${i?'V':'A'}</span></div></label>
        <output id="result-${key}" class="subtle">使用已写入的校准参数计算</output>
        ${device('gain-'+key,'反算并填入增益')}</section>`).join('')}
    </div>
    <section class="f-card">${heading('display','IO10 与系统诊断',device('refresh-diagnostics','立即刷新'))}
      <p class="card-note" id="diagnostics-error" role="status" hidden></p>
      <div class="detail-grid" id="gpio10-diagnostics">${cells({
        gpio10Command:'IO10 控制指令',gpio10Level:'IO10 实际电平',gpio10Check:'指令与电平比对',
      })}</div>
      <p class="card-note">每秒回读一次 IO10。高电平表示使能脚为高，负载端电压需单独确认。</p>
      <div class="detail-grid">${cells({
        uptime:'运行时间',lcdReady:'LCD 就绪',lcdRotation:'屏幕方向',displayPage:'显示模式 / 当前页',
        fps:'帧率',frameMs:'帧耗时',frames:'总帧数',renderErrors:'渲染错误 / 错误码 / 失败行',
        resetReason:'复位原因',clicks:'左 / 右键计数',stack:'UI / Input 任务栈余量',lowMask:'按键低电平掩码',
      })}</div>
      <div class="card-actions">${Object.entries(displayActions).map(([key,name])=>device('display-'+key,name)).join('')}</div>
    </section>
    <section class="f-card">${heading('terminal','串口原始终端',`<div class="toolbar">
      <input type="search" id="terminal-filter" placeholder="筛选收发内容" aria-label="筛选收发内容">
      <label><input id="autoscroll" type="checkbox" checked> 自动滚屏</label>
      ${button('copy-terminal','复制')+button('clear-terminal','清空')}</div>`)}
      <p class="card-note" id="terminal-note" hidden>原始串口终端仅限 USB 连接或演示模式；上方结构化屏幕诊断、Wi-Fi 配网与遥控配对已全面支持 Wi-Fi HTTP。</p>
      <div class="console-box" id="terminal" tabindex="0"></div>
      <form class="console-input"><input id="command" autocomplete="off" spellcheck="false" placeholder="CLI / JSON-line，例如 bench status" aria-label="串口命令">
        ${device('send','发送','primary')}</form>
      <p class="card-note">保留最近 500 行。原始命令可改变设备状态，修改参数后请重新读取。</p>
    </section>`
}

function checkCalibration(cal) {
  const {valid, errors} = validateCalibration(cal)
  if (!valid) throw new Error(errors.join('，'))
  return cal
}
function setupCalibration(app, actions) {
  const gpio10 = $('#gpio10-diagnostics')
  const form = editor('calibration',calFields,() => app.calibration,checkCalibration,'cal-error','cal-dirty')
  const result = $('#zero-result'), channel = $('#zero-channel')
  let sampling
  function cancelZero() {
    clearTimeout(sampling?.timer)
    sampling = null
    channel.disabled = false
    put(result,'')
  }
  function sample(point) {
    if (!sampling) return
    if (performance.now() <= sampling.until) sampling.points.push(point)
  }
  function render() {
    if (sampling) put(result,'采样中 · '+sampling.points.length+' 点')
    const d = app.diagnostics, error = $('#diagnostics-error')
    error.hidden = !app.diagnosticsError
    if (!error.hidden) put(error,'暂时无法读取诊断，旧版固件可能不支持此功能。'+app.diagnosticsError)
    const pins = app.online && d && !app.diagnosticsError
      ? gpio10Readings(d,app.latest?.transportSource === 'demo') : null
    gpio10.classList.toggle('mismatch', !!pins?.mismatch)
    if (!pins) return {}
    return {
      ...pins,
      uptime:formatDurationHms(d.uptimeMs),lcdReady:d.ready?'是':'否',lcdRotation:d.rotation+'°',
      displayPage:d.mode+' / '+d.page,fps:d.fps+' FPS',frameMs:d.frameMs+' ms',frames:d.frames,
      renderErrors:`${d.errors} / ${d.lastError} / ${d.failedY}`,resetReason:d.resetReason,
      clicks:d.leftClicks+' / '+d.rightClicks,stack:d.uiStackFree+' / '+d.inputStackFree+' B',lowMask:d.lowMask,
    }
  }
  function finishZero() {
    const {points, mode} = sampling
    cancelZero()
    try {
      if (points.length < 2 || points.at(-1).tsMs <= points[0].tsMs) throw new Error('有效采样不足，请检查数据流')
      const {stats,current_offset_a,voltage_offset_v} = computeZeroOffsets(points,app.calibration)
      const patch = {}, lines = []
      if (mode !== 'voltage') {
        patch.current_offset_a = current_offset_a
        lines.push('均流 '+format(stats.current.mean,6)+' A')
      }
      if (mode !== 'current') {
        patch.voltage_offset_v = voltage_offset_v
        lines.push('均压 '+format(stats.voltage.mean,6)+' V')
      }
      checkCalibration({...app.calibration,...patch})
      form.fill(patch,true)
      put(result,stats.count+' 点 · '+lines.join(' · '))
    } catch (e) { put(result,e.message) }
    app.refresh()
  }
  function gain(key, measured, gainKey, offsetKey) {
    const cal = checkCalibration(app.calibration)
    if (!app.latest.valid) throw new Error('需要有效实时读数')
    const input = $('#ref-'+key), offset = cal[offsetKey]
    if (offsetKey in form.changes()) throw new Error('请先写入或撤销该通道的零点变更')
    const {nextGain,errorPct} = computeGainFromReference({
      measured, reference: input.valueAsNumber, currentGain: cal[gainKey], offset,
    })
    checkCalibration({...cal,[gainKey]:nextGain})
    form.fill({[gainKey]:nextGain},true)
    put($('#result-'+key),'误差 '+format(errorPct,3)+'% · 建议增益 '+format(nextGain,6))
  }
  for (const key of ['current','voltage']) {
    $('#ref-'+key).oninput = () => put($('#result-'+key),'使用已写入的校准参数计算')
  }
  function reset() {
    cancelZero()
    form.fill()
    for (const key of ['current','voltage']) {
      const input = $('#ref-'+key)
      input.value = ''
      input.oninput()
    }
  }
  async function read(link) {
    const next = await link.getCalibration()
    if (link !== app.link) return
    app.calibration = next
    reset()
    app.refresh()
  }
  async function write(link, cal, message, title) {
    if (!await app.confirm(message,title) || link !== app.link) return
    const fields = Object.fromEntries(Object.entries(cal).filter(([key,v]) =>
      Math.fround(v) !== Math.fround(app.calibration[key])))
    if (!Object.keys(fields).length) return app.notify('校准参数没有变化')
    try {
      await link.updateCalibration(fields)
      if (link !== app.link) return
      const actual = await link.getCalibration()
      if (link !== app.link) return
      verifyCalibration(cal, actual)
      app.calibration = actual
      reset()
      app.refresh()
      app.notify('校准已写入，四项参数回读一致')
    } catch (e) {
      if (link !== app.link) return
      const message = '校准未确认，已保留输入。请先读取校准核对设备值。'+e.message
      put($('#cal-error'),message)
      throw new Error(message)
    }
  }
  Object.assign(actions,{
    'read-cal':read, 'undo-cal':reset,
    'apply-cal': link => write(link,form.read(),'校准会影响测量与保护判断，请确认参考值及偏移量。','写入校准'),
    'reset-cal': link => write(link,{shunt_gain:1,voltage_gain:1,current_offset_a:0,voltage_offset_v:0},
      '将覆盖设备校准参数，电流与电压增益均设为 1，偏移均设为 0。此操作会影响测量与保护判断。','恢复默认校准'),
    'refresh-diagnostics': () => app.refreshDiagnostics(true),
    zero: () => {
      checkCalibration(app.calibration)
      if (sampling) return
      channel.disabled = true
      sampling = {mode:channel.value,points:[],until:performance.now()+2000,timer:setTimeout(finishZero,2000)}
      put(result,'采样中…')
      app.refresh()
    },
    'gain-current': () => gain('current',app.latest.currentA,'shunt_gain','current_offset_a'),
    'gain-voltage': () => gain('voltage',app.latest.voltageV,'voltage_gain','voltage_offset_v'),
  })
  for (const key in displayActions) actions['display-'+key] = async link => {
    await link.controlDisplay(key)
    if (link !== app.link) return
    app.notify(displayActions[key]+' · 已执行')
    await app.refreshDiagnostics(true)
  }
  return {reset,sample,render,cancelZero,get sampling() { return !!sampling }}
}

function setupTerminal(app, actions) {
  const box = $('#terminal'), input = $('#command'), filter = $('#terminal-filter'), scroll = $('#autoscroll')
  const lines = []
  let lastRx, pending = 0
  const matches = item => item.text.toLowerCase().includes(filter.value.toLowerCase())
  function flush() {
    if (!pending) return
    const fragment = document.createDocumentFragment()
    for (const item of lines.slice(-pending)) {
      const el = document.createElement('div')
      el.className = item.direction
      el.textContent = item.text
      el.hidden = !matches(item)
      fragment.append(el)
    }
    while (box.childElementCount > lines.length-pending) box.firstChild.remove()
    box.append(fragment)
    pending = 0
    if (scroll.checked) box.scrollTop = box.scrollHeight
  }
  function line(direction,text) {
    // SerialTransport reports non-RPC replies via both onLine and onText.
    if (direction === 'rx') {
      if (lastRx === text) { lastRx = null; return }
      lastRx = text
      queueMicrotask(() => { lastRx = null })
    }
    lines.push({direction,text:direction.toUpperCase()+'  '+text})
    if (lines.length > 500) lines.shift()
    pending = Math.min(lines.length,pending+1)
    if (app.page === 'calibrate') app.refresh()
  }
  filter.oninput = () => { pending = lines.length; flush() }
  scroll.onchange = () => { if (scroll.checked) box.scrollTop = box.scrollHeight }
  $('.console-input').onsubmit = e => { e.preventDefault(); action('send').click() }
  Object.assign(actions,{
    'clear-terminal': () => { lines.length = pending = 0; box.replaceChildren() },
    'copy-terminal': async () => {
      await copyText(lines.filter(matches).map(item => item.text).join('\n'))
      app.notify('已复制筛选后的终端内容')
    },
    send: async link => {
      const text = input.value.trim()
      if (!text) return
      if (new TextEncoder().encode(text).length > 384) throw new Error('每条命令限单行 384 字节')
      const json = text.startsWith('{') ? JSON.parse(text) : null
      if (/^on(?:\s|$)/i.test(text) || (String(json?.cmd).toLowerCase() === 'output' && json.enabled === true)) {
        if (!await app.confirm('此命令将直接开通输出，请先核对接线和负载。','发送开通命令')) return
      }
      if (link !== app.link) return
      if (app.latest.transportSource === 'demo') line('tx',text)
      await link.sendRawLine(text)
      if (input.value.trim() === text) input.value = ''
    },
  })
  return {line,flush}
}

function settings() {
  return `<div class="two-columns">
    <section class="f-card">${heading('network','连接策略')}
      <label class="setting-row">采样间隔<select id="default-interval">${$('#interval-select').innerHTML}</select></label>
      <label class="setting-row">波形缓冲容量<select id="capacity">
        ${[5000,15000,30000,60000].map(n=>`<option value="${n}">${n.toLocaleString('en-US')} 点</option>`).join('')}</select></label>
      <label class="setting-row">意外断开后自动重连（每 3 秒）<input type="checkbox" id="reconnect"></label>
    </section>
    <section class="f-card">${heading('waveform','离线演示')}
      <p class="card-note">选择场景即可开始演示。切换场景会保留当前输出与故障状态。</p>
      <div class="parameter-grid scenarios">${Object.entries(DEMO_SCENARIOS).map(([value,name]) =>
        `<button class="f-btn" data-scenario="${value}">${name}</button>`).join('')}</div>
    </section>
  </div>
  <section class="f-card">${heading('palette','主题与材质',button('reset-appearance','恢复默认外观'))}
    <div class="theme-options">
      <div class="seg"><button data-theme-choice="dark">深色</button><button data-theme-choice="light">浅色</button></div>
      <div class="seg"><button data-glass-choice="on">毛玻璃</button><button data-glass-choice="off">实心</button></div>
    </div>
    <div class="accent-options">
      <div class="accent-swatches">${ACCENT_PRESETS.map(({name,hex})=>`<button class="accent-swatch" title="${name}" aria-label="${name}"
        style="--swatch:${hex}" data-accent="${hex}"></button>`).join('')}</div>
      <div class="accent-custom"><label for="accent-color">自定义强调色</label><input id="accent-color" type="color">
        <input id="accent-hex" aria-label="十六进制颜色" maxlength="9" spellcheck="false"></div>
    </div>
  </section>
  <section class="f-card">${heading('image','壁纸',`<div class="wall-controls">
    <label><input type="checkbox" id="bg-enabled"> 显示壁纸</label>
    <label><input type="checkbox" id="bg-rotate"> 每 10 秒轮换预设</label>${button('reset-bg','重置壁纸')}</div>`)}
    <div class="wallpaper-grid">${BG_PRESETS.map(({name,path,description},i)=>`<button class="bg-thumb" title="${description}" data-bg="${i}">
      <img src="${path}" alt=""><span>${name}</span></button>`).join('')}</div>
    <div class="slide-row"><label for="bg-blur" class="slide-head">模糊半径<output id="blur-value"></output></label>
      <input type="range" min="0" max="28" id="bg-blur"></div>
    <div class="wall-controls"><input id="wallpaper" type="file" accept="image/png,image/jpeg,image/webp" hidden>
      ${button('upload-bg',icon('upload')+'上传壁纸')+button('use-bg','使用自定义壁纸')+button('forget-bg','删除自定义壁纸')}
      <span id="bg-status" class="subtle"></span></div>
  </section>
  <section class="f-card">${heading('message','操作与诊断日志',`<div class="toolbar">
    <select id="log-level" aria-label="日志级别"><option value="">全部级别</option><option value="info">信息</option>
      <option value="warn">警告</option><option value="error">错误</option></select>
    <input type="search" id="log-filter" aria-label="搜索日志" placeholder="搜索日志">
    <span id="log-count" class="subtle"></span>${button('export-logs','导出筛选结果')+button('export-all','导出全部 JSON')}</div>`)}
    <div class="log-wrap"><table class="log-table"><thead><tr><th>时间</th><th>级别</th><th>内容</th></tr></thead><tbody></tbody></table></div>
  </section>`
}

function setupAppearance(app, actions) {
  const toggle = $('#theme-toggle'), color = $('#accent-color'), hex = $('#accent-hex')
  const enabled = $('#bg-enabled'), rotate = $('#bg-rotate'), blur = $('#bg-blur'), file = $('#wallpaper')
  function paint({theme,glass,accent}) {
    toggle.innerHTML = icon(theme==='dark'?'sun':'moon')
    toggle.title = theme==='dark'?'切换至浅色':'切换至深色'
    toggle.setAttribute('aria-label',toggle.title)
    for (const el of all('[data-theme-choice]')) el.setAttribute('aria-pressed',el.dataset.themeChoice === theme)
    for (const el of all('[data-glass-choice]')) el.setAttribute('aria-pressed',el.dataset.glassChoice === glass)
    for (const el of all('[data-accent]')) el.setAttribute('aria-pressed',el.dataset.accent === accent)
    color.value = accent.slice(0,7)
    hex.value = accent
    app.refresh()
  }
  for (const el of all('[data-theme-choice]')) el.onclick = () => setTheme(el.dataset.themeChoice)
  for (const el of all('[data-glass-choice]')) el.onclick = () => setGlass(el.dataset.glassChoice)
  for (const el of all('[data-accent]')) el.onclick = () => setAccent(el.dataset.accent)
  color.oninput = () => setAccent(color.value)
  hex.onchange = () => {
    if (!setAccent(hex.value)) {
      hex.value = getAppearance().accent
      app.notify('请输入有效十六进制颜色','warn')
    }
  }
  hex.onkeydown = e => { if (e.key === 'Enter') hex.blur() }
  function wallpaper(bg) {
    enabled.checked = bg.enabled
    rotate.checked = bg.autoRotate
    rotate.disabled = !bg.enabled || bg.mode==='custom'
    blur.value = bg.blur
    put($('#blur-value'),bg.blur+' px')
    for (const el of all('[data-bg]')) {
      el.setAttribute('aria-pressed',bg.enabled && bg.mode === 'preset' && +el.dataset.bg === bg.index)
    }
    action('use-bg').disabled = action('forget-bg').disabled = !bg.hasCustom
    action('use-bg').classList.toggle('primary',bg.enabled && bg.mode === 'custom')
    put($('#bg-status'),bg.persisted?'图片保存在当前浏览器':'存储空间不足，壁纸设置仅对本次会话有效')
  }
  for (const el of all('[data-bg]')) el.onclick = () => setBgPreset(+el.dataset.bg)
  enabled.onchange = () => setBgEnabled(enabled.checked)
  rotate.onchange = () => setBgAutoRotate(rotate.checked)
  blur.oninput = () => setBgBlur(blur.value)
  file.onchange = () => {
    if (file.files[0]) uploadBgFile(file.files[0]).catch(app.fail)
    file.value = ''
  }
  Object.assign(actions,{
    'reset-appearance':resetAppearance, 'reset-bg':resetBg,
    'upload-bg': () => file.click(), 'use-bg': () => setBgCustomDataUrl(), 'forget-bg': () => setBgCustomDataUrl(null),
  })
  subscribeAppearance(paint)
  subscribeBg(wallpaper)
  paint(getAppearance())
  wallpaper(getBgState())
}

function setupLogs(app, actions) {
  const recent = $('.event-list'), body = $('.log-table tbody'), level = $('#log-level'), filter = $('#log-filter')
  const matches = entry => (!level.value || entry.level === level.value) &&
    entry.message.toLowerCase().includes(filter.value.trim().toLowerCase())
  function logRow(entry) {
    const tr = document.createElement('tr')
    tr.dataset.level = entry.level
    for (const value of [new Date(entry.time).toLocaleString('zh-CN',{hour12:false}),entry.level,entry.message]) {
      tr.insertCell().textContent = value
    }
    return tr
  }
  function count() { put($('#log-count'),body.childElementCount+' / '+app.logs.length) }
  level.onchange = filter.oninput = () => {
    body.replaceChildren(...app.logs.filter(matches).reverse().map(logRow))
    count()
  }
  actions['export-logs'] = () => download('filtered-logs.json',app.logs.filter(matches))
  actions['export-all'] = () => download('logs.json',app.logs)
  return entry => {
    const el = document.createElement('div')
    el.className = 'event-item '+entry.level
    const time = document.createElement('time')
    time.className = 'event-time'
    time.textContent = new Date(entry.time).toLocaleTimeString('zh-CN',{hour12:false})
    el.append(document.createElement('i'),time,entry.message)
    recent.prepend(el)
    if (recent.childElementCount > 5) recent.lastChild.remove()
    if (matches(entry)) body.prepend(logRow(entry))
    count()
  }
}

function setupPreferences(app) {
  const interval = $('#default-interval'), capacity = $('#capacity'), reconnect = $('#reconnect')
  const scenarios = all('[data-scenario]')
  interval.onchange = () => app.configure({intervalMs:+interval.value}).catch(app.fail)
  capacity.onchange = () => app.configure({capacity:+capacity.value}).catch(app.fail)
  reconnect.onchange = () => app.configure({reconnect:reconnect.checked}).catch(app.fail)
  for (const el of scenarios) el.onclick = () => app.demo(el.dataset.scenario).catch(app.fail)
  return () => {
    interval.value = app.prefs.intervalMs
    capacity.value = app.prefs.capacity
    reconnect.checked = app.prefs.reconnect
    interval.disabled = app.busy
    for (const el of scenarios) {
      el.disabled = app.busy
      const active = app.online && app.latest.transportSource === 'demo' && app.scenario === el.dataset.scenario
      el.setAttribute('aria-pressed',active)
      el.classList.toggle('primary',active)
    }
  }
}

function flash() {
  return `<section class="f-card toolbar" id="monitor-tools">
    <strong>监控连接</strong><span class="subtle">顶栏连接监控后可控制输出</span>
    <span>负载输出 · ${readout('output')}</span>
    ${device('enable','开通输出')}${device('stop','关断输出','danger')}
    ${device('reset-usb','USB 监控复位')}
  </section>
  <div class="two-columns" id="flasher"></div>
  <section id="splash" class="f-card"></section>`
}

function wifiSummary(p) {
  if (!p.wifiEnabled) return '已关闭'
  const network = [p.wifiMode.toUpperCase(),p.ssid,usableIp(p)].filter(Boolean).join(' · ')
  if (p.wifiMode === 'ap') return network+' · '+p.staClients+' 设备'
  return p.rssi ? network+' ('+p.rssi+' dBm)' : network
}

function telemetry(p, settings, calibration) {
  if (!p) return {state:'未连接'}
  const shunt = boardShuntInfo(p.board,calibration.shunt_gain)
  const model = shunt.label+' · '+(shunt.sensorName ?? p.sensor)
  const remote = [remoteTypes[p.remoteMode],p.remoteLinked?'在线':p.remotePaired?'已配对 · 离线':'未配对']
  if (p.remoteLeaseActive) remote.push('租约 '+format(p.remoteLeaseRemainingMs/1000,1)+' s')
  const values = {
    sessionPeak:p.monitor?.samples ? format(p.monitor.power.peak,4)+' W' : '—',
    state:p.state, output:p.outputEnabled?'已开通':'已关断', source:p.source,
    wifi:wifiSummary(p), remote:remote.filter(Boolean).join(' · '),
    hardware:shunt.nominalMohm ? `${model} (${shunt.nominalMohm} mΩ)` : model,
    nominal:`${format(shunt.nominalMohm)} mΩ (${model})`,
    equivalent:format(shunt.equivalentMohm,4)+' mΩ', shuntMv:format(p.shuntVoltageV*1000,3)+' mV',
    sensorStatus:p.sensorOnline?'在线':'离线', onDuration:formatDurationHms(p.onDurationMs),
    sampleRates:`${format(p.effectiveHz,1)} / ${format(p.pollHz,1)} Hz`, rotation:p.rotation+'°',
    enableEpoch:p.enableEpoch, activeRuntime:formatDurationHms(p.activeRuntimeMs), validSamples:p.validSamples,
    confirmed:p.localConfirmed?'是':'否',
    leaseRequired:settings.remote_estop_lease_required == null ? null : settings.remote_estop_lease_required?'已启用':'未启用',
    fault:p.fault === 'NONE'?'无':p.fault, advice:FAULT_CODE_LABELS[p.fault] ?? '请检查设备',
    charge:format(p.chargeMah,2)+' mAh', energyMwh:format(p.energyMwh,2),
    temperature:p.hasDieTemp?'结温 '+format(p.dieTempC,2)+' °C':'无结温数据',
  }
  for (const key of ['ocp_debounce_ms','ovp_debounce_ms','uvp_debounce_ms','sensor_stale_timeout_ms','enable_min_interval_ms','otp_ext_c']) {
    if (Number.isFinite(settings[key])) values[key] = settings[key]+(key === 'otp_ext_c' ? ' °C' : ' ms')
  }
  if (p.valid) {
    values.voltageV = format(p.voltageV)
    values.currentA = format(p.currentA)
    values.powerW = format(p.powerW)
    values.measuredV = values.voltageV+' V'
    values.measuredI = values.currentA+' A'
  }
  for (const [,,unit,,,key] of metrics.slice(0,3)) values[key] = '累计峰值 '+format(p[key])+' '+unit
  if (p.state === 'FAULT_LATCHED') {
    const unit = {OVER_CURRENT:' A',OVER_VOLTAGE:' V',UNDER_VOLTAGE:' V',OVER_TEMP_DIE:' °C',OVER_TEMP_EXT:' °C'}[p.fault] || ''
    values.faultPeak = format(p.faultPeak)+unit
    values.faultThreshold = format(p.faultThreshold)+unit
    values.cleared = p.conditionCleared?'是':'否'
  }
  return values
}

export function mountPages(app, ScopeController) {
  const templates = {overview, scope:scopeView, control, wireless, calibrate, flash, settings}
  const actions = {}, content = $('#content')
  const readings = {}
  for (const [id,template] of Object.entries(templates)) {
    const page = document.createElement('section')
    page.className = 'page'
    page.id = 'page-'+id
    page.hidden = true
    const title = $('[data-page='+id+']').getAttribute('aria-label')
    page.innerHTML = `<header class="page-heading"><h1 class="page-title">${title}</h1></header>${template()}`
    content.append(page)
    readings[id] = page.querySelectorAll('[data-read]')
  }

  const renderMonitor = mountMonitor($('#monitor'), async body => {
    const link = app.link
    await link.setMonitor(body)
    if (link === app.link) await link.getStatus()
  }, app.fail, body => app.link.getMonitorHistory(body))
  const drawOverview = overviewRenderer(app)
  const wave = setupScope(app,ScopeController,actions)
  const protection = setupControl(app,actions,wave)
  const radio = setupWireless(app,actions)
  const cal = setupCalibration(app,actions)
  const terminal = setupTerminal(app,actions)
  const appendLog = setupLogs(app,actions)
  const preferences = setupPreferences(app)
  setupAppearance(app,actions)
  actions['reset-usb'] = () => app.resetMonitor()
  mountFlashPanel($('#flasher'), {claimSerial:app.claimSerial, releaseSerial:app.releaseSerial,
    record:app.record, notify:app.notify, confirm:app.confirm.bind(app), dismiss:() => app.dismiss?.(), download})
  mountSplashPanel($('#splash'), {download,notify:app.notify})
  protection.fill()
  radio.reset()
  cal.reset()

  const devices = all('[data-device]'), command = $('#command'), empty = $('.scope-canvas .chart-empty')
  const wifiSwitches = all('[data-switch-wifi]')
  const pending = new Set()
  function buttons() {
    const online = app.online && !app.busy, serial = online && !!app.link.sendRawLine
    command.disabled = !serial
    $('#terminal-note').hidden = app.latest?.transportSource !== 'http'
    const configuring = [...pending].some(key => key.startsWith('wifi-'))
    for (const button of wifiSwitches) {
      button.hidden = !(app.online && usbDeviceIp(app.latest) && app.latest.httpRunning)
      button.disabled = !online || pending.size > 0 || cal.sampling
      put(button, app.busy && app.online ? '正在连接…' : '切换到 Wi-Fi')
    }
    $('#wifi-credentials fieldset').disabled = !online || configuring
    for (const el of devices) {
      const key = el.dataset.do
      let disabled = !online || pending.has(key)
      if (key === 'enable') disabled ||= app.latest?.state !== 'OFF'
      if (key === 'reset-usb') disabled ||= app.latest?.transportSource !== 'usb' || app.latest.outputEnabled
      if (key === 'clear') disabled ||= app.latest?.state !== 'FAULT_LATCHED'
      if (key === 'mute') put(el,(app.settings.buzzer_mute ?? app.latest?.buzzerMuted)?'恢复蜂鸣器':'蜂鸣器静音')
      if (key === 'send') disabled ||= !serial
      if (key.startsWith('wifi-')) disabled ||= configuring
      if (['zero','apply-cal','reset-cal','read-cal','gain-current','gain-voltage'].includes(key)) disabled ||= cal.sampling ||
        ['apply-cal','read-cal','reset-cal'].some(k => pending.has(k))
      if (el.disabled !== disabled) el.disabled = disabled
    }
  }
  content.addEventListener('click',async event => {
    const el = event.target.closest('[data-do],[data-go]')
    if (!el || el.disabled) return
    event.preventDefault()
    if (el.dataset.go) return app.navigate(el.dataset.go)
    const key = el.dataset.do
    if (key === 'stop') return app.emergencyStop()
    const deviceAction = el.hasAttribute('data-device')
    if (deviceAction) {
      if (!app.online || app.busy || pending.has(key)) return
      pending.add(key)
      buttons()
    }
    try { await actions[key](app.link) }
    catch (error) { app.fail(error) }
    finally {
      if (deviceAction) { pending.delete(key); buttons() }
    }
  })

  function sync() {
    if (app.busy && app.link && !app.latest) wave.resetLive()
    preferences()
    buttons()
    wave.refs()
    wave.update()
  }
  function connected() {
    protection.fill()
    radio.reset()
    cal.reset()
    if (!app.latest.hasDieTemp) {
      $('#fourth').value = 'energyMwh'
      wave.layout(wave.scope.layout)
    }
  }
  function disconnected() {
    cal.cancelZero()
    renderMonitor(null,false)
    radio.reset()
    wave.waveform([],null)
    pending.clear()
  }
  function sample(point) {
    cal.sample(point)
    if (empty.hidden !== !!wave.scope.data.length) empty.hidden = !!wave.scope.data.length
  }
  let lastState, lastMuted, wasSampling
  function render(page,point) {
    if (lastState !== point?.state || lastMuted !== point?.buzzerMuted || wasSampling !== cal.sampling) {
      lastState = point?.state
      lastMuted = point?.buzzerMuted
      wasSampling = cal.sampling
      buttons()
    }
    renderMonitor(point?.monitor, app.online, point?.valid && point.sensorOnline, point?.transportSource === "demo")
    if (!readings[page]?.length) return
    const values = telemetry(point,app.settings,app.calibration)
    if (page === 'wireless') Object.assign(values,radio.render(point))
    if (page === 'calibrate') Object.assign(values,cal.render())
    for (const el of readings[page]) {
      const key = el.dataset.read
      put(el,values[key])
      if (key === 'state' && el.dataset.state !== values.state) el.dataset.state = values.state
    }
    if (page === 'overview') drawOverview()
    if (page === 'calibrate') terminal.flush()
  }
  return {scope:wave.scope,appendLog,sync,render,sample,line:terminal.line,connected,disconnected,
    resetLive:wave.resetLive,togglePause:wave.togglePause,waveform:wave.waveform}
}
