import test from 'node:test'
import assert from 'node:assert/strict'
import {verifyCalibration, validateCalibration, computeZeroOffsets, computeGainFromReference} from '../src/calibration.js'

const cal = {shunt_gain: 2, voltage_gain: 0.5, current_offset_a: 1, voltage_offset_v: -2}
test('gains have open boundaries, offsets closed boundaries and all fields must be finite', () => {
  for (const k of Object.keys(cal)) {
    const gain = k.endsWith('gain')
    const limit = k === 'current_offset_a' ? 50 : 20
    for (const value of [NaN, Infinity, null, '1', undefined, ...(gain ? [0.1, 10] : [-limit-1, limit+1])]) {
      const result = validateCalibration({...cal, [k]: value})
      assert.equal(result.valid, false)
      assert.ok(result.errors.length)
    }
    for (const value of gain ? [0.1001, 9.9999] : [-limit, limit]) {
      assert.equal(validateCalibration({...cal, [k]: value}).valid, true)
    }
  }
})
test('subtract measured mean after gain, report population statistics', () => {
  const out = computeZeroOffsets([{currentA: 2, voltageV: -1}, {currentA: 4, voltageV: 3}], cal)
  assert.equal(out.current_offset_a, -2)
  assert.equal(out.voltage_offset_v, -3)
  assert.deepEqual(out.stats, {count: 2, current: {mean: 3, stdDev: 1}, voltage: {mean: 1, stdDev: 2}})
  assert.throws(() => computeZeroOffsets([], cal))
  assert.throws(() => computeZeroOffsets([{currentA: null, voltageV: 0}], cal))
})
test('reference inversion with non-zero offset, percent errors and zero guards', () => {
  const input = {measured: 9, reference: 10, currentGain: 2, offset: 1}
  assert.deepEqual(computeGainFromReference(input), {raw: 4, nextGain: 2.25, errorPct: -10, expectedErrorPct: 0})
  for (const patch of [{reference: 0}, {measured: 1}, {currentGain: 0}, {offset: NaN}]) {
    assert.throws(() => computeGainFromReference({...input, ...patch}))
  }
})

test('calibration readback must match the stored float32 values for every field', () => {
  const expected = {...cal, current_offset_a: 0.002283}
  verifyCalibration(expected, {...cal, current_offset_a: 0.00228299992})
  assert.throws(() => verifyCalibration(expected, {...cal,current_offset_a:0.002284}))
  assert.throws(() => verifyCalibration(expected, {}))
})
