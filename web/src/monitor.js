// Shared by Studio and the ESP32 dashboard (tools/gen_web_assets.py).
export const monitorChannels = {power:['功率','W'], voltage:['电压','V'], current:['电流','A']}
const channelKeys = Object.keys(monitorChannels)
const monitorTime = ms => (ms/1000).toFixed(3)+' 秒'
const displayLimit = n => Number(n.toPrecision(7))
const completed = c => c.count - Number(c.above)
const cacheKey = 'meter.monitor.v2'
const pageSize = 20

export function mergeMonitorEvents(log, response) {
  const {total,events,next = total} = response
  const first = next-events.length+1
  if (!Number.isInteger(next) || next>total || first<1 ||
      (response.next != null && first>log.total+1)) throw Error('历史记录序号不连续')
  events.forEach((event,i) => {
    if (first+i > log.total) log.rows.push([first+i,...event])
  })
  log.total = Math.max(next,log.total)
}

function eventAt(m,logs,k,n) {
  const c=m[k], log=logs[k]
  if (c.active && n===c.count) return [n,...c.active]
  const row=log.rows[n-1]
  return row?.[0]===n ? row : log.rows.find(r=>r[0]===n)
}

export function monitorCsv(m,logs,keys=channelKeys) {
  const rows=[]
  for (const k of keys) {
    const c=m[k], [name,unit]=monitorChannels[k]
    if (logs[k].rows.length!==completed(c)) throw Error('历史尚未同步完整')
    const add = ([n,start,ms,peak,points,end],state) => rows.push([
      name,n,start,end,ms,points,peak,unit,c.limit==null?'':displayLimit(c.limit),
      peak==null?'':Number((peak-c.limit).toPrecision(7)),state,c.count,c.over_samples,c.over_ms,c.peak,m.samples
    ])
    for (const r of logs[k].rows) add(r,'已结束')
    if (c.active) add([c.count,...c.active],'进行中')
    if (!c.count) add([],c.limit==null?'未设上限':'无超限')
  }
  rows.sort((a,b)=>(a[2]??Infinity)-(b[2]??Infinity))
  return ['通道,事件编号,开始(ms),结束(ms),持续(ms),超限采样点,事件峰值,单位,上限,超出量,状态,通道事件数,通道超限点数,通道累计超限(ms),通道最高值,本轮有效样本',
    ...rows.map(r=>r.join(','))].join('\r\n')
}

// Persist only measurement data, never connection settings. Rewrite the small
// header and the last affected block, not the whole history on every sample.
const blockSize = 256
const blockKey = (id,k,i) => cacheKey+'.'+id+'.'+k+'.'+i
export function saveMonitor(storage,m,logs) {
  const last = JSON.parse(storage.getItem(cacheKey)||'null')
  const sizes = {}
  for (const k of channelKeys) {
    const rows=logs[k].rows
    sizes[k]=rows.length
    const from=last?.m.session===m.session ? Math.min(last.sizes[k],rows.length) : 0
    for(let p=Math.floor(from/blockSize);p*blockSize<rows.length && from<rows.length;p++)
      storage.setItem(blockKey(m.session,k,p),JSON.stringify(rows.slice(p*blockSize,(p+1)*blockSize)))
  }
  storage.setItem(cacheKey,JSON.stringify({m,sizes}))
  if(last && last.m.session!==m.session) for(const k of channelKeys) {
    for(let i=0;i*blockSize<last.sizes[k];i++) storage.removeItem(blockKey(last.m.session,k,i))
  }
}

export function loadMonitor(storage) {
  const saved=JSON.parse(storage.getItem(cacheKey)||'null')
  if(!saved) return null
  const {m,sizes}=saved, logs={}
  for(const k of channelKeys) {
    const rows=[]
    if (!Number.isInteger(sizes[k]) || sizes[k]<0 || sizes[k]>13430 || !m[k]) return null
    for(let i=0;i*blockSize<sizes[k];i++) {
      const block=JSON.parse(storage.getItem(blockKey(m.session,k,i))||'null')
      if(!block) return null
      rows.push(...block)
    }
    rows.length=Math.min(rows.length,sizes[k])
    if(rows.length!==sizes[k] || rows.some((r,i)=>r[0]!==i+1 || !r.every(Number.isFinite))) return null
    logs[k]={rows,total:rows.length}
  }
  return {m,logs}
}

