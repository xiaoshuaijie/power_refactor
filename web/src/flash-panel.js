import { ESPLoader, Transport } from 'esptool-js'
import { maxSize, parseCatalog, parsePackage, sha256, variants, writePlan } from './firmware.js'
import { icon } from './icons.js'
import { backupFlash, compareTables, decodeTable, eraseFlash, planFlashWrites, readTable, sameBytes } from './flash-device.js'
import { resetUsb } from './transport-serial.js'

const names = ['Bootloader', '分区表', 'Factory']
const address = file => '0x' + file.address.toString(16).padStart(5, '0')

const bootHelp = '长按 BOOT（功率计左键 / GPIO9），短按并松开 RESET，再松开 BOOT。没有 RESET 时，按住 BOOT 接入 USB，端口出现后松开。'
const hex = value => '0x' + value.toString(16)
function describe(entry) {
  if (!entry) return '—'
  const type = ['app', 'data'][entry.type] ?? hex(entry.type)
  return `${hex(entry.address)} · ${entry.size / 1024} KiB\n${type} / ${hex(entry.subtype)} · 标志 ${hex(entry.flags)}`
}

export async function flashSegments(loader, plan, report) {
  if (plan.erase) await eraseFlash(loader)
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

export function mountFlashPanel(root, {claimSerial, releaseSerial, record, notify, confirm, dismiss, download}) {
  root.innerHTML = `<section class="f-card panel-stack">
      <h2 class="card-heading"><span>${icon('usb')} USB 烧录连接</span><span class="pill" id="flash-link">未连接</span></h2>
      <p class="card-note">先关断输出、断开负载。连接会暂停监控并尝试进入下载模式，无需先选固件。</p>
      <p class="confirm-bar" id="usb-help" hidden>串口不可用。请在桌面 Chrome / Edge 中通过 HTTPS 或 localhost 打开。</p>
      <div class="toolbar">
        <button class="f-btn primary" id="detect">连接烧录串口</button>
        <button class="f-btn" id="release">断开烧录</button>
        <button class="f-btn" id="flash-reset">复位设备</button>
      </div>
      <div id="boot-help" class="panel-stack">
        <p class="card-note">通常无需按键。自动连接失败或设备休眠时，${bootHelp}</p>
        <label><input type="checkbox" id="manual-boot"> 已手动进入下载模式，连接时跳过自动复位</label>
      </div>
      <p id="flash-state" role="status">仅支持 ESP32-C3 · 4 MiB</p>
      <div class="toolbar">
        <button class="f-btn" id="read-table">读取分区表</button>
        <button class="f-btn" id="backup">${icon('download')} 备份完整 Flash</button>
        <button class="f-btn danger" id="erase">手动擦除全片</button>
      </div>
      <p class="subtle">备份可能含 Wi-Fi 密码与配对密钥，请妥善保管。擦除会清空固件和所有数据。</p>
      <div id="backup-progress" hidden><span></span><progress max="100" value="0"></progress></div>
      <h3 class="card-heading">分区对比 <span class="pill">0x8000</span></h3>
      <p id="table-summary" class="card-note"></p>
      <div class="partition-scroll" hidden>
        <table aria-label="设备与固件分区对比">
          <thead><tr><th>分区</th><th>设备现有</th><th>新固件</th><th>差异</th></tr></thead>
          <tbody></tbody>
        </table>
      </div>
      <h3 class="card-heading">烧录日志 <span>
        <button class="f-btn" id="export-flash">导出日志</button>
        <button class="f-btn" id="clear-flash">清空</button></span></h3>
      <pre class="console-box" role="log" aria-label="烧录日志"></pre>
    </section>
    <section class="f-card panel-stack">
      <h2 class="card-heading"><span>${icon('upload')} 固件与安装</span><span class="pill" id="catalog-version">正在读取固件目录…</span></h2>
      <div class="toolbar flash-modes">
        <div class="seg" role="group" aria-label="固件来源">
          <button data-mode="online">在线官方固件</button>
          <button data-mode="local">本地 .pmfw（DIY）</button>
        </div>
      </div>
      <p class="confirm-bar" id="catalog-notice" role="status" hidden></p>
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
      <h3 class="card-heading">写入方式</h3>
      <div class="seg flash-method" role="group" aria-label="写入方式">
        <button data-method="upgrade">正常升级 · 保留设置</button>
        <button data-method="install">首次安装 · 全片擦除</button>
      </div>
      <p id="plan-note" class="card-note"></p>
      <div class="partition-list"></div>
      <label id="agreement" hidden><input type="checkbox"> 已核对板型和写入计划，已备份数据并断开负载</label>
      <button class="f-btn primary" id="burn">开始升级</button>
      <div id="flash-progress" hidden><span></span><progress max="100" value="0"></progress>
        <span></span><progress max="100" value="0"></progress></div>
    </section>`
  const $ = selector => root.querySelector(selector)
  const supported = !!navigator.serial && window.isSecureContext
  $('#usb-help').hidden = supported
  const board = $('#flash-board'), choose = $('.drop-area'), input = $('input[type=file]')
  const modes = root.querySelectorAll('[data-mode]'), grid = $('.board-grid'), fetchOnline = $('#fetch-online')
  const detect = $('#detect'), release = $('#release'), burn = $('#burn'), agree = $('#agreement input')
  const list = $('.partition-list'), output = $('pre'), progress = $('#flash-progress')
  const methods = root.querySelectorAll('[data-method]'), manual = $('#manual-boot')
  const backup = $('#backup'), erase = $('#erase'), reset = $('#flash-reset'), refresh = $('#read-table')
  const backupProgress = $('#backup-progress')
  let pack, loader, transport, plan, actual, busy = false, removed = false, method = 'upgrade'
  let mode = 'local', selected, boards = [], userSelected = false
  function log(line) {
    output.textContent = (output.textContent + new Date().toLocaleTimeString() + '  ' + line + '\n').slice(-32000)
    output.scrollTop = output.scrollHeight
  }
  function status(message, error = false) {
    $('#flash-state').textContent = message
    $('#flash-state').classList.toggle('bad', error)
    log(message)
    if (error) notify(message, 'error')
    else record(message)
  }
  function controls() {
    const online = mode === 'online'
    for (const button of modes) {
      button.disabled = busy || (button.dataset.mode === 'online' && !selected)
      button.setAttribute('aria-pressed', button.dataset.mode === mode)
    }
    grid.hidden = !boards.length || (!online && !!selected)
    boards.forEach((item, i) => {
      const card = grid.children[i]
      card.disabled = busy || !item.available
      card.setAttribute('aria-pressed', online && item === selected)
    })
    $('#online-firmware').hidden = !online
    $('#local-firmware').hidden = online
    fetchOnline.disabled = busy || !online || !selected
    choose.disabled = board.disabled = busy || online
    manual.disabled = detect.disabled = busy || !!transport || !supported
    release.disabled = reset.disabled = backup.disabled = erase.disabled = refresh.disabled = busy || !actual
    $('#flash-link').textContent = actual ? '已连接 · ESP32-C3 · 4 MiB' : transport ? '连接中…' : '未连接'
    $('#boot-help').hidden = !!actual
    for (const button of methods) {
      button.disabled = busy
      button.setAttribute('aria-pressed', button.dataset.method === method)
    }
    const install = method === 'install'
    burn.textContent = install ? '擦除并烧录' : '开始升级'
    burn.className = 'f-btn ' + (install ? 'danger' : 'primary')
    $('#agreement').hidden = !plan
    agree.disabled = busy
    burn.disabled = busy || !plan || !agree.checked
  }
  function resetPackage() {
    pack = plan = null
    method = 'upgrade'
    $('#pack-name').textContent = $('#digest').textContent = ''
    $('#digest').hidden = progress.hidden = true
    renderPlan()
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
  function renderTable() {
    const current = actual && decodeTable(actual)
    const target = pack && decodeTable(pack.files[1].data)
    const summary = $('#table-summary')
    const messages = [current?.reason ?? '连接烧录串口后自动读取设备分区']
    if (!target) messages.push('载入固件后可对比')
    else if (current) messages.push(sameBytes(actual, pack.files[1].data) ? '两表完全一致' : '两表不一致，禁止正常升级')
    if (current?.state === 'invalid') messages.push('仅显示可识别的条目')
    summary.textContent = messages.join(' · ')
    const rows = $('tbody')
    rows.replaceChildren()
    for (const {name, before, after, change} of compareTables(current, target)) {
      const row = rows.insertRow()
      for (const value of [name, describe(before), describe(after), change]) row.insertCell().textContent = value
      row.dataset.change = change
    }
    $('.partition-scroll').hidden = !rows.children.length
  }
  function renderPlan() {
    agree.checked = false
    renderTable()
    const note = $('#plan-note')
    const mismatch = actual && pack && !sameBytes(actual, pack.files[1].data)
    note.classList.toggle('bad', method === 'install' || !!mismatch)
    note.textContent = method === 'install' ? '清空全部固件、设置、配对和监测历史，再写入三段固件。'
      : mismatch ? '当前分区表为空白或与固件不匹配。请先备份，核对后选择首次安装。'
      : (plan?.label ?? '分区表完全一致时可升级') + '，保留 NVS 设置、配对和监测历史。'
    if (progress.hidden) segments()
  }
  async function preview() {
    plan = null
    if (actual && pack && (method === 'install' || sameBytes(actual, pack.files[1].data))) {
      plan = await planFlashWrites(loader, pack, method, actual)
    }
    renderPlan()
  }
  function segments() {
    list.replaceChildren()
    if (!pack) return
    pack.files.forEach((file, i) => {
      const row = document.createElement('div')
      row.className = 'partition-row'
      const action = plan ? plan.files.includes(file) ? '写入' : '跳过' : actual ? '已阻止' : '待检测'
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
      await preview()
      status('固件 SHA-256 校验通过' + (pack.variant === 'dev' ? ' · 测试包不可用于成品' : ''))
    } catch (e) {
      status((pack ? '设备检测失败' : '固件校验失败') + ' · ' + e.message, true)
      if (pack) await close()
    } finally {
      await finish()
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

  $('#export-flash').onclick = () => download('flash-log.txt', output.textContent)

  async function close() {
    const active = transport
    actual = transport = loader = plan = null
    removed = false
    method = 'upgrade'
    backupProgress.hidden = true
    renderPlan()
    try { await active?.disconnect() }
    catch (e) { log('串口已移除或无法关闭 · ' + e.message) }
    releaseSerial()
  }
  async function finish() {
    if (removed) {
      status('设备已移除，请重新连接烧录串口', true)
      await close()
    }
    busy = false
    controls()
  }
  async function run(button, action) {
    if (busy || button.disabled) return
    busy = true
    controls()
    try {
      await action()
    } catch (e) {
      status(e.name === 'NotFoundError' ? '已取消选择串口' : e.message, true)
      await close()
    } finally {
      await finish()
    }
  }
  navigator.serial?.addEventListener('disconnect', e => {
    if (!transport || transport.device !== (e.port ?? e.target)) return
    removed = true
    dismiss()
    if (!busy) {
      busy = true
      controls()
      finish()
    }
  })
  release.onclick = () => run(release, async () => {
    await close()
    status('已断开烧录。如需启动固件，请松开 BOOT 并短按 RESET')
  })
  detect.onclick = () => run(detect, async () => {
    if (!await claimSerial()) return
    progress.hidden = true
    renderPlan()
    const port = await navigator.serial.requestPort()
    transport = new Transport(port)
    controls()
    loader = new ESPLoader({transport, baudrate: 115200, terminal: {
      clean() {}, writeLine: log, write: s => { if (s.trim() && s !== '.') log(s) },
    }})
    status(manual.checked ? '请松开 BOOT，正在连接下载模式…' : '正在自动连接。若长时间无响应，请按上方 BOOT 步骤操作')
    try {
      await loader.main(manual.checked ? 'no_reset' : 'default_reset')
    } catch (e) {
      throw new Error('烧录连接失败。' + bootHelp + '勾选「已手动进入下载模式」后重试 · ' + e.message)
    }
    manual.checked = false
    status('已进入下载模式，请松开 BOOT。正在核对芯片、容量和分区表…')
    await refreshTable()
  })
  async function refreshTable() {
    actual = await readTable(loader)
    await preview()
    status('已读取设备分区表 · ' + decodeTable(actual).reason)
  }
  refresh.onclick = () => run(refresh, refreshTable)
  for (const button of methods) {
    button.onclick = () => run(button, async () => {
      method = button.dataset.method
      progress.hidden = true
      await preview()
    })
  }
  backup.onclick = () => run(backup, async () => {
    const [label, bar] = backupProgress.children
    backupProgress.hidden = false
    status('正在备份完整 Flash，请勿断开 USB')
    const report = percent => {
      bar.value = percent
      label.textContent = percent === 99 ? '正在校验整片 MD5…' : '完整备份 · ' + percent + '%'
    }
    report(0)
    const bytes = await backupFlash(loader, report)
    const stamp = new Date().toISOString().replace(/[:.]/g, '-')
    download('esp32c3-4MiB-' + stamp + '.bin', new Blob([bytes], {type:'application/octet-stream'}))
    status('4 MiB 备份已校验，已发起下载。请确认文件已保存后再擦除')
  })
  async function resetDevice(message) {
    try {
      await resetUsb(transport.device)
      status(message + '已发送复位信号。若未启动，请松开 BOOT 并短按 RESET')
    } catch {
      status(message + '复位未确认，请松开 BOOT 并短按 RESET', true)
    }
    await close()
  }
  reset.onclick = () => run(reset, async () => {
    if (await confirm('请松开 BOOT。复位将结束烧录连接并尝试启动设备。', '复位设备') && !removed) {
      await resetDevice('')
    }
  })
  const eraseWarning = '将永久清除 4 MiB Flash 中的固件、设置、校准、配对和监测历史。请确认备份已保存、负载已断开。'
  erase.onclick = () => run(erase, async () => {
    if (!await confirm(eraseWarning + '擦除后设备无法正常启动，需重新安装固件。', '仅擦除全片') || removed) return
    status('正在擦除并校验全部 Flash，请勿断开 USB')
    await eraseFlash(loader)
    await refreshTable()
    status('全片擦除已校验。设备仍在下载模式，可选择首次安装')
  })
  burn.onclick = () => run(burn, async () => {
    if (plan.erase && !await confirm(eraseWarning + '随后将安装 ' + variants[pack.variant] + '。', '擦除并烧录')) return
    if (removed) return
    agree.checked = false
    // Re-read after confirmation. Never silently change the reviewed write set.
    const current = await readTable(loader)
    if (!sameBytes(actual, current)) throw new Error('设备分区表已变化，请重新连接并确认')
    const checked = await planFlashWrites(loader, pack, method, current)
    if (checked.files.length !== plan.files.length || checked.erase !== plan.erase || removed) {
      throw new Error('写入计划已变化，请重新连接并确认')
    }
    progress.hidden = false
    const [label, bar, part, sub] = progress.children
    bar.value = sub.value = 0
    part.textContent = ''
    try {
      if (plan.erase) {
        label.textContent = '正在全片擦除并校验…'
        status('正在全片擦除、写入和校验，请勿断开 USB')
      } else status('正在写入和校验，请勿断开 USB')
      await flashSegments(loader, plan, (file, percent, total) => {
        const i = pack.files.indexOf(file)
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
      await resetDevice('写入和校验完成。')
      label.textContent = '写入和校验完成 · 100%'
      part.textContent = $('#flash-state').textContent
    } catch (e) {
      label.textContent = '烧录未完成 · ' + e.message
      throw new Error('烧录未完成，请重新进入下载模式 · ' + e.message)
    }
  })
  renderPlan()
  controls()
  loadCatalog()
}
