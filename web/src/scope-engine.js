const fields = ['tsMs', 'voltageV', 'currentA', 'powerW', 'dieTempC', 'energyMwh', 'chargeMah']
const channels = fields.slice(1, 6)
const header = 'ts_ms,voltage_v,current_a,power_w,die_temp_c,energy_mwh,charge_mah'
const clamp = (x, lo, hi) => Math.min(hi, Math.max(lo, x))

function validatePoint(point, last = -Infinity) {
  for (const key of fields) {
    if (point[key] == null && ['dieTempC', 'energyMwh', 'chargeMah'].includes(key)) continue
    if (!Number.isFinite(point[key])) throw new TypeError('无效波形字段 ' + key)
  }
  if (point.tsMs < last) throw new RangeError('波形时间戳倒序')
}

export class ScopeRingBuffer {
  constructor(capacity = 30000) {
    this.setCapacity(capacity)
  }

  setCapacity(n) {
    if (!Number.isInteger(n) || n < 1000 || n > 60000) throw new RangeError('容量范围 1000–60000')
    const keep = this.length ? this.slice(Math.max(0, this.length - n), this.length) : []
    this.capacity = n
    this.columns = Object.fromEntries(fields.map(k => [k, new Float64Array(n)]))
    this.clear()
    for (const point of keep) this.push(point)
  }

  clear() { this.start = 0; this.length = 0 }
  value(i, key) { return this.columns[key][(this.start + i) % this.capacity] }
  push(point) {
    validatePoint(point, this.length ? this.value(this.length - 1, 'tsMs') : -Infinity)
    const index = (this.start + this.length) % this.capacity
    for (const key of fields) this.columns[key][index] = point[key] ?? (key === 'dieTempC' ? NaN : 0)
    if (this.length < this.capacity) this.length++
    else this.start = (this.start + 1) % this.capacity
  }

  getPoint(i) {
    if (!Number.isInteger(i) || i < 0 || i >= this.length) return null
    const index = (this.start + i) % this.capacity
    const c = this.columns
    return {
      tsMs: c.tsMs[index], voltageV: c.voltageV[index], currentA: c.currentA[index],
      powerW: c.powerW[index], dieTempC: Number.isNaN(c.dieTempC[index]) ? null : c.dieTempC[index],
      energyMwh: c.energyMwh[index], chargeMah: c.chargeMah[index],
    }
  }

  getTimeRange() {
    return this.length ? {startMs: this.value(0, 'tsMs'), endMs: this.value(this.length - 1, 'tsMs')} : null
  }

  bound(t, after = false) {
    let lo = 0, hi = this.length
    while (lo < hi) {
      const mid = (lo + hi) >>> 1
      const time = this.value(mid, 'tsMs')
      if (time < t || (after && time === t)) lo = mid + 1
      else hi = mid
    }
    return lo
  }

  slice(from, to) {
    const points = []
    for (let i = from; i < to; i++) points.push(this.getPoint(i))
    return points
  }
  getWindow(startMs = -Infinity, endMs = Infinity) {
    return this.slice(this.bound(startMs), this.bound(endMs, true))
  }

  loadPoints(points) {
    checkSeries(points)
    this.clear()
    for (const point of points.slice(-this.capacity)) this.push(point)
  }

  interpolate(t) {
    const index = this.bound(t)
    const right = this.getPoint(index)
    if (right?.tsMs === t) return right
    if (!index || !right) return null
    const left = this.getPoint(index - 1)
    const ratio = (t - left.tsMs) / (right.tsMs - left.tsMs)
    const out = {tsMs: t}
    for (const k of fields.slice(1)) {
      out[k] = left[k] == null || right[k] == null ? null : left[k] + ratio * (right[k] - left[k])
    }
    return out
  }
}

