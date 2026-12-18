import test from 'node:test'
import assert from 'node:assert/strict'
import {DemoTransport} from '../src/demo-sim.js'
import {mergeMonitorEvents} from '../src/monitor.js'

test('a sustained excursion has one event and many over-limit samples', async () => {
  const sim = new DemoTransport({scenario:'steady_dc'})
  sim.sample(0)
  await sim.setMonitor({action:'start',voltage:4.1,current:10})
  for (let i=0;i<100;i++) sim.step()
  const m = (await sim.getStatus()).monitor
  assert.equal(m.samples,100)
  assert.equal(m.voltage.above,true)
  assert.equal(m.voltage.count,1)
  assert.equal(m.voltage.over_samples,100)
  assert.equal(m.voltage.over_ms,1980)
  assert.deepEqual(m.voltage.active,[20,1980,m.voltage.peak])
  assert.equal(m.power.count,0)
  assert.equal(m.current.over_ms,0)
  const q = {session:m.session,channel:'voltage'}
  assert.equal((await sim.getMonitorHistory(q)).total,0)
  await sim.setMonitor({action:'stop'})
  assert.equal(m.voltage.above,false)
  const data = await sim.getMonitorHistory(q)
  assert.deepEqual(data.events,[[20,1980,m.voltage.peak]])
  assert.deepEqual((await sim.getMonitorHistory({...q,since:1})).events,[])
  await sim.setMonitor({action:'start',voltage:1})
  await assert.rejects(sim.getMonitorHistory(q))
})

test('pulse duration and peaks are independent of dashboard report frequency', async () => {
  const sim = new DemoTransport({scenario:'pulse_load'})
  sim.sample(0)
  await sim.setStreamInterval(200)
  await sim.setMonitor({action:'start',current:5})
  for (let i=0;i<155;i++) sim.step()
  const {current,session} = (await sim.getStatus()).monitor
  assert.equal(current.count,2)
  assert.equal(current.over_samples,99)
  assert.equal(current.over_ms,1980)
  assert.equal(current.above,false)
  assert.deepEqual((await sim.getMonitorHistory({session,channel:'current'})).events,
    [[20,980,8],[2000,1000,8]])
})

test('history merge retains device numbering through overlap and ring overwrite', () => {
  const log = {total:0,rows:[]}
  const events = [[30,20,8],[90,40,6]]
  mergeMonitorEvents(log,{total:2,events})
  mergeMonitorEvents(log,{total:2,events})
  mergeMonitorEvents(log,{total:100,events})
  assert.deepEqual(log.rows.map(r=>r[0]),[1,2,99,100])
  assert.equal(log.total,100)
  assert.equal(log.total-log.rows.length,96)
})
