import test from 'node:test'
import assert from 'node:assert/strict'
import {validateProfile} from '../src/pages.js'
import {splashHeader} from '../src/splash-panel.js'

const profile = {
  ovp_v: 60, uvp_v: 0, uvp_enabled: false, ocp_a: 40, otp_c: 85,
  remote_lease_ms: 1500, buzzer_mute: false, allow_remote_enable: true,
  allow_remote_fault_clear: false, espnow_channel: 1,
}

test('protection profiles preserve all ten fields and accept inclusive limits', () => {
  for (const fields of [
    {remote_lease_ms: 200, espnow_channel: 1},
    {ovp_v: 100, uvp_v: 99, ocp_a: 500, otp_c: 150, remote_lease_ms: 60000, espnow_channel: 14},
  ]) {
    const input = Object.freeze({...profile,...fields})
    assert.deepEqual(validateProfile(input),input)
  }
})

test('profile import rejects partial, extended, mistyped or unsafe settings', () => {
  const partial = {...profile}
  delete partial.uvp_enabled
  for (const bad of [null, [], partial, {...partial, wifi_mode:'ap'}, {...profile, wifi_mode:'sta'}]) {
    assert.throws(() => validateProfile(bad))
  }
  for (const patch of [
    {ovp_v:0}, {ovp_v:101}, {uvp_v:60}, {uvp_v:-1}, {ocp_a:Infinity}, {ocp_a:501},
    {otp_c:151}, {remote_lease_ms:199}, {remote_lease_ms:200.5}, {espnow_channel:15},
    {espnow_channel:1.5}, {buzzer_mute:0}, {allow_remote_enable:'false'}, {uvp_enabled:null},
  ]) assert.throws(() => validateProfile({...profile,...patch}))
})

test('boot logo header retains row-major RGB565 pixels and duration', () => {
  const pixels = new Uint16Array(240*135)
  pixels[0] = 0x1234
  pixels[240] = 0xabcd
  pixels[pixels.length-1] = 0x00ff
  const header = splashHeader(pixels,1500)
  assert.match(header,/DURATION_MS = 1500;/)
  const data = header.split('LOGO[240 * 135] = {')[1].split('};')[0]
  assert.deepEqual(Uint16Array.from(data.match(/0x[0-9a-f]{4}/g),Number),pixels)
  assert.match(header,/RenderRow\(/)
})

test('boot logo rejects truncated or oversized images and invalid timings', () => {
  for (const size of [32399,32401]) assert.throws(() => splashHeader(new Uint16Array(size)),RangeError)
  const pixels = new Uint16Array(32400)
  for (const ms of [499,5000.1,5001,NaN]) assert.throws(() => splashHeader(pixels,ms),RangeError)
})