export function mountMonitor(root, submit, report, getHistory) {
  root.innerHTML = `<h2 class="card-heading">本次监测 <small class="subtle"></small></h2>
    <div class="monitor-grid">${Object.entries(monitorChannels).map(([key,[name,unit]]) =>
      `<div><label>${name}上限 (${unit})<input type="number" step="any" min="0" name="${key}" placeholder="仅记录峰值"></label>
       <span>最高${name}</span><b>—</b><output>—</output>
       <dl><dt>超限事件</dt><dd><button class="event-link" aria-label="查看${name}超限事件"></button></dd>
       <dt>超限采样点</dt><dd>—</dd><dt>累计超限</dt><dd>—</dd></dl>
      </div>`).join('')}</div>
    <p class="card-note">从超过上限到回落至上限或以下算一次事件。连续超限 100 个采样点也只算 1 次。功率、电流取绝对值，仅统计，不触发关断。</p>
    <div class="card-actions row">
      <button class="f-btn primary accent">开始计数</button>
      <button class="f-btn">停止计数</button><button class="f-btn">清空本次</button>
      <button class="f-btn">导出三通道 CSV</button>
    </div>
    <p class="history-status subtle" role="status"></p>
    <details class="event-history"><summary>超限事件明细</summary>
      <div class="toolbar row">
        <select aria-label="历史通道">${channelKeys.map(k=>`<option value="${k}">${monitorChannels[k][0]}</option>`).join('')}</select>
        <button class="f-btn">导出此通道 CSV</button>
      </div>
      <p class="card-note"></p>
      <div class="event-info"></div>
      <div class="event-scroll"><table><thead><tr><th>事件编号</th><th>距开始</th><th>持续时长</th><th>峰值</th></tr></thead><tbody></tbody></table></div>
      <div class="row event-pages"><button class="f-btn">最新</button><button class="f-btn">较新</button>
       <span></span><button class="f-btn">较早</button><button class="f-btn">最早</button></div>
    </details>`
  const [start,stop,reset,all] = root.querySelectorAll('.card-actions button')
  const details = root.querySelector('details'), select = details.querySelector('select')
  const [download,newest,newer,older,oldest] = details.querySelectorAll('button')
  const tbody = details.querySelector('tbody'), note = details.querySelector('p')
  const info = details.querySelector('.event-info'), pages = details.querySelector('.event-pages span')
  const status = root.querySelector('.history-status')
  const rows = [...root.querySelectorAll('.monitor-grid > div')].map(el => ({
    el, input:el.querySelector('input'), peak:el.querySelector('b'), state:el.querySelector('output'),
    stats:el.querySelectorAll('dd'), link:el.querySelector('button')
  }))
  let current, busy=false, synced=false, connected=false, valid=false, demo=false
  let logs={}, session, fetching=false, nextFetch=0, lastDraw='', anchor=0, selected=0
  let cacheFailed=false, lastSave=0, savedVersion=''
  const write = (el,text) => { if (el.textContent !== text) el.textContent = text }
  const pending=k=>current && logs[k] && completed(current[k])>logs[k].total
  const incomplete=k=>!current || !logs[k] || completed(current[k])!==logs[k].rows.length
  const displayChannel=()=>{ anchor=selected=0; lastDraw=''; drawHistory() }
  function cache(force=false) {
    if(!current?.capacity || demo || session==null) return
    const version=[session,current.samples,current.running,...channelKeys.map(k=>logs[k].total)].join('/')
    if(version===savedVersion || (!force && current.running && performance.now()-lastSave<500)) return
    try {
      saveMonitor(localStorage,current,logs)
      savedVersion=version
      cacheFailed=false
    } catch { cacheFailed=true }
    lastSave=performance.now()
  }
  window.addEventListener('pagehide',()=>cache(true))
  function restore() {
    try {
      const saved=loadMonitor(localStorage)
      if(!saved) return
      current=saved.m
      session=current.session
      logs=saved.logs
      select.value=channelKeys.find(k=>current[k].limit!=null)||'power'
    } catch { cacheFailed=true }
  }
  restore()

  async function syncHistory() {
    if(fetching || !connected || session==null || performance.now()<nextFetch || !channelKeys.some(pending)) return
    const batch=logs
    fetching=true
    try {
      for(const channel of channelKeys) {
        if(logs!==batch || !connected) break
        if(!pending(channel)) continue
        const log=batch[channel]
        const data=await getHistory({channel,session,since:log.total,paged:true})
        if(logs!==batch || data.session!==session) break
        mergeMonitorEvents(log,data)
        log.error=false
      }
    } catch {
      if(logs===batch) for(const k of channelKeys) if(pending(k)) logs[k].error=true
    } finally {
      fetching=false
      if(logs===batch) {
        nextFetch=performance.now()+(channelKeys.some(k=>logs[k].error)?800:channelKeys.some(pending)?0:350)
        cache(true)
        drawHistory()
        if(connected && channelKeys.some(pending)) setTimeout(syncHistory,Math.max(10,nextFetch-performance.now()+5))
      }
    }
  }

  function drawHistory() {
    const m=current
    const missing=channelKeys.some(incomplete)
    all.disabled=!m?.samples || missing
    const count=channelKeys.reduce((s,k)=>s+(logs[k]?.rows.length||0),0)
    const total=m ? channelKeys.reduce((s,k)=>s+completed(m[k]),0) : 0
    const warning=m?.storage_error?'设备存储异常，请立即导出已有记录。':
      m?.full?'事件存储已满，本轮已停止，请先导出。':m?.interrupted?'设备曾重启，本轮已中止，显示恢复的记录。':''
    const sync=!m?'':session==null?'请更新设备固件。':!connected?'离线副本，重新连接后可补齐新事件。':
      channelKeys.some(k=>logs[k]?.error)?'历史同步失败，正在重试。':
      missing?`正在同步 ${count} / ${total} 条已结束事件。`:
      m.samples?`已同步 ${count} 条已结束事件。点击事件次数可查看详情。`:''
    write(status,warning+sync+(cacheFailed?' 浏览器缓存不可用，请保持连接并导出。':''))
    if(!details.open) return
    const key=select.value, log=logs[key], c=m?.[key]
    download.disabled=!c?.count || incomplete(key)
    const signature=[key,session,log?.total,c?.count,c?.active,connected,anchor,selected].join('/')
    if(lastDraw===signature) return
    lastDraw=signature
    const n=log?.rows.length??0, active=!!c?.active, size=n+Number(active)
    const end=Math.min(anchor||size,size), begin=Math.max(0,end-pageSize)
    newest.disabled=newer.disabled=end>=size
    oldest.disabled=older.disabled=begin===0
    write(pages,size?`${begin+1}–${end} / ${size}`:'0 / 0')
    write(note,!size?'此通道暂无已同步的事件。':'点击编号查看详情。所有时间从本轮开始算起。')
    const list=log?log.rows.slice(begin,Math.min(n,end)).reverse():[]
    if(active && end>n) list.unshift([c.count,...c.active])
    const focus=selected && log ? eventAt(m,logs,key,selected) : list[0]
    const [name,unit]=monitorChannels[key]
    info.hidden=!focus
    if(focus) {
      const [id,t,ms,peak,points,finish]=focus
      const open=active && id===c.count
      const until=open?(connected?'进行中':'断开时进行中'):monitorTime(finish??t+ms)
      write(info,`${name}事件 #${id}　${monitorTime(t)} → ${until}\n持续 ${monitorTime(ms)} · ${points??'—'} 个超限点 · 上限 ${displayLimit(c.limit)} ${unit}\n峰值 ${peak.toFixed(4)} ${unit} · 超出 ${(peak-c.limit).toFixed(4)} ${unit}`)
    }
    const fragment=document.createDocumentFragment()
    for(const [id,t,ms,peak] of list) {
      const tr=document.createElement('tr')
      const btn=document.createElement('button')
      btn.className='event-link'
      btn.textContent='#'+id+(active&&id===c.count?' · 进行中':'')
      btn.setAttribute('aria-pressed',String(focus?.[0]===id))
      tr.insertCell().append(btn)
      tr.onclick=()=>{selected=id;drawHistory()}
      for(const text of [monitorTime(t),monitorTime(ms),peak.toFixed(4)+' '+unit]) tr.insertCell().textContent=text
      fragment.append(tr)
    }
    tbody.replaceChildren(fragment)
  }
  function move(delta) {
    const k=select.value, size=(logs[k]?.rows.length||0)+Number(!!current?.[k].active)
    anchor=Math.min(size,Math.max(pageSize,(anchor||size)+delta))
    if(anchor===size) anchor=0
    selected=0
    drawHistory()
    details.querySelector('.event-scroll').scrollTop=0
  }
  newest.onclick=()=>move(Infinity)
  newer.onclick=()=>move(pageSize)
  older.onclick=()=>move(-pageSize)
  oldest.onclick=()=>move(-Infinity)
  select.onchange=displayChannel
  details.ontoggle=drawHistory
  for(const {link,input} of rows) link.onclick=()=>{
    select.value=input.name
    details.open=true
    displayChannel()
    details.scrollIntoView({block:'center'})
  }
  function exportFile(keys) {
    try {
      const csv=monitorCsv(current,logs,keys)
      const a=document.createElement('a')
      a.href=URL.createObjectURL(new Blob(['\uFEFF'+csv],{type:'text/csv;charset=utf-8'}))
      a.download=`monitor-${session}-${keys.length===1?keys[0]:'all'}.csv`
      a.click()
      setTimeout(()=>URL.revokeObjectURL(a.href),5000)
    } catch(e) { report(e) }
  }
  download.onclick=()=>exportFile([select.value])
  all.onclick=()=>exportFile(channelKeys)

  function render(m, online=true, sampleValid=true, simulation=false) {
    if(!online && connected) cache(true)
    if(!online) m=current
    if(online) demo=simulation
    connected=online
    valid=sampleValid
    const changed=m?.session!==session
    const stopped=current?.running && !m?.running
    current=m
    const running=!!m?.running
    const locked=!online || busy || !m
    start.disabled=locked || running || !!m?.storage_error
    stop.disabled=locked || !running
    reset.disabled=locked || running || !m?.samples
    if(changed) {
      session=m?.session
      logs=session==null?{}:Object.fromEntries(channelKeys.map(k=>[k,{total:0,rows:[]}]))
      nextFetch=anchor=selected=0
      lastDraw=''
      if(m) select.value=channelKeys.find(k=>m[k].limit!=null)||'power'
    }
    write(root.querySelector('small'), !m ? '未连接' :
      (!online?'离线':running?'计数中':m.samples?'已停止':'待开始')+' · '+m.samples+' 个有效样本')
    for(const {el,input,peak,state,stats,link} of rows) {
      const c=m?.[input.name], unit=monitorChannels[input.name][1]
      input.disabled=busy || running || !online
      if(m && (running || !synced || (changed && m.samples))) {
        const value=c.limit==null?'':String(displayLimit(c.limit))
        if(input.value!==value) input.value=value
      }
      write(peak,m?.samples?c.peak.toFixed(4)+' '+unit:'—')
      const enabled=c?.limit!=null
      const label=!online?'离线':!enabled?'未设上限':!running?'已停止':
        !m.samples || !valid?'等待有效采样':c.above?'超限中':'正常'
      write(state,label+(enabled?' · 上限 '+displayLimit(c.limit)+' '+unit:''))
      el.classList.toggle('above',label==='超限中')
      el.classList.toggle('normal',label==='正常')
      link.disabled=!enabled
      write(link,enabled?c.count+' 次 ›':'—')
      write(stats[1],enabled && c.over_samples!=null?c.over_samples+' 点':'—')
      write(stats[2],enabled && c.over_ms!=null?monitorTime(c.over_ms):'—')
    }
    synced=!!m
    if(online) cache(changed||stopped)
    drawHistory()
    syncHistory()
  }

  async function send(action) {
    const body={action}
    if(action==='start') for(const {input} of rows) {
      if(!input.reportValidity()) return
      if(input.value!=='') body[input.name]=input.valueAsNumber
    }
    if(action!=='stop' && current?.samples && !window.confirm(action==='start'
      ?'开始新一轮会替换上次结果和历史，继续吗？':'清空本次监测和历史？累计电能保持不变。')) return
    busy=true
    render(current,connected,valid,demo)
    try { await submit(body) } catch(error) { report(error) }
    finally { busy=false; render(current,connected,valid,demo) }
  }
  start.onclick=()=>send('start')
  stop.onclick=()=>send('stop')
  reset.onclick=()=>send('reset')
  render(null,false)
  return render
}
