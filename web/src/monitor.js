// Shared by Studio and the ESP32 dashboard (tools/gen_web_assets.py).
export const monitorChannels = {power:['功率','W'], voltage:['电压','V'], current:['电流','A']}
const channelKeys = Object.keys(monitorChannels)
const monitorTime = ms => (ms/1000).toFixed(3)+' 秒'
const displayLimit = n => Number(n.toPrecision(7))

export function mergeMonitorEvents(log, response) {
  const {total,events} = response
  const first = total-events.length+1
  events.forEach(([start,duration,peak],i) => {
    if (first+i > log.total) log.rows.push([first+i,start,duration,peak])
  })
  log.total = Math.max(total,log.total)
  if (log.rows.length > 10000) log.rows.splice(0,log.rows.length-10000)
}

export function mountMonitor(root, submit, report, getHistory) {
  root.innerHTML = `<h2 class="card-heading">本次监测 <small class="subtle"></small></h2>
    <div class="monitor-grid">${Object.entries(monitorChannels).map(([key,[name,unit]]) =>
      `<div><label>${name}上限 (${unit})<input type="number" step="any" min="0" name="${key}" placeholder="仅记录峰值"></label>
       <span>最高${name}</span><b>—</b>
       <output>—</output>
       <dl><dt>超限事件</dt><dd>—</dd><dt>超限采样点</dt><dd>—</dd><dt>累计超限</dt><dd>—</dd></dl>
      </div>`).join('')}</div>
    <p class="card-note">连续超限算 1 次事件，期间每个超限点都计数。功率、电流取绝对值。仅统计，不触发关断。</p>
    <div class="card-actions row"><button class="f-btn primary accent">开始计数</button>
    <button class="f-btn">停止计数</button><button class="f-btn">清空本次</button></div>
    <details class="event-history"><summary>超限历史记录</summary>
      <div class="toolbar row">
        <select aria-label="历史通道">${channelKeys.map(k=>`<option value="${k}">${monitorChannels[k][0]}</option>`).join('')}</select>
        <button class="f-btn">导出此通道 CSV</button>
      </div>
      <p class="card-note"></p>
      <div class="event-scroll"><table><thead><tr><th>事件</th><th>距开始</th><th>持续时长</th><th>峰值</th></tr></thead><tbody></tbody></table></div>
    </details>`
  const [start,stop,reset,download] = root.querySelectorAll('button')
  const details = root.querySelector('details'), select = details.querySelector('select')
  const tbody = details.querySelector('tbody'), note = details.querySelector('p')
  const rows = [...root.querySelectorAll('.monitor-grid > div')].map(el => ({
    el, input:el.querySelector('input'), peak:el.querySelector('b'), state:el.querySelector('output'),
    stats:el.querySelectorAll('dd')
  }))
  let current, busy = false, synced = false, connected = false, valid = false
  let logs = {}, session, fetching = false, nextFetch = 0, lastDraw = ''
  const completed = c => c.count - Number(c.above)
  const write = (el,text) => { if (el.textContent !== text) el.textContent = text }

  // Drain the device rings even when the history panel is collapsed.
  async function syncHistory() {
    if (fetching || !connected || session == null || performance.now()<nextFetch) return
    const batch = logs
    fetching = true
    try {
      for (const channel of channelKeys) {
        if (logs !== batch || !connected) break
        const log = batch[channel]
        if (completed(current[channel]) <= log.total) continue
        const data = await getHistory({channel,session,since:log.total})
        if (logs !== batch || data.session !== session) break
        mergeMonitorEvents(log,data)
        log.error = false
      }
    } catch {
      if (logs === batch) for (const key of channelKeys) {
        if (current && completed(current[key]) > logs[key].total) logs[key].error = true
      }
    } finally {
      fetching = false
      if (logs === batch) nextFetch = performance.now()+500
      drawHistory()
    }
  }
  function drawHistory() {
    if (!details.open) return
    const key = select.value, log = logs[key], c = current?.[key]
    const pending = log && c && completed(c)>log.total
    const count = (log?.rows.length ?? 0) + Number(!!c?.active)
    download.disabled = !connected || !count || !!pending
    const signature = [key,session,log?.total,c?.count,c?.active,log?.error,connected].join('/')
    if (lastDraw === signature) return
    lastDraw = signature
    const missing = log ? log.total-log.rows.length : 0
    const hint = !connected ? '未连接' : session == null ? '此固件不支持历史，请升级' :
      pending ? log.error ? '读取失败，正在重试' : '同步中…' :
      !count ? '此通道暂无超限事件' :
      `已记录 ${count} 次${missing ? '，有 '+missing+' 次较早事件未保留' : ''}。${count>64 ? '表格显示最近 64 次，导出可查看已记录的全部事件。' : ''}`
    write(note,hint)
    const list = log && c ? log.rows.slice(c.active ? -63 : -64).reverse() : []
    if (c?.active) list.unshift([c.count,...c.active,true])
    const fragment = document.createDocumentFragment()
    for (const [n,t,ms,peak,open] of list) {
      const tr = document.createElement('tr')
      for (const text of [n+(open?' · 进行中':''),monitorTime(t),monitorTime(ms),peak.toFixed(4)+' '+monitorChannels[key][1]]) {
        const td = document.createElement('td')
        td.textContent = text
        tr.append(td)
      }
      fragment.append(tr)
    }
    tbody.replaceChildren(fragment)
  }
  select.onchange = details.ontoggle = drawHistory
  download.onclick = () => {
    const key = select.value, c = current[key], [name,unit] = monitorChannels[key]
    const data = logs[key].rows.map(r=>[...r,'已结束'])
    if (c.active) data.push([c.count,...c.active,'进行中'])
    const header = `事件编号,距开始(ms),持续时长(ms),${name}峰值(${unit}),状态,上限(${unit})`
    const csv = [header,...data.map(row=>[...row,displayLimit(c.limit)].join(','))].join('\r\n')
    const link = document.createElement('a')
    link.href = URL.createObjectURL(new Blob(['\uFEFF'+csv],{type:'text/csv;charset=utf-8'}))
    link.download = `monitor-${session}-${key}.csv`
    link.click()
    setTimeout(()=>URL.revokeObjectURL(link.href),5000)
  }
  function render(m, online = true, sampleValid = true) {
    connected = online
    valid = sampleValid
    current = m
    const running = !!m?.running
    const locked = !online || busy || !m
    start.disabled = locked || running
    stop.disabled = locked || !running
    reset.disabled = locked || running || !m?.samples
    const changed = m?.session !== session
    if (changed) {
      session = m?.session
      logs = session == null ? {} : Object.fromEntries(channelKeys.map(key=>[key,{total:0,rows:[]}]))
      nextFetch = 0
      lastDraw = ''
      if (m) select.value = channelKeys.find(key=>m[key].limit!=null) || 'power'
    }
    write(root.querySelector('small'), !online ? '未连接' : !m ? '请升级设备固件' :
      (running ? '计数中' : m.samples ? '已停止' : '待开始') + ' · ' + m.samples + ' 个有效样本' +
      (session == null ? ' · 升级固件可查看时长及历史' : ''))
    for (const {el,input,peak,state,stats} of rows) {
      const c = m?.[input.name], unit = monitorChannels[input.name][1]
      input.disabled = busy || running
      if (m && (running || !synced || (changed && m.samples))) {
        const value = c.limit == null ? '' : String(displayLimit(c.limit))
        if (input.value !== value) input.value = value
      }
      write(peak,m?.samples ? c.peak.toFixed(4)+' '+unit : '—')
      const enabled = c?.limit != null
      const status = !online ? '未连接' : !enabled ? '未设上限' : !running ? '已停止' :
        !m.samples || !valid ? '等待有效采样' : c.above ? '超限中' : '正常'
      write(state,status+(enabled ? ' · 上限 '+displayLimit(c.limit)+' '+unit : ''))
      el.classList.toggle('above',status==='超限中')
      el.classList.toggle('normal',status==='正常')
      write(stats[0],enabled ? c.count+' 次' : '—')
      write(stats[1],enabled && c.over_samples!=null ? c.over_samples+' 点' : '—')
      write(stats[2],enabled && c.over_ms!=null ? monitorTime(c.over_ms) : '—')
    }
    synced = !!m
    drawHistory()
    syncHistory()
  }
  async function send(action) {
    const body = {action}
    if (action === 'start') {
      for (const {input} of rows) {
        if (!input.reportValidity()) return
        if (input.value !== '') body[input.name] = input.valueAsNumber
      }
    }
    if (action !== 'stop' && current?.samples && !window.confirm(action === 'start'
      ? '开始新一轮会替换上次结果和历史，继续吗？' : '清空本次监测和历史？累计电能保持不变。')) return
    busy = true
    render(current,connected,valid)
    try { await submit(body) } catch (error) { report(error) }
    finally { busy = false; render(current,connected,valid) }
  }
  start.onclick = () => send('start')
  stop.onclick = () => send('stop')
  reset.onclick = () => send('reset')
  render(null,false)
  return render
}
