// Also embedded in the offline device page by tools/gen_web_assets.py.
export const monitorChannels = {power:['功率','W'], voltage:['电压','V'], current:['电流','A']}

export function mountMonitor(root, submit, report) {
  root.innerHTML = `<h2 class="card-heading">本次监测 <small class="subtle"></small></h2>
    <div class="monitor-grid">${Object.entries(monitorChannels).map(([key,[name,unit]]) =>
      `<div><label>${name}上限 (${unit})<input type="number" step="any" min="0" name="${key}" placeholder="仅记录峰值"></label>
       <span>最高${name}</span><b>—</b><output>—</output></div>`).join('')}</div>
    <p class="card-note">功率和电流取绝对值。持续超限计 1 次，回落后再超限另计。仅统计，不触发关断。</p>
    <div class="card-actions row"><button class="f-btn primary accent">开始计数</button>
    <button class="f-btn">停止计数</button><button class="f-btn">清空本次</button></div>`
  const [start,stop,reset] = root.querySelectorAll('button')
  const rows = [...root.querySelectorAll('.monitor-grid > div')].map(el => ({
    el, input:el.querySelector('input'), peak:el.querySelector('b'), count:el.querySelector('output')
  }))
  let current, busy = false, synced = false
  function render(m, online = true) {
    current = m
    const running = !!m?.running
    const locked = !online || busy || !m
    start.disabled = locked || running
    stop.disabled = locked || !running
    reset.disabled = locked || running || !m?.samples
    root.querySelector('small').textContent = !online ? '未连接' : !m ? '请升级设备固件' :
      (running ? '计数中' : m.samples ? '已停止' : '待开始') + ' · ' + m.samples + ' 个有效样本'
    for (const {el,input,peak,count} of rows) {
      const channel = m?.[input.name], unit = monitorChannels[input.name][1]
      input.disabled = busy || running
      if (m && (running || !synced)) input.value = channel.limit == null ? '' : Number(channel.limit.toPrecision(7))
      peak.textContent = m?.samples ? channel.peak.toFixed(4)+' '+unit : '—'
      count.textContent = channel?.limit == null ? '未设上限' :
        '超过 '+Number(channel.limit.toPrecision(7))+' '+unit+' · '+channel.count+' 次'
      el.classList.toggle('above',running && !!channel?.above)
    }
    synced = !!m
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
      ? '开始新一轮计数会替换上次监测结果，继续吗？' : '清空本次监测结果？累计电能保持不变。')) return
    busy = true
    render(current)
    try { await submit(body) } catch (error) { report(error) }
    finally { busy = false; render(current) }
  }
  start.onclick = () => send('start')
  stop.onclick = () => send('stop')
  reset.onclick = () => send('reset')
  render(null,false)
  return render
}