// Scan columns in-place when drawing a ring. Allocate objects only for retained extrema.
export function downsampleMinMax(points, pixelWidth, startMs, endMs) {
  const ring = points instanceof ScopeRingBuffer
  const from = ring && startMs != null ? points.bound(startMs) : 0
  const to = ring && endMs != null ? points.bound(endMs, true) : points.length
  const width = Math.max(1, Math.floor(pixelWidth))
  if (to - from <= width * 2) return points.slice(from, to)
  const columns = ring ? channels.map(key => points.columns[key]) : null
  const time = i => ring ? points.value(i, 'tsMs') : points[i].tsMs
  const first = startMs ?? time(from)
  const span = (endMs ?? time(to - 1)) - first || 1
  const result = []
  const count = channels.length
  const low = new Float64Array(count), high = new Float64Array(count)
  const indices = new Int32Array(2 * count)
  let bucket = -1, last = -1
  function emit(i) {
    if (i > last) result.push(ring ? points.getPoint(i) : points[i])
    last = Math.max(i, last)
  }
  function flush() {
    for (const index of indices.sort()) emit(index)
  }
  emit(from)
  for (let i = from; i < to; i++) {
    const x = Math.min(width - 1, Math.floor((time(i) - first) * width / span))
    if (x !== bucket) {
      if (bucket >= 0) flush()
      bucket = x
      low.fill(Infinity)
      high.fill(-Infinity)
      indices.fill(-1)
    }
    const physical = ring ? (points.start + i) % points.capacity : i
    for (let j = 0; j < count; j++) {
      const v = ring ? columns[j][physical] : points[i][channels[j]]
      if (!Number.isFinite(v)) continue
      if (v < low[j]) { low[j] = v; indices[j] = i }
      if (v > high[j]) { high[j] = v; indices[j + count] = i }
    }
  }
  flush()
  emit(to - 1)
  return result
}

export function measureCursorRange(buffer, tA, tB) {
  const range = buffer.getTimeRange()
  if (!range || ![tA, tB].every(Number.isFinite)) return null
  const tStart = Math.max(range.startMs, Math.min(tA, tB))
  const tEnd = Math.min(range.endMs, Math.max(tA, tB))
  if (tStart > tEnd) return null
  const points = buffer.getWindow(tStart, tEnd)
  const sampleCount = points.length
  if (points[0]?.tsMs !== tStart) points.unshift(buffer.interpolate(tStart))
  if (points.at(-1).tsMs !== tEnd) points.push(buffer.interpolate(tEnd))
  const dtMs = tEnd - tStart
  const result = {tStart, tEnd, dtMs, dtSec: dtMs / 1000, sampleCount, deltaMwh: 0, deltaMah: 0}
  for (const [letter, key] of [['V', 'voltageV'], ['I', 'currentA'], ['P', 'powerW']]) {
    let min = Infinity, max = -Infinity, sum = 0
    for (const pt of points) {
      min = Math.min(min, pt[key])
      max = Math.max(max, pt[key])
      sum += pt[key]
    }
    result['avg' + letter] = sum / points.length
    result['min' + letter] = min
    result['max' + letter] = max
    result['pp' + letter] = max - min
  }
  result.peakAbsP = Math.max(Math.abs(result.minP), Math.abs(result.maxP))
  for (let j = 1; j < points.length; j++) {
    const a = points[j - 1], b = points[j]
    const scale = (b.tsMs - a.tsMs) / 7200
    result.deltaMwh += (a.voltageV * a.currentA + b.voltageV * b.currentA) * scale
    result.deltaMah += (a.currentA + b.currentA) * scale
  }
  return result
}

export class EdgeTrigger {
  constructor({channel = 'currentA', slope = 'rising', level = 0, mode = 'off'} = {}) {
    if (!channels.slice(0, 3).includes(channel) || !['rising', 'falling'].includes(slope) ||
        !['off', 'normal', 'single'].includes(mode) || !Number.isFinite(level)) throw new Error('无效触发配置')
    Object.assign(this, {channel, slope, level, mode})
    this.rearm()
  }
  rearm() { this.previous = null; this.triggerTsMs = null; this.latched = false }
  push(point) {
    const a = this.previous, b = point, k = this.channel
    this.previous = b
    if (this.mode === 'off' || this.latched || !a || a.valid === false || b.valid === false) return null
    const crossing = this.slope === 'rising' ? a[k] < this.level && b[k] >= this.level
                                            : a[k] > this.level && b[k] <= this.level
    if (!crossing) return null
    this.triggerTsMs = a.tsMs + (b.tsMs - a.tsMs) * (this.level - a[k]) / (b[k] - a[k])
    this.latched = this.mode === 'single'
    return {triggerTsMs: this.triggerTsMs, freeze: this.latched}
  }
}

export function exportScopeCsv(buffer) {
  return [header, ...buffer.getWindow().map(p => fields.map(k => p[k]).join(','))].join('\r\n')
}

function checkSeries(points) {
  if (!Array.isArray(points)) throw new Error('缺少波形数据')
  let last
  for (const point of points) {
    validatePoint(point, last)
    last = point.tsMs
  }
  return points
}

