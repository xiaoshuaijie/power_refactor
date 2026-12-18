export function validateCalibration(cal) {
  const errors = []
  for (const key of ['shunt_gain', 'voltage_gain']) {
    const value = cal?.[key]
    if (!Number.isFinite(value) || Math.fround(value) <= Math.fround(0.1) || Math.fround(value) >= 10) {
      errors.push(key + ' 必须大于 0.1 且小于 10')
    }
  }
  for (const [key, limit] of [['current_offset_a', 50], ['voltage_offset_v', 20]]) {
    const value = cal?.[key]
    if (!Number.isFinite(value) || Math.abs(value) > limit) errors.push(key + ' 绝对值不能超过 ' + limit)
  }
  return {valid: errors.length === 0, errors}
}

export function verifyCalibration(expected, actual) {
  const {valid} = validateCalibration(actual)
  if (!valid || Object.keys(expected).some(key => Math.fround(actual[key]) !== Math.fround(expected[key]))) {
    throw new Error('回读值与预期不一致')
  }
}

// Welford's algorithm, population standard deviation of the measured window.
function statistics(samples, key) {
  let mean = 0, m2 = 0, count = 0
  for (const sample of samples) {
    const x = sample[key]
    if (!Number.isFinite(x) || sample.valid === false) throw new Error('无效校准样本')
    const diff = x - mean
    mean += diff / ++count
    m2 += diff * (x - mean)
  }
  return {mean, stdDev: Math.sqrt(m2 / count)}
}

export function computeZeroOffsets(samples, currentCal) {
  if (!samples.length || !validateCalibration(currentCal).valid) throw new Error('需要采样数据和有效校准参数')
  const current = statistics(samples, 'currentA')
  const voltage = statistics(samples, 'voltageV')
  return {
    ...currentCal,
    current_offset_a: currentCal.current_offset_a - current.mean,
    voltage_offset_v: currentCal.voltage_offset_v - voltage.mean,
    stats: {count: samples.length, current, voltage},
  }
}

export function computeGainFromReference({measured, reference, currentGain, offset = 0}) {
  if (![measured, reference, currentGain, offset].every(Number.isFinite) || currentGain <= 0) {
    throw new RangeError('无效的校准输入')
  }
  const raw = (measured - offset) / currentGain
  if (Math.abs(raw) < 1e-12 || Math.abs(reference) < 1e-12) {
    throw new RangeError('原始值或参考值接近零，请先校准零点')
  }
  const nextGain = (reference - offset) / raw
  const errorPct = (measured - reference) / reference * 100
  const expectedErrorPct = (raw * nextGain + offset - reference) / reference * 100
  if (![raw, nextGain, errorPct, expectedErrorPct].every(Number.isFinite)) throw new RangeError('校准数值溢出')
  return {raw, nextGain, errorPct, expectedErrorPct}
}
