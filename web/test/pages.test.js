import test from 'node:test'
import assert from 'node:assert/strict'
import {boardShuntInfo, buildWifiCredentialPatch, formatDurationHms, gpio10Readings, validateProfile} from '../src/pages.js'
import {splashHeader} from '../src/splash-panel.js'

test('IO10 compares the commanded state with the independent pad reading', () => {
  for (const gpio10Command of [true,false]) {
    for (const gpio10Level of [true,false]) {
      const d = gpio10Readings({gpio10Command,gpio10Level})
      assert.equal(d.gpio10Command,gpio10Command ? '开通 ON' : '关断 OFF')
      assert.equal(d.gpio10Level,gpio10Level ? '高电平 HIGH' : '低电平 LOW')
      assert.equal(d.gpio10Check,gpio10Command === gpio10Level ? '一致' : '不一致')
      assert.equal(d.mismatch,gpio10Command !== gpio10Level)
    }
  }
  assert.equal(gpio10Readings({}).gpio10Check,'固件未提供')
  assert.equal(gpio10Readings({gpio10Command:true,gpio10Level:null}).gpio10Level,'不可用')
  assert.equal(gpio10Readings({gpio10Command:true},true).gpio10Level,'演示无回读')
})

test('duration floors partial seconds, carries minutes and retains hours beyond a day', () => {
  for (const ms of [0,999,-1000,NaN,Infinity,undefined]) assert.equal(formatDurationHms(ms),'00:00:00')
  for (const [ms,hms] of [[1000,'00:00:01'],[59999,'00:00:59'],[60000,'00:01:00'],
    [3599999,'00:59:59'],[3661000,'01:01:01'],[360000000,'100:00:00']]) {
    assert.equal(formatDurationHms(ms),hms)
  }
})

test('board shunts match the sensor and divide nominal resistance by gain', () => {
  assert.deepEqual(boardShuntInfo('normal',1.25),
    {label:'Normal',sensorName:'INA226',nominalMohm:2,equivalentMohm:1.6})
  assert.deepEqual(boardShuntInfo('pro',0.8),
    {label:'Pro',sensorName:'INA228',nominalMohm:0.5,equivalentMohm:0.625})
  assert.equal(boardShuntInfo('Pro').equivalentMohm,0.5)
  for (const gain of [0,-1,NaN,Infinity,null]) assert.equal(boardShuntInfo('normal',gain).equivalentMohm,null)
  assert.deepEqual(boardShuntInfo('unknown',1),
    {label:'unknown',sensorName:null,nominalMohm:null,equivalentMohm:null})
  assert.equal(boardShuntInfo('custom',2).label,'custom')
})

const baseline = Object.freeze({ap_ssid:'Meter',sta_ssid:'Lab',has_ap_pass:true,has_sta_pass:true})
const credentials = Object.freeze({apSsid:'Meter',staSsid:'Lab',apPass:'',staPass:'',baseline})
test('Wi-Fi patches omit unchanged names and untouched write-only passwords', () => {
  assert.deepEqual(buildWifiCredentialPatch(credentials),{})
  assert.deepEqual(buildWifiCredentialPatch({baseline}),{})
  assert.deepEqual(buildWifiCredentialPatch({...credentials,apSsid:' Meter ',staSsid:''}),
    {ap_ssid:' Meter ',sta_ssid:''})
  assert.deepEqual(buildWifiCredentialPatch({...credentials,staSsid:'Router',apPass:' secret '}),
    {sta_ssid:'Router',ap_pass:' secret '})
  assert.deepEqual(buildWifiCredentialPatch({apSsid:'AP',staSsid:'',baseline:{}}),{ap_ssid:'AP'})
})

test('Wi-Fi password clears are explicit, independent and override disabled password inputs', () => {
  assert.deepEqual(buildWifiCredentialPatch({...credentials,clearApPass:true}),{ap_pass:''})
  assert.deepEqual(buildWifiCredentialPatch({...credentials,clearStaPass:true}),{sta_pass:''})
  assert.deepEqual(buildWifiCredentialPatch({...credentials,apPass:'old text',clearApPass:true,staPass:'12345678'}),
    {ap_pass:'',sta_pass:'12345678'})
})

test('Wi-Fi editor delegates UTF-8 byte limits and field validation to the protocol', () => {
  const name = '测'.repeat(10)+'AB', password = '密码'.repeat(10)+'1234'
  assert.deepEqual(buildWifiCredentialPatch({apSsid:name,staPass:password}),{ap_ssid:name,sta_pass:password})
  for (const change of [{apSsid:''},{apSsid:name+'x'},{staSsid:name+'x'},{apPass:'1234567'},
    {staPass:'密码'},{apPass:password+'x'},{staPass:12345678},{apSsid:null}]) {
    assert.throws(() => buildWifiCredentialPatch({...credentials,...change}),/无效设置/)
  }
})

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
  const xrobot = splashHeader(pixels, 1200, true)
  assert.match(xrobot, /14u \+ ms \* 400u \/ DURATION_MS/)
  assert.match(xrobot, /0x1082 : 0xc638/)
})

test('boot logo rejects truncated or oversized images and invalid timings', () => {
  for (const size of [32399,32401]) assert.throws(() => splashHeader(new Uint16Array(size)),RangeError)
  const pixels = new Uint16Array(32400)
  for (const ms of [499,5000.1,5001,NaN]) assert.throws(() => splashHeader(pixels,ms),RangeError)
})