export function parseScopeCsv(text) {
  const lines = text.trim().split(/\r?\n/).filter(line => line.trim())
  if (lines.shift()?.trim() !== header) throw new Error('CSV 表头不匹配')
  return checkSeries(lines.map((line, index) => {
    const cells = line.split(',').map(cell => cell.trim())
    if (cells.length !== fields.length) throw new Error('CSV 列数错误，行 ' + (index + 2))
    const point = {}
    fields.forEach((key, i) => {
      if (key === 'dieTempC' && !cells[i]) point[key] = null
      else point[key] = cells[i] ? Number(cells[i]) : NaN
    })
    return point
  }))
}

export function exportScopeJson(buffer, meta = {}) {
  return JSON.stringify({version: 1, meta, points: buffer.getWindow()})
}
export function parseScopeJson(text) {
  const session = JSON.parse(text)
  if (session.version !== 1) throw new Error('波形会话版本不支持')
  checkSeries(session.points)
  return session
}

// Canvas adapter. No browser globals are read until a canvas is supplied.
const bases = {'5s': 5000, '10s': 10000, '30s': 30000, '60s': 60000, '5m': 300000, all: null}
const units = ['V', 'A', 'W', '°C', 'mWh']

export class ScopeController {
  constructor(canvas, {buffer = new ScopeRingBuffer(), trigger = new EdgeTrigger(),
    layout = 'split', fourth = 'dieTempC', timebase = '10s', settings = {},
    onHover, onMeasure, onTrigger, onPause, view = canvas.ownerDocument?.defaultView ?? globalThis} = {}) {
    Object.assign(this, {canvas, buffer, trigger, layout, fourth, settings, view, onHover, onMeasure, onTrigger, onPause})
    this.ctx = canvas.getContext('2d')
    this.cursors = [null, null]
    this.cursorEnabled = true
    this.nextCursor = 0
    this.events = {
      wheel: e => this.zoom(e),
      pointerdown: e => this.down(e),
      pointermove: e => this.move(e),
      pointerup: e => this.up(e),
      pointercancel: () => { this.drag = null },
      pointerleave: () => { this.hover = null; this.onHover?.(null); this.invalidate() },
    }
    for (const [name, fn] of Object.entries(this.events)) canvas.addEventListener(name, fn, {passive: false})
    if (view.ResizeObserver) {
      this.resize = new view.ResizeObserver(() => this.invalidate())
      this.resize.observe(canvas)
    }
    if (view.MutationObserver && canvas.ownerDocument) {
      this.theme = new view.MutationObserver(() => this.invalidate())
      this.theme.observe(canvas.ownerDocument.documentElement, {attributes: true, attributeFilter: ['data-theme', 'style', 'class']})
    }
    this.setTimebase(timebase)
  }

  get data() { return this.snapshot ?? this.buffer }
  get paused() { return !!this.snapshot }
  pause() {
    if (this.paused) return
    this.snapshot = new ScopeRingBuffer(this.buffer.capacity)
    this.snapshot.loadPoints(this.buffer.getWindow())
    this.onPause?.(true)
    this.invalidate()
  }
  resume() {
    this.snapshot = this.end = null
    this.trigger.rearm()
    this.onPause?.(false)
    this.invalidate()
  }
  push(point) {
    if (point.valid === false) return
    this.buffer.push(point)
    if (this.paused) return
    const hit = this.trigger.push(point)
    if (hit?.freeze) this.pause()
    if (hit) this.onTrigger?.(hit)
    this.invalidate()
  }
  setTimebase(base) {
    if (!Object.hasOwn(bases, base)) throw new RangeError('无效时基')
    this.span = bases[base]
    this.end = null
    this.invalidate()
  }
  setLayout(layout, fourth = this.fourth) {
    if (!['split', 'overlay'].includes(layout) || !['dieTempC', 'energyMwh'].includes(fourth)) {
      throw new RangeError('无效示波器布局')
    }
    Object.assign(this, {layout, fourth})
    this.invalidate()
  }
  setSettings(settings) { this.settings = settings; this.invalidate() }

