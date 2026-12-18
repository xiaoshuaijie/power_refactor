import test from 'node:test'
import assert from 'node:assert/strict'
import {DemoTransport} from '../src/demo-sim.js'
import {mergeMonitorEvents, saveMonitor, loadMonitor, monitorCsv} from '../src/monitor.js'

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
  assert.deepEqual(m.voltage.active,[20,1980,m.voltage.peak,100])
  assert.equal(m.power.count,0)
  assert.equal(m.current.over_ms,0)
  const q = {session:m.session,channel:'voltage'}
  assert.equal((await sim.getMonitorHistory(q)).total,0)
  await sim.setMonitor({action:'stop'})
  assert.equal(m.voltage.above,false)
  const data = await sim.getMonitorHistory(q)
  assert.deepEqual(data.events,[[20,1980,m.voltage.peak,100,2000]])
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
    [[20,980,8,49,1000],[2000,1000,8,50,3000]])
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

const memoryStore = () => {
  const items = new Map()
  return {
    getItem:k=>items.get(k)??null, setItem:(k,v)=>items.set(k,v), removeItem:k=>items.delete(k),
  }
}

test('incremental device pages, reload and a second session do not mix records', () => {
  const storage=memoryStore(), m={session:100, samples:30000}, logs={}
  for (const k of ['power','voltage','current']) {
    m[k]={count:10041,above:false,limit:5,peak:7,over_samples:10041,over_ms:100410}
    logs[k]={total:0,rows:[]}
    for(let i=0;i<10041;i+=40) {
      const next=Math.min(10041,i+40)
      const events=Array.from({length:next-i},(_,j)=>[(i+j)*20,10,7,1,(i+j)*20+10])
      mergeMonitorEvents(logs[k],{next,total:10041,events})
      assert.equal(logs[k].total,next)
    }
  }
  saveMonitor(storage,m,logs)
  const restored=loadMonitor(storage)
  assert.deepEqual(restored.logs,logs)
  const csv=monitorCsv(restored.m,restored.logs)
  assert.equal(csv.split('\r\n').length,30124)
  assert.ok(csv.includes('电压,10041,200800,200810,10,1,7,V,5,2,已结束'))
  assert.ok(csv.includes('功率,1,0,10,10,1,7,W'))
  assert.ok(csv.includes('电流,1,0,10,10,1,7,A'))
  for(const k in logs) logs[k]={rows:[],total:0}
  saveMonitor(storage,{...m,session:101},logs)
  assert.equal(loadMonitor(storage).logs.voltage.total,0)
  assert.throws(()=>monitorCsv(m,logs))
})

test('detect missing pages and preserve the last contiguous offset on retry', () => {
  const log={total:0,rows:[]}
  assert.throws(()=>mergeMonitorEvents(log,{total:82,next:80,events:[[10,1,4]]}))
  assert.equal(log.total,0)
  const page={total:82,next:1,events:[[10,1,4,1,11]]}
  mergeMonitorEvents(log,page)
  mergeMonitorEvents(log,page)
  assert.deepEqual(log.rows,[[1,10,1,4,1,11]])
})
