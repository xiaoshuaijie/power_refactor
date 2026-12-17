import { ESPLoader, Transport } from 'esptool-js'
import { inspect, maxSize, parseCatalog, parsePackage, sha256, variants, writePlan } from './firmware.js'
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
      <div class="toolbar flash-modes">
        <div class="seg" role="group" aria-label="固件来源">
          <button data-mode="online">在线官方固件</button>
          <button data-mode="local">本地 .pmfw（DIY）</button>
        </div>
        <span class="pill" id="catalog-version">正在读取固件目录…</span>
      </div>
      <p class="confirm-bar" id="catalog-notice" role="status" hidden></p>
      <p class="confirm-bar" id="usb-help" hidden>串口不可用。请在桌面 Chrome / Edge 中通过 HTTPS 或 localhost 打开。动画工具仍可使用。</p>
      <div class="board-grid" role="group" aria-label="官方固件板型" hidden></div>
      <div class="panel-stack" id="online-firmware" hidden>
        <p id="boot-note"></p>
        <div class="toolbar">
          <button class="f-btn primary" id="fetch-online">拉取并校验固件</button>
          <a class="f-btn" id="download-package" download>下载 .pmfw</a>
          <a class="f-btn" id="download-merged" download hidden>下载 merged.bin</a>
        </div>
      </div>
      <div class="panel-stack" id="local-firmware">
        <label class="toolbar">实际板型 <select id="flash-board">
          ${Object.entries(variants).map(([key,name]) => `<option value="${key}">${name}</option>`).join('')}
        </select></label>
        <input type="file" accept=".pmfw" hidden>
        <button class="f-btn drop-area">${icon('upload')} 选择或拖入 .pmfw 固件包</button>
      </div>
      <strong id="pack-name"></strong><code id="digest" hidden></code>
      <div class="partition-list"></div>
      <p class="card-note">分区布局匹配时保留 NVS（0x9000）中的设置与配对信息。分区不兼容时停止写入。</p>
      <div class="toolbar"><button class="f-btn primary" id="detect">连接并检测芯片</button>
        <button class="f-btn" id="release">断开刷机串口</button></div>
      <p id="flash-state" role="status">请先选择与板型匹配的固件包</p>
      <label id="agreement" hidden><input type="checkbox"> 已核对板型与写入计划，已备份数据并断开负载</label>
      <button class="f-btn primary" id="burn">开始安全烧录</button>
      <div id="flash-progress" hidden><span></span><progress max="100" value="0"></progress>
        <span></span><progress max="100" value="0"></progress></div>
      <h3 class="card-heading">烧录日志 <button class="f-btn" id="clear-flash">清空</button></h3>
      <pre class="console-box" role="log" aria-label="烧录日志"></pre>
    </div>`
  const $ = selector => root.querySelector(selector)
  const supported = !!navigator.serial && window.isSecureContext
  $('#usb-help').hidden = supported
  const board = $('#flash-board'), choose = $('.drop-area'), input = $('input[type=file]')
  const modes = root.querySelectorAll('[data-mode]'), grid = $('.board-grid'), fetchOnline = $('#fetch-online')
  const detect = $('#detect'), release = $('#release'), burn = $('#burn'), agree = $('input[type=checkbox]')
  const list = $('.partition-list'), output = $('pre'), progress = $('#flash-progress')
  let pack, loader, transport, plan, busy = false
  let mode = 'local', selected, boards = [], userSelected = false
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
    const locked = busy || !!transport
    const online = mode === 'online'
    for (const button of modes) {
      button.disabled = locked || (button.dataset.mode === 'online' && !selected)
      button.setAttribute('aria-pressed', button.dataset.mode === mode)
    }
    grid.hidden = !boards.length || (!online && !!selected)
    boards.forEach((item, i) => {
      const card = grid.children[i]
      card.disabled = locked || !item.available
      card.setAttribute('aria-pressed', online && item === selected)
    })
    $('#online-firmware').hidden = !online
    $('#local-firmware').hidden = online
    fetchOnline.disabled = locked || !online || !selected
    choose.disabled = board.disabled = locked || online
    detect.disabled = locked || !supported || !pack || pack.variant !== (online ? selected.variant : board.value)
    release.disabled = busy || !transport
    $('#agreement').hidden = !plan
    agree.disabled = busy
    burn.disabled = busy || !plan || !agree.checked
  }
  function resetPackage() {
    pack = plan = null
    agree.checked = false
    list.replaceChildren()
    $('#pack-name').textContent = $('#digest').textContent = ''
    $('#digest').hidden = progress.hidden = true
    $('#flash-state').classList.remove('bad')
    $('#flash-state').textContent = mode === 'online' ? '请核对实际板型，拉取并校验固件' : '请先选择与板型匹配的固件包'
    controls()
  }
  function selectBoard(item) {
    selected = item
    $('#boot-note').textContent = item.bootNote
    $('#download-package').href = item.url
    const merged = $('#download-merged')
    merged.hidden = !item.mergedUrl
    if (item.mergedUrl) merged.href = item.mergedUrl
    else merged.removeAttribute('href')
  }
  function addCard(item) {
    const card = document.createElement('button')
    card.className = 'board-card'
    card.dataset.board = item.id
    const details = item.available
      ? `${item.firmwareVersion || '版本未知'} · ${(item.size / 1024).toFixed(1)} KB`
      : '暂未发布'
    for (const [tag, text] of [['strong', item.name], ['span', item.badge],
      ['small', item.chip + ' · ' + details], ['span', item.description]]) {
      const line = document.createElement(tag)
      line.textContent = text
      card.append(line)
    }
    card.onclick = () => {
      if (card.disabled || item === selected) return
      selectBoard(item)
      resetPackage()
    }
    grid.append(card)
  }
  async function loadCatalog() {
    const pill = $('#catalog-version'), notice = $('#catalog-notice')
    try {
      const response = await fetch('./firmware/catalog.json', {cache: 'no-store'})
      if (!response.ok) throw new Error('HTTP ' + response.status)
      const catalog = parseCatalog(await response.json())
      pill.textContent = '发布版本 ' + catalog.version
      boards = catalog.boards
      boards.forEach(addCard)
      const first = boards.find(item => item.available)
      if (first) {
        selectBoard(first)
        // A slow catalog request must never replace a local selection or serial session.
        if (!userSelected && !busy && !transport) {
          mode = 'online'
          resetPackage()
        }
      } else notice.textContent = '当前版本暂未发布官方固件。'
    } catch (error) {
      pill.textContent = '目录不可用'
      notice.textContent = '未能读取在线固件目录。'
      log(notice.textContent + ' ' + error.message)
    }
    if (!selected) {
      notice.textContent += '可直接选择本地 .pmfw，或将固件上传到 GitHub Release 后重新组装并部署 Pages。'
      notice.hidden = false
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
  async function load({file, target}) {
    if (target ? fetchOnline.disabled : !file || choose.disabled) return
    userSelected = true
    busy = true
    resetPackage()
    $('#pack-name').textContent = target ? target.asset : file.name
    status(target ? '正在拉取并校验固件…' : '正在校验本地固件…')
    try {
      if (!globalThis.crypto?.subtle) throw new Error('SHA-256 校验需要 HTTPS 或 localhost')
      let source = file
      if (target) {
        source = await fetch(target.url, {cache: 'no-store'})
        if (!source.ok) throw new Error('下载失败 · HTTP ' + source.status)
      } else if (!/\.pmfw$/i.test(file.name) || file.size > maxSize) {
        throw new Error('请选择 6 MB 以内的 .pmfw 文件')
      }
      const bytes = await source.arrayBuffer()
      if (target && bytes.byteLength !== target.size) throw new Error('固件大小与目录不匹配')
      const digest = await sha256(bytes)
      if (target && digest !== target.sha256) throw new Error('固件 SHA-256 与目录不匹配')
      const parsed = await parsePackage(new TextDecoder().decode(bytes))
      if (parsed.variant !== (target?.variant ?? board.value) || (target && parsed.project !== target.project)) {
        throw new Error('板型不匹配，请核对硬件版本')
      }
      pack = parsed
      $('#pack-name').textContent += ` · ${variants[pack.variant]} · ${pack.version || '版本未知'} · ESP32-C3 · ${pack.flashMB} MB`
      $('#digest').textContent = 'SHA-256 ' + digest
      $('#digest').hidden = false
      segments()
      status('固件 SHA-256 校验通过' + (pack.variant === 'dev' ? ' · 测试包不可用于成品' : ''))
    } catch (e) {
      status('固件校验失败 · ' + e.message, true)
    } finally {
      busy = false
      controls()
    }
  }
  for (const button of modes) {
    button.onclick = () => {
      if (button.disabled) return
      userSelected = true
      if (mode === button.dataset.mode) return
      mode = button.dataset.mode
      resetPackage()
    }
  }
  board.onchange = () => {
    userSelected = true
    resetPackage()
  }
  agree.onchange = controls
  fetchOnline.onclick = () => load({target: selected})
  choose.onclick = () => { userSelected = true; input.click() }
  input.onchange = () => { load({file: input.files[0]}); input.value = '' }
  root.ondragover = e => e.preventDefault()
  root.ondrop = e => { e.preventDefault(); load({file: e.dataTransfer.files[0]}) }
  $('#clear-flash').onclick = () => { output.textContent = '' }

  async function close() {
    try { await transport?.disconnect() }
    catch (e) { status('串口已移除或无法关闭 · ' + e.message, true) }
    transport = loader = plan = null
    agree.checked = busy = false
    if (pack && progress.hidden) segments()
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
    if (detect.disabled) return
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
  loadCatalog()
}