  window() {
    const range = this.data.getTimeRange() ?? {startMs: 0, endMs: 1}
    const span = this.span ?? Math.max(1, range.endMs - range.startMs)
    const end = clamp(this.end ?? range.endMs, Math.min(range.endMs, range.startMs + span), range.endMs)
    return {start: end - span, end, span}
  }
  position(e) {
    const rect = this.canvas.getBoundingClientRect()
    const ratio = clamp((e.clientX - rect.left) / rect.width, 0, 1)
    const {start, span} = this.window()
    return {x: ratio * rect.width, y: e.clientY - rect.top, ratio, t: start + span * ratio, width: rect.width}
  }
  zoom(e) {
    e.preventDefault()
    const {ratio, t} = this.position(e)
    const {span} = this.window()
    this.pause()
    this.span = clamp(span * Math.exp(e.deltaY * 0.001), 1, Math.max(300000, span, this.data.getTimeRange()?.endMs || 0))
    this.end = t + this.span * (1 - ratio)
    this.invalidate()
  }
  down(e) {
    if (e.button !== 0) return
    const {x, t, width} = this.position(e)
    const {span, end} = this.window()
    const cursor = this.cursorEnabled
      ? this.cursors.findIndex(value => value != null && Math.abs(value - t) * width / span <= 7) : -1
    this.drag = {x, end, cursor, moved: false}
    this.canvas.setPointerCapture?.(e.pointerId)
  }
  move(e) {
    const pos = this.position(e)
    const d = this.drag
    if (d) {
      const dx = pos.x - d.x
      if (Math.abs(dx) > 2) d.moved = true
      if (d.cursor >= 0) this.place(d.cursor, pos.t)
      else if (d.moved) {
        this.pause()
        this.end = d.end - dx * this.window().span / pos.width
      }
    }
    this.hover = this.position(e)
    this.invalidate()
  }
  up(e) {
    const d = this.drag
    this.drag = null
    if (!d) return
    if (d.cursor >= 0) this.place(d.cursor, this.position(e).t)
    else if (!d.moved && this.cursorEnabled) {
      this.place(this.nextCursor, this.position(e).t)
      this.nextCursor ^= 1
    }
  }
  get timeOrigin() { return this.data.getTimeRange()?.startMs ?? 0 }
  setMeasurement(aSec, bSec) {
    const range = this.data.getTimeRange()
    if (!range || ![aSec,bSec].every(Number.isFinite) || aSec < 0 || bSec <= aSec ||
        bSec * 1000 > range.endMs - range.startMs + 0.0005) {
      throw new RangeError('请输入 0 ≤ A < B，且 B 不超过缓存时长')
    }
    this.pause()
    const a = range.startMs + aSec*1000
    const b = Math.min(range.endMs, range.startMs + bSec*1000)
    if (b <= a) throw new RangeError('区间过短，请增大 B')
    this.span = b - a
    this.end = b
    this.cursors = [a,b]
    this.onMeasure?.(measureCursorRange(this.data,a,b), [...this.cursors])
    this.invalidate()
  }
  place(index, t) {
    const range = this.data.getTimeRange()
    if (!range) return
    this.cursors[index] = clamp(t,range.startMs,range.endMs)
    this.onMeasure?.(measureCursorRange(this.data, ...this.cursors), [...this.cursors])
    this.invalidate()
  }

  invalidate() {
    if (this.frame != null || this.destroyed) return
    this.frame = this.view.requestAnimationFrame(() => {
      this.frame = null
      this.render()
    })
  }
  destroy() {
    this.destroyed = true
    if (this.frame != null) this.view.cancelAnimationFrame(this.frame)
    this.resize?.disconnect()
    this.theme?.disconnect()
    for (const [name, fn] of Object.entries(this.events)) this.canvas.removeEventListener(name, fn)
  }

