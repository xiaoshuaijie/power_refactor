import { ESPLoader, Transport } from 'esptool-js'
import { inspect, maxSize, parsePackage, sha256, variants, writePlan } from './firmware.js'
import { icon } from './icons.js'

const names = ['Bootloader', '分区表', 'Factory']
const address = file => '0x' + file.address.toString(16).padStart(5, '0')

// inspect checks chip, security, capacity and on-device MD5 before any write.
// Also compare the bytes read from the device with the validated package.
export async function planFlashWrites(loader, pack) {
  const plan = await inspect(loader, pack)
  const table = pack.files[1]
  const actual = await loader.readFlash(table.address, table.data.length)
  const blank = actual.every(b => b === 255)
  if (actual.length !== table.data.length ||
      !(blank && plan.files.length === 3 || actual.every((b, i) => b === table.data[i]))) {
    throw new Error('分区表读回不一致，已停止写入')
  }
  return plan
}

export async function flashSegments(loader, plan, report) {
  const total = plan.files.reduce((sum, f) => sum + f.data.length, 0)
  let done = 0
  for (const file of plan.files) {
    const update = percent => report(file, percent, Math.floor((done + file.data.length * percent / 100) * 100 / total))
    // writePlan reserves 100% until esptool has verified this segment's MD5.
    await writePlan(loader, {files: [file]}, update)
    update(100)
    done += file.data.length
  }
}

