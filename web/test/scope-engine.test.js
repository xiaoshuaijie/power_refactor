import test from 'node:test'
import assert from 'node:assert/strict'
import {ScopeRingBuffer, downsampleMinMax, measureCursorRange, EdgeTrigger, exportScopeCsv,
  parseScopeCsv, exportScopeJson, parseScopeJson, ScopeController} from '../src/scope-engine.js'

const point = (tsMs, currentA = 5, voltageV = 20) => ({
  tsMs, voltageV, currentA, powerW: voltageV * currentA, dieTempC: null, energyMwh: 0, chargeMah: 0,
})

test('wrap, inclusive windows, resize retaining newest points and atomic load', () => {
  const ring = new ScopeRingBuffer(1000)
  for (let i = 0; i < 2010; i++) ring.push(point(i))
  assert.equal(ring.length, 1000)
  assert.deepEqual(ring.getTimeRange(), {startMs: 1010, endMs: 2009})
  assert.deepEqual(ring.getWindow(1999, 2001), [point(1999), point(2000), point(2001)])
  ring.setCapacity(60000)
  ring.push(point(2010))
  ring.setCapacity(1000)
  assert.deepEqual(ring.getPoint(0), point(1011))
  assert.throws(() => ring.setCapacity(60001))
  assert.throws(() => ring.setCapacity(999))
  assert.throws(() => ring.loadPoints([point(5), point(2)]))
  assert.equal(ring.length, 1000)
  ring.clear()
  assert.equal(ring.getTimeRange(), null)
})

test('min/max preserves independent extrema in timestamp order even within one pixel', () => {
  const points = Array.from({length: 5000}, (_, i) => point(i))
  for (const [j, key] of ['voltageV', 'currentA', 'powerW', 'dieTempC', 'energyMwh'].entries()) {
    points[100 + j][key] = 1e6
    points[110 + j][key] = -1e6
  }
  const ring = new ScopeRingBuffer()
  ring.loadPoints(points)
  const small = downsampleMinMax(points, 20)
  assert.deepEqual(downsampleMinMax(ring, 20), small)
  assert.ok(small.length <= 202)
  assert.ok(small.every((p, i) => i === 0 || small[i-1].tsMs < p.tsMs))
  for (const i of [0, 100, 101, 102, 103, 104, 110, 111, 112, 113, 114, 4999]) assert.ok(small.includes(points[i]))
})

test('cursor measurements sort and interpolate boundaries and integrate in milliseconds', () => {
  const ring = new ScopeRingBuffer()
  ring.loadPoints([point(0), point(600), point(3600)])
  const out = measureCursorRange(ring, 3600, 0)
  assert.equal(out.dtSec, 3.6)
  assert.equal(out.sampleCount, 3)
  assert.ok(Math.abs(out.deltaMwh - 100) < 1e-10)
  assert.ok(Math.abs(out.deltaMah - 5) < 1e-10)
  assert.equal(out.avgV, 20)
  assert.equal(out.ppP, 0)
  ring.loadPoints([point(0, 0), point(3600, 10)])
  const mid = measureCursorRange(ring, 900, 2700)
  assert.deepEqual([mid.minI, mid.maxI, mid.avgI, mid.ppI], [2.5, 7.5, 5, 5])
  assert.deepEqual([mid.deltaMwh, mid.deltaMah], [50, 2.5])
  assert.equal(measureCursorRange(ring, 20, 20).deltaMah, 0)
  assert.equal(measureCursorRange(ring, 4000, 5000), null)
})

test('edge direction, linear crossing, normal repeat, off, single and rearm', () => {
  const trigger = new EdgeTrigger({mode: 'single', level: 2})
  assert.equal(trigger.push(point(0, 1)), null)
  assert.deepEqual(trigger.push(point(12, 5)), {triggerTsMs: 3, freeze: true})
  trigger.push(point(20, 0))
  assert.equal(trigger.push(point(30, 2)), null)
  trigger.rearm()
  trigger.push(point(30, 0))
  assert.equal(trigger.push(point(40, 2)).triggerTsMs, 40)
  const falling = new EdgeTrigger({mode: 'normal', channel: 'powerW', slope: 'falling', level: 50})
  for (const base of [50, 70]) {
    assert.equal(falling.push(point(base)), null)
    assert.deepEqual(falling.push(point(base + 10, 0)), {triggerTsMs: base + 5, freeze: false})
  }
  const off = new EdgeTrigger()
  off.push(point(0, -2))
  assert.equal(off.push(point(1, 2)), null)
})