  render(scale = this.view.devicePixelRatio || 1) {
    const {canvas, ctx, settings} = this
    const {width, height} = canvas.getBoundingClientRect()
    if (!width || !height) return
    const w = Math.round(width * scale), h = Math.round(height * scale)
    if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h }
    ctx.setTransform(scale, 0, 0, scale, 0, 0)
    const css = this.view.getComputedStyle?.(canvas)
    const color = (key, fallback) => css?.getPropertyValue('--' + key).trim() || fallback
    const accent = color('accent', '#b9adff'), text = color('text-1', '#ededfe')
    const colors = [color('sky', '#93caff'), color('emerald', '#82e3be'), color('amber', '#f5c979'), color('coral', '#ff9e8e')]
    ctx.fillStyle = color('bg-page', '#201e30')
    ctx.fillRect(0, 0, width, height)
    ctx.font = '11px monospace'
    const line = (x1, y1, x2, y2, stroke, dash = []) => {
      ctx.setLineDash(dash)
      ctx.strokeStyle = stroke
      ctx.beginPath()
      ctx.moveTo(x1, y1)
      ctx.lineTo(x2, y2)
      ctx.stroke()
    }
    const {start, end, span} = this.window()
    const x = t => (t - start) * width / span
    const plotH = height - 20
    const overlay = this.layout === 'overlay'
    const lane = overlay ? plotH : plotH / 4
    const samples = downsampleMinMax(this.data, width, start, end)
    // Use the same interpolated boundaries as A/B measurements on sparse traces.
    if (this.cursorEnabled && this.paused) {
      const left = this.data.interpolate(start), right = this.data.interpolate(end)
      if (left && samples[0]?.tsMs !== start) samples.unshift(left)
      if (right && samples.at(-1)?.tsMs !== end) samples.push(right)
    }
    const grid = color('line', '#ffffff28')
    ctx.fillStyle = text
    const ticks = Math.max(2, Math.floor(width / 110))
    for (let j = 0; j < ticks; j++) {
      const px = j * width / ticks
      line(px, 0, px, plotH, grid)
      ctx.fillText(((start - this.timeOrigin + span * j / ticks) / 1000).toFixed(span < 1000 ? 4 : 2) + 's', px + 3, height - 5)
    }
    for (let j = 0; j <= 8; j++) line(0, j * plotH / 8, width, j * plotH / 8, grid)

    const refs = {
      voltageV: [['OVP', settings.ovp_v], ['UVP', settings.uvp_enabled ? settings.uvp_v : null]],
      currentA: [['OCP', settings.ocp_a], ['−OCP', -settings.ocp_a]],
      dieTempC: [['OTP', settings.otp_c]],
    }
    const keys = [...channels.slice(0, 3), this.fourth]
    keys.forEach((key, index) => {
      const top = overlay ? 0 : lane * index
      let min = Infinity, max = -Infinity
      for (const sample of samples) {
        if (sample[key] == null) continue
        min = Math.min(min, sample[key])
        max = Math.max(max, sample[key])
      }
      if (!Number.isFinite(min)) return
      const pad = Math.max(0.001, (max - min) * 0.12, Math.abs(max) * 0.001)
      const y = v => top + 16 + (max + pad - v) * (lane - 20) / (max - min + 2 * pad)
      ctx.strokeStyle = ctx.fillStyle = colors[index]
      ctx.setLineDash([])
      ctx.beginPath()
      let gap = true
      for (const sample of samples) {
        if (sample[key] == null) { gap = true; continue }
        const px = x(sample.tsMs), py = y(sample[key])
        if (gap) ctx.moveTo(px, py)
        else ctx.lineTo(px, py)
        gap = false
      }
      ctx.stroke()
      const unit = units[channels.indexOf(key)]
      ctx.fillText(unit + ' ' + min.toPrecision(4) + '…' + max.toPrecision(4),
        5 + (overlay ? index * width / 4 : 0), top + 12)
      for (const [label, value] of refs[key] ?? []) {
        if (!Number.isFinite(value)) continue
        const py = clamp(y(value), top + 17, top + lane - 2)
        line(0, py, width, py, colors[index], [5, 5])
        const arrow = y(value) < py ? '↑' : y(value) > py ? '↓' : ''
        ctx.fillText(arrow + label + ' ' + value + unit, width - 100, py > top + 30 ? py - 3 : py + 11)
      }
    })

    const marker = (t, label, stroke) => {
      if (t == null || t < start || t > end) return
      line(x(t), 0, x(t), plotH, stroke, [4, 2])
      ctx.fillStyle = stroke
      ctx.fillText(label, Math.min(x(t) + 3, width - 10), plotH - 4)
    }
    marker(this.trigger.triggerTsMs, 'T', colors[3])
    if (this.cursorEnabled) this.cursors.forEach((t, i) => marker(t, i ? 'B' : 'A', accent))
    if (this.hover) {
      const {ratio, y} = this.hover
      const t = start + ratio * span
      line(x(t), 0, x(t), plotH, text, [2, 3])
      line(0, y, width, y, text, [2, 3])
      this.onHover?.(this.data.interpolate(t))
    }
  }

  exportPngDataUrl() {
    this.render(Math.max(2, this.view.devicePixelRatio || 1))
    const url = this.canvas.toDataURL('image/png')
    this.invalidate()
    return url
  }
}