export function mountFlashPanel(root, {claimSerial, releaseSerial, record}) {
  root.innerHTML = `<h2 class="card-heading"><span>${icon('usb')} ESP32-C3 安全烧录</span><span class="pill">4 MB</span></h2>
    <div class="panel-stack">
      <p class="confirm-bar" id="usb-help" hidden>串口不可用。请在桌面 Chrome / Edge 中通过 HTTPS 或 localhost 打开。动画工具仍可使用。</p>
      <label class="toolbar">实际板型 <select id="flash-board">
        ${Object.entries(variants).map(([key,name]) => `<option value="${key}">${name}</option>`).join('')}
      </select></label>
      <input type="file" accept=".pmfw" hidden>
      <button class="f-btn drop-area">${icon('upload')} 选择或拖入 .pmfw 固件包</button>
      <strong id="pack-name"></strong><code id="digest" hidden></code>
      <div class="partition-list"></div>
      <div class="toolbar"><button class="f-btn primary" id="detect">连接并检测芯片</button>
        <button class="f-btn" id="release">断开刷机串口</button></div>
      <p id="flash-state" role="status">请先选择与板型匹配的固件包</p>
      <label id="agreement" hidden><input type="checkbox"> 已核对板型与写入计划，已备份数据并断开负载</label>
      <button class="f-btn primary" id="burn">开始安全烧录</button>
      <div id="flash-progress" hidden><span></span><progress max="100" value="0"></progress>
        <span></span><progress max="100" value="0"></progress></div>
      <h3 class="card-heading">烧录日志 <button class="f-btn" id="clear-flash">清空</button></h3>
      <pre class="console-box"></pre>
    </div>`
  const $ = selector => root.querySelector(selector)
  const supported = !!navigator.serial && window.isSecureContext
  $('#usb-help').hidden = supported
  const board = $('#flash-board'), choose = $('.drop-area'), input = $('input[type=file]')
  const detect = $('#detect'), release = $('#release'), burn = $('#burn'), agree = $('input[type=checkbox]')
  const list = $('.partition-list'), output = $('pre'), progress = $('#flash-progress')
  let pack, loader, transport, plan, busy = false
  function log(line) {
    output.textContent = (output.textContent + new Date().toLocaleTimeString() + '  ' + line + '\n').slice(-32000)
    output.scrollTop = output.scrollHeight
  }
  function status(message, error = false) {
    $('#flash-state').textContent = message
    $('#flash-state').classList.toggle('bad', error)
    log(message)
    record(message, error ? 'error' : 'info')
  }
  function controls() {
    choose.disabled = board.disabled = busy || !!transport
    detect.disabled = busy || !!transport || !supported || pack?.variant !== board.value
    release.disabled = busy || !transport
    $('#agreement').hidden = !plan
    agree.disabled = busy
    burn.disabled = busy || !plan || !agree.checked
  }
  function match() {
    if (pack) {
      const wrong = pack.variant !== board.value
      status(wrong ? '板型不匹配，请核对硬件版本' : '固件 SHA-256 校验通过' +
        (pack.variant === 'dev' ? ' · 测试包不可用于成品' : ''), wrong)
    }
    controls()
  }
  function segments() {
    list.replaceChildren()
    pack.files.forEach((file, i) => {
      const row = document.createElement('div')
      row.className = 'partition-row'
      const action = plan ? plan.files.includes(file) ? '写入' : '跳过' : '待检测'
      for (const value of [names[i], address(file) + ' · ' + file.data.length + ' B', action]) {
        const cell = document.createElement('span')
        cell.textContent = value
        row.append(cell)
      }
      list.append(row)
      if (plan) log(action + ' ' + names[i] + ' ' + address(file))
    })
  }
  async function load(file) {
    if (!file || choose.disabled) return
    busy = true
    pack = null
    controls()
    list.replaceChildren()
    $('#pack-name').textContent = file.name
    $('#digest').hidden = progress.hidden = true
    try {
      if (!/\.pmfw$/i.test(file.name) || file.size > maxSize) throw new Error('请选择 6 MB 以内的 .pmfw 文件')
      if (!globalThis.crypto?.subtle) throw new Error('SHA-256 校验需要 HTTPS 或 localhost')
      const bytes = await file.arrayBuffer()
      const digest = await sha256(bytes)
      pack = await parsePackage(new TextDecoder().decode(bytes))
      $('#pack-name').textContent += ` · ${variants[pack.variant]} · ${pack.version || '版本未知'} · ESP32-C3 · ${pack.flashMB} MB`
      $('#digest').textContent = 'SHA-256 ' + digest
      $('#digest').hidden = false
      segments()
      match()
    } catch (e) {
      status('固件校验失败 · ' + e.message, true)
    } finally {
      busy = false
      controls()
    }
  }
  board.onchange = match
  agree.onchange = controls
  choose.onclick = () => input.click()
  input.onchange = () => { load(input.files[0]); input.value = '' }
  root.ondragover = e => e.preventDefault()
  root.ondrop = e => { e.preventDefault(); load(e.dataTransfer.files[0]) }
  $('#clear-flash').onclick = () => { output.textContent = '' }

  async function close() {
    try { await transport?.disconnect() }
    catch (e) { status('串口已移除或无法关闭 · ' + e.message, true) }
    transport = loader = plan = null
    agree.checked = busy = false
    releaseSerial()
    controls()
  }
  release.onclick = async () => {
    busy = true
    controls()
    status('结束刷机会话，如需运行原程序请手动复位')
    await close()
  }
  navigator.serial?.addEventListener('disconnect', e => {
    if (!busy && transport && transport.device === (e.port ?? e.target)) {
      busy = true
      controls()
      status('设备已移除，请重新连接', true)
      close()
    }
  })
  detect.onclick = async () => {
    busy = true
    controls()
    try {
      if (!await claimSerial()) return
      progress.hidden = true
      segments()
      const port = await navigator.serial.requestPort()
      transport = new Transport(port)
      status('正在检测芯片、Flash 容量和分区表…')
      loader = new ESPLoader({transport, baudrate: 115200, terminal: {
        clean() {}, writeLine: log, write: s => { if (s.trim() && s !== '.') log(s) },
      }})
      await loader.main()
      plan = await planFlashWrites(loader, pack)
      segments()
      status('ESP32-C3 · 4 MB · ' + plan.label)
    } catch (e) {
      status(e.name === 'NotFoundError' ? '已取消选择串口' : '未写入 · ' + e.message, true)
      await close()
    } finally {
      busy = false
      controls()
    }
  }
  burn.onclick = async () => {
    if (busy || !plan || !agree.checked) return
    busy = true
    controls()
    progress.hidden = false
    for (const bar of progress.querySelectorAll('progress')) bar.value = 0
    status('正在写入和校验，请勿断开 USB')
    try {
      await flashSegments(loader, plan, (file, percent, total) => {
        const i = pack.files.indexOf(file)
        const [label, bar, part, sub] = progress.children
        label.textContent = '总进度 ' + total + '%'
        bar.value = total
        part.textContent = names[i] + ' · ' + percent + '%'
        sub.value = percent
        if (percent === 100) {
          list.children[i].dataset.state = 'done'
          list.children[i].lastChild.textContent = '已校验'
          log(names[i] + ' MD5 校验通过')
        }
      })
      try {
        await loader.after('hard_reset')
        status('写入和校验完成，已请求复位，请检查启动状态')
      } catch { status('写入和校验完成，请手动复位') }
    } catch (e) {
      status('烧录未完成，请重新进入下载模式 · ' + e.message, true)
    } finally { await close() }
  }
  controls()
}
