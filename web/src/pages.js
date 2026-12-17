import { icon } from './icons.js';
import {
  ACCENT_PRESETS, getAppearance, setTheme, setGlass,
  setAccent, resetAppearance, subscribeAppearance,
} from './appearance.js';
import {
  BG_PRESETS, getBgState, setBgPreset, setBgCustomDataUrl, uploadBgFile,
  setBgBlur, setBgAutoRotate, setBgEnabled, resetBg, subscribeBg,
} from './bg.js';

import { FAULT_CODE_LABELS, settingsPatch } from './protocol.js'
import { validateCalibration, computeZeroOffsets, computeGainFromReference } from './calibration.js'
import { DEMO_SCENARIOS } from './demo-sim.js'
import { EdgeTrigger, ScopeRingBuffer, downsampleMinMax, exportScopeCsv, exportScopeJson,
  parseScopeCsv, parseScopeJson } from './scope-engine.js'
import { mountFlashPanel } from './flash-panel.js'
import { mountSplashPanel } from './splash-panel.js'

const $ = selector => document.querySelector(selector)
const all = selector => document.querySelectorAll(selector)
const format = (n, digits = 3) => Number.isFinite(n) ? n.toFixed(digits) : '—'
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
  const blob = new Blob([typeof data === 'string' ? data : JSON.stringify(data, null, 2)],
    {type: json ? 'application/json' : 'text/plain;charset=utf-8'})
  const url = URL.createObjectURL(blob)
  saveUrl(name, url)
  setTimeout(() => URL.revokeObjectURL(url), 10000)
}
export async function copyText(text) {
  if (!navigator.clipboard) throw new Error('复制需要 HTTPS 或 localhost')
  await navigator.clipboard.writeText(text)
}
function button(id, name, cls = '', attrs = '') {
  return `<button class="f-btn ${cls}" data-do="${id}" ${attrs}>${name}</button>`
}
const device = (id, name, cls) => button(id, name, cls, 'data-device')
const heading = (glyph, title, extra = '') => `<h2 class="card-heading"><span>${icon(glyph)} ${title}</span>${extra}</h2>`
const readout = key => `<strong data-read="${key}">—</strong>`
const row = (text, key) => `<div class="f-row"><span>${text}</span>${readout(key)}</div>`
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
        <div class="parameter-grid">${['scope','control','calibrate','flash'].map(id =>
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
    </section>`
}

const measures = {
  dtSec:'Δt · s',avgV:'均压 · V',avgI:'均流 · A',avgP:'均功 · W',maxP:'峰值 · W',
  ppV:'Vpp · V',ppI:'Ipp · A',ppP:'Ppp · W',deltaMwh:'ΔmWh',deltaMah:'ΔmAh',
}
function scopeView() {
  return `<div class="scope-toolbar glass">
    <div class="seg"><button data-layout="split" aria-pressed="true">四通道分屏</button>
      <button data-layout="overlay">同屏叠加</button></div>
    <select id="fourth" aria-label="第四通道"><option value="dieTempC">芯片结温 °C</option><option value="energyMwh">累计电能 mWh</option></select>
    <div class="seg">${['5s','10s','30s','60s','5m','all'].map(k =>
      `<button data-base="${k}" aria-pressed="${k==='10s'}">${k==='all'?'全部':k}</button>`).join('')}</div>
    ${button('pause','暂停')+button('follow','实时跟随')+button('empty','清空缓冲')}
    <label><input type="checkbox" id="refs"> 保护阈值</label>
    <label><input type="checkbox" id="cursors"> A/B 测量</label>
  </div>
  <div class="trigger-bar glass">${icon('trigger')} 边沿触发
    <select id="trigger-mode" aria-label="触发模式"><option value="off">关闭</option><option value="normal">常规</option><option value="single">单次锁存</option></select>
    <select id="trigger-channel" aria-label="触发通道"><option value="voltageV">电压 V</option><option value="currentA" selected>电流 A</option><option value="powerW">功率 W</option></select>
    <select id="slope" aria-label="触发沿"><option value="rising">上升沿</option><option value="falling">下降沿</option></select>
    <label>阈值<input type="number" step="any" value="5" id="level"></label>
    ${button('rearm','重新武装 Rearm')}<span id="trigger-lamp" class="pill"></span>
  </div>
  <div class="confirm-bar" id="replay" hidden><span></span>${button('exit-replay','退出回放')}</div>
  <section class="f-card">
    <div class="card-heading"><span class="chart-legend" id="scope-legend">
      ${['电压 V','电流 A','功率 W','结温 °C'].map((t,i)=>`<span data-channel="${['voltage','current','power','temperature'][i]}"><i></i><b>${t}</b></span>`).join('')}</span>
      <span class="subtle" id="view-status"></span></div>
    <div class="scope-canvas"><canvas aria-label="四通道示波器"></canvas>
      <span class="chart-empty">连接设备或拖入 CSV / JSON</span><output class="scope-hud" hidden></output></div>
    <div class="card-actions">${button('csv','导出 CSV')+button('json','会话 JSON')+button('png','高清 PNG')+
      button('import-scope',icon('upload')+'导入回放')}<input id="session" type="file" accept=".csv,.json" hidden></div>
  </section>
  <section class="f-card" id="measure" hidden>${heading('cursors','A/B 区间测量','<span class="subtle" id="ab"></span>')}
    <div class="cursor-readings">${Object.entries(measures).map(([key,title]) =>
      `<div>${title}<br><strong id="m-${key}">—</strong></div>`).join('')}</div>
  </section>`
}
const action = key => $('[data-do="'+key+'"]')
function setupScope(app, ScopeController, actions) {
  const hud = $('.scope-hud'), canvas = $('.scope-canvas canvas'), lamp = $('#trigger-lamp')
  const replay = $('#replay'), pause = action('pause'), bases = all('[data-base]')
  let history = false, base = '10s'
  function measure(result, cursors) {
    put($('#ab'),cursors.map((t,i)=> (i?'B ':'A ')+format(t,1)+' ms').join(' · ')+' · 点击放置，拖动调整')
    for (const key in measures) put($('#m-'+key),format(result?.[key],5))
  }
  const scope = new ScopeController(canvas, {
    buffer: app.buffer,
    onMeasure: measure,
    onHover: p => {
      hud.hidden = !p
      if (p) put(hud, `${format(p.tsMs/1000)} s  ${format(p.voltageV)} V  ${format(p.currentA)} A  ${format(p.powerW)} W  `+
        (scope.fourth === 'dieTempC' ? format(p.dieTempC,2)+' °C' : format(p.energyMwh)+' mWh'))
    },
    onTrigger: update, onPause: () => update(),
  })
  scope.cursorEnabled = false
  function update() {
    const {trigger,paused} = scope
    put(lamp,trigger.triggerTsMs != null ? '● 已触发' : trigger.mode==='off' ? '○ 关闭' : '◉ 等待边沿')
    lamp.classList.toggle('lit', trigger.triggerTsMs != null)
    put(pause,paused?'继续':'暂停')
    put($('#view-status'),(history?'历史回放':paused?'已暂停':'实时跟随')+
      (scope.layout==='overlay'?' · 各通道归一化':'')+' · 滚轮缩放 / 拖动平移')
    $('.scope-canvas .chart-empty').hidden = !!scope.data.length
    for (const id of ['pause','follow','empty','rearm']) action(id).disabled = history
    for (const el of all('.trigger-bar select,.trigger-bar input')) el.disabled = history
    for (const el of bases) el.setAttribute('aria-pressed',el.dataset.base === base)
    scope.invalidate()
  }
  function clearCursors() {
    scope.cursors = [null,null]
    scope.nextCursor = 0
    measure(null,scope.cursors)
    scope.invalidate()
  }
  function refs() { scope.setSettings($('#refs').checked ? app.settings : {}) }
  $('#refs').onchange = refs
  $('#cursors').onchange = e => {
    scope.cursorEnabled = e.target.checked
    $('#measure').hidden = !scope.cursorEnabled
    clearCursors()
  }
  function layout(next) {
    scope.setLayout(next,$('#fourth').value)
    for (const el of all('[data-layout]')) el.setAttribute('aria-pressed',el.dataset.layout===next)
    put($('#scope-legend span:last-child b'),scope.fourth==='dieTempC'?'结温 °C':'电能 mWh')
    update()
  }
  $('#fourth').onchange = () => layout(scope.layout)
  for (const el of all('[data-layout]')) el.onclick = () => layout(el.dataset.layout)
  for (const el of bases) el.onclick = () => {
    scope.setTimebase(base = el.dataset.base)
    update()
  }
  canvas.addEventListener('wheel', () => { base = null; update() }, {passive:true})
  function arm() {
    const level = $('#level').valueAsNumber
    const invalid = !Number.isFinite(level)
    scope.trigger = new EdgeTrigger({mode:invalid?'off':$('#trigger-mode').value, channel:$('#trigger-channel').value,
      slope:$('#slope').value,level:invalid?0:level})
    update()
    if (invalid) put(lamp,'请输入有效阈值')
  }
  $('.trigger-bar').oninput = arm
  function follow() {
    if (history) return
    clearCursors()
    scope.resume()
    update()
  }
  function resetLive() {
    app.buffer.clear()
    if (!history) follow()
  }
  function togglePause() {
    if (history) return
    if (scope.paused) follow()
    else scope.pause()
    if (app.page !== 'scope') app.notify(scope.paused?'示波器已暂停':'示波器继续采集')
  }
  async function load(file) {
    if (!file) return
    if (file.size > 24*1024*1024 || !/\.(csv|json)$/i.test(file.name)) throw new Error('请选择 24 MB 以内的 CSV / JSON')
    const text = await file.text()
    const points = /\.csv$/i.test(file.name) ? parseScopeCsv(text) : parseScopeJson(text).points
    if (!points.length || points.length > 60000) throw new Error('回放须包含 1–60,000 个采样点')
    const snapshot = new ScopeRingBuffer(Math.max(1000,points.length))
    snapshot.loadPoints(points)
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
    pause:togglePause, follow, rearm: () => { follow(); arm() },
    empty: () => { resetLive(); app.refresh() },
    'import-scope': () => input.click(),
    'exit-replay': () => { history=false; replay.hidden=true; scope.setTimebase(base='10s'); follow() },
    csv: () => download('scope.csv',exportScopeCsv(scope.data)),
    json: () => download('scope.json',exportScopeJson(scope.data,{layout:scope.layout,fourth:scope.fourth})),
    png: () => saveUrl('scope.png',scope.exportPngDataUrl()),
  })
  update()
  return {scope,refs,resetLive,togglePause,update,layout}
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

const bench = {status:'状态',prev:'上一页',next:'下一页',lcd:'屏幕测试',beep:'蜂鸣测试'}
function calibrate() {
  return `<section class="f-card">
      ${heading('eq','校准参数','<span class="pill" id="cal-dirty"></span>')}
      ${fields('calibration',calFields)}
      <p class="bad" id="cal-error"></p>
      <div class="card-actions">${button('undo-cal','撤销变更')+device('read-cal','读取校准')+device('apply-cal','写入校准','primary')}</div>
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
    <div class="two-columns">
      <section class="f-card">${heading('wifi','Wi-Fi 与 ESP-NOW')}
        ${row('Wi-Fi','wifi')+row('遥控器','remote')+row('信道','channel')}
        <div class="card-actions">${['off','ap','sta'].map(mode=>device('wifi-'+mode,'Wi-Fi '+mode.toUpperCase())).join('')}
          ${device('pair','打开配对窗口')+device('unpair','关闭配对窗口')}</div>
      </section>
      <section class="f-card">${heading('display','本机屏幕诊断')}
        <p class="card-note">配对、bench 命令与终端仅限 USB 或演示模式。命令回显见下方终端。</p>
        <div class="card-actions">${Object.entries(bench).map(([key,name])=>device('bench-'+key,name)).join('')}</div>
      </section>
    </div>
    <section class="f-card">${heading('terminal','串口终端',`<div class="toolbar">
      <input type="search" id="terminal-filter" placeholder="筛选收发内容" aria-label="筛选收发内容">
      <label><input id="autoscroll" type="checkbox" checked> 自动滚屏</label>
      ${button('copy-terminal','复制')+button('clear-terminal','清空')}</div>`)}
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
  }
  Object.assign(actions,{
    'read-cal':read, 'undo-cal':reset,
    'apply-cal': async link => {
      const cal = form.read()
      if (!await app.confirm('校准会影响测量与保护判断，请确认参考值及偏移量。','写入校准')) return
      if (link !== app.link) return
      await link.updateCalibration(cal)
      await read(link)
      if (link === app.link) app.notify('已写入并重新读取校准参数')
    },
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
  for (const mode of ['off','ap','sta']) actions['wifi-'+mode] = async link => {
    if (app.latest.transportSource === 'http' && !await app.confirm('修改 Wi-Fi 模式可能中断当前 HTTP 连接。','切换 Wi-Fi')) return
    if (link !== app.link) return
    await link.setWifi(mode)
    app.notify('已请求 Wi-Fi '+mode.toUpperCase())
  }
  for (const key of ['pair','unpair']) actions[key] = async link => {
    await link.setPairing(key === 'pair')
    app.notify(key === 'pair' ? '已请求开启配对窗口' : '已请求关闭配对窗口')
  }
  for (const key in bench) actions['bench-'+key] = link => link.sendBench(key)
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
      if (new TextEncoder().encode(text).length > 256) throw new Error('每条命令限单行 256 字节')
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
  return '<div class="two-columns"><section id="flasher" class="f-card"></section><section id="splash" class="f-card"></section></div>'
}

function telemetry(p) {
  if (!p) return {state:'未连接'}
  const values = {
    state:p.state, output:p.outputEnabled?'已开通':'已关断', source:p.source,
    wifi:p.wifiEnabled ? [p.wifiMode.toUpperCase(),p.ip].filter(Boolean).join(' · ') : '已关闭',
    channel:p.channel || null,
    remote:p.remoteLinked?'已连接':p.remotePaired?'已配对 · 离线':'未配对',
    fault:p.fault === 'NONE'?'无':p.fault, advice:FAULT_CODE_LABELS[p.fault] ?? '请检查设备',
    charge:format(p.chargeMah,2)+' mAh', energyMwh:format(p.energyMwh,2),
    temperature:p.hasDieTemp?'结温 '+format(p.dieTempC,2)+' °C':'无结温数据',
  }
  if (p.valid) {
    values.voltageV = format(p.voltageV)
    values.currentA = format(p.currentA)
    values.powerW = format(p.powerW)
    values.measuredV = values.voltageV+' V'
    values.measuredI = values.currentA+' A'
  }
  for (const [,,unit,,,key] of metrics.slice(0,3)) values[key] = '峰值 '+format(p[key])+' '+unit
  if (p.state === 'FAULT_LATCHED') {
    const unit = {OVER_CURRENT:' A',OVER_VOLTAGE:' V',UNDER_VOLTAGE:' V',OVER_TEMP_DIE:' °C',OVER_TEMP_EXT:' °C'}[p.fault] || ''
    values.faultPeak = format(p.faultPeak)+unit
    values.faultThreshold = format(p.faultThreshold)+unit
    values.cleared = p.conditionCleared?'是':'否'
    values.confirmed = p.transportSource === 'usb' ? '未上报' : p.localConfirmed?'是':'否'
  }
  return values
}

export function mountPages(app, ScopeController) {
  const templates = {overview, scope:scopeView, control, calibrate, flash, settings}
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

  const drawOverview = overviewRenderer(app)
  const wave = setupScope(app,ScopeController,actions)
  const protection = setupControl(app,actions,wave)
  const cal = setupCalibration(app,actions)
  const terminal = setupTerminal(app,actions)
  const appendLog = setupLogs(app,actions)
  const preferences = setupPreferences(app)
  setupAppearance(app,actions)
  mountFlashPanel($('#flasher'), {claimSerial:app.claimSerial,releaseSerial:app.releaseSerial,record:app.record})
  mountSplashPanel($('#splash'), {download,notify:app.notify})
  protection.fill()
  cal.reset()

  const devices = all('[data-device]'), command = $('#command'), empty = $('.scope-canvas .chart-empty')
  const pending = new Set()
  function buttons() {
    const online = app.online && !app.busy, serial = online && !!app.link.sendRawLine
    command.disabled = !serial
    for (const el of devices) {
      const key = el.dataset.do
      let disabled = !online || pending.has(key)
      if (key === 'enable') disabled ||= app.latest?.state !== 'OFF'
      if (key === 'clear') disabled ||= app.latest?.state !== 'FAULT_LATCHED'
      if (key === 'mute') put(el,(app.settings.buzzer_mute ?? app.latest?.buzzerMuted)?'恢复蜂鸣器':'蜂鸣器静音')
      if (key.startsWith('bench-') || ['pair','unpair','send'].includes(key)) disabled ||= !serial
      if (['zero','apply-cal','read-cal','gain-current','gain-voltage'].includes(key)) disabled ||= cal.sampling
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
  }
  function connected() {
    protection.fill()
    cal.reset()
    if (!app.latest.hasDieTemp) {
      $('#fourth').value = 'energyMwh'
      wave.layout(wave.scope.layout)
    }
  }
  function disconnected() {
    cal.cancelZero()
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
    if (!readings[page]?.length) return
    const values = telemetry(point)
    values.channel ??= point && app.settings.espnow_channel
    for (const el of readings[page]) {
      const key = el.dataset.read
      put(el,values[key])
      if (key === 'state' && el.dataset.state !== values.state) el.dataset.state = values.state
    }
    if (page === 'overview') drawOverview()
    if (page === 'calibrate') {
      cal.render()
      terminal.flush()
    }
  }
  return {scope:wave.scope,appendLog,sync,render,sample,line:terminal.line,connected,disconnected,
    resetLive:wave.resetLive,togglePause:wave.togglePause}
}