test('CSV and versioned JSON round trip null temperature, signed readings and metadata', () => {
  const points = [point(0, -0.12345678), {...point(10.25), dieTempC: 37.1}]
  const ring = new ScopeRingBuffer()
  ring.loadPoints(points)
  const csv = exportScopeCsv(ring)
  assert.deepEqual(parseScopeCsv(csv), points)
  assert.deepEqual(parseScopeCsv('\uFEFF' + csv.replaceAll('\r\n', '\n\n')), points)
  for (const bad of ['NaN', 'Infinity', '', '12abc']) assert.throws(() => parseScopeCsv(csv.replace('-0.12345678', bad)))
  assert.throws(() => parseScopeCsv('bad header'))
  const meta = {board: 'pro', notes: '校准'}
  assert.deepEqual(parseScopeJson(exportScopeJson(ring, meta)), {version: 1, meta, points})
  assert.throws(() => parseScopeJson('{"version":1,"points":[{}]}'))
})

test('injected canvas coalesces frames, interpolates hover, freezes, pans, zooms and exports', () => {
  const handlers = {}, frames = [], readings = [], measures = []
  const view = {devicePixelRatio: 2, requestAnimationFrame(fn) { return frames.push(fn) }, cancelAnimationFrame() {}}
  const ctx = new Proxy({}, {get: () => () => {}})
  const canvas = {getContext: () => ctx, addEventListener: (k, f) => { handlers[k] = f },
    removeEventListener: k => { delete handlers[k] },
    getBoundingClientRect: () => ({left: 0, top: 0, width: 800, height: 400}),
    toDataURL: type => 'data:' + type}
  const controller = new ScopeController(canvas, {view, timebase: 'all', onHover: p => readings.push(p),
    onMeasure: m => measures.push(m), settings: {ocp_a: 5, ovp_v: 22, otp_c: 60}})
  controller.push(point(0, 0))
  controller.push(point(10000, 10))
  const event = clientX => ({clientX, clientY: 70, button: 0})
  handlers.pointermove(event(400))
  assert.equal(frames.length, 1)
  frames.shift()()
  assert.equal(canvas.width, 1600)
  assert.equal(readings[0].currentA, 5)
  for (const x of [200, 600]) {
    handlers.pointerdown(event(x))
    handlers.pointerup(event(x))
  }
  assert.equal(measures.at(-1).dtMs, 5000)
  handlers.pointerdown(event(200))
  handlers.pointermove(event(400))
  handlers.pointerup(event(400))
  assert.equal(measures.at(-1).dtMs, 2500)
  handlers.wheel({...event(400), deltaY: -500, preventDefault() {}})
  assert.equal(controller.position(event(400)).t, 5000)
  handlers.pointerdown(event(100))
  handlers.pointermove(event(150))
  handlers.pointerup(event(150))
  assert.ok(controller.position(event(400)).t < 5000)
  controller.push(point(12000))
  assert.equal(controller.data.length, 2)
  controller.resume()
  assert.equal(controller.data.length, 3)
  controller.setLayout('overlay', 'energyMwh')
  assert.equal(controller.exportPngDataUrl(), 'data:image/png')
  controller.destroy()
  assert.deepEqual(handlers, {})
})

test('manual A/B uses seconds from first retained sample and freezes a live snapshot', () => {
  const view = {requestAnimationFrame: () => 1}
  const canvas = {getContext:()=>({}), addEventListener() {}}
  let result
  const scope = new ScopeController(canvas,{view,onMeasure:m=>{result=m}})
  scope.push(point(90000,-1))
  scope.push(point(92000,-3))
  for (const args of [[0,0],[-1,1],[1,0],[0,3],[NaN,1]]) {
    assert.throws(() => scope.setMeasurement(...args))
  }
  scope.setMeasurement(.25,1.75)
  scope.push(point(94000,10))
  assert.deepEqual(scope.cursors,[90250,91750])
  assert.equal(scope.data.length,2)
  assert.equal(scope.buffer.length,3)
  assert.equal(result.dtSec,1.5)
  assert.equal(result.peakAbsP,55)
})
