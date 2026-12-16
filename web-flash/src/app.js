import { ESPLoader, Transport } from 'esptool-js';
import { inspect, maxSize, parsePackage, sha256, variants, writePlan } from './firmware.js';
import './splash.js';

const $ = id => document.getElementById(id);
const supported = window.isSecureContext && 'serial' in navigator;
$('env').textContent = supported ? 'Web Serial 可用' : '串口不可用';
if (!supported) {
  $('env').classList.add('bad');
  $('warning').hidden = false;
  $('warning').textContent = '请用桌面 Chrome 或 Edge，通过 HTTPS 或 localhost 打开。动画工具仍可使用。';
}
let pack, transport, loader, plan, busy = false;
function log(text) {
  const output = $('log');
  output.textContent = (output.textContent + '\n' + new Date().toLocaleTimeString() + '  ' + text).slice(-12000);
  output.scrollTop = output.scrollHeight;
}
function status(text, error = false) {
  $('status').classList.toggle('bad', error);
  $('status').textContent = text;
  log(text);
}
function controls() {
  const locked = !!transport || busy;
  $('choose').disabled = $('board').disabled = locked;
  $('connect').hidden = !!transport;
  $('release').hidden = !transport;
  $('release').disabled = busy;
  $('connect').disabled = locked || !supported || !pack || pack.variant !== $('board').value;
  $('confirm').hidden = !plan;
  $('flash').disabled = !plan || busy || !$('agree').checked;
  $('agree').disabled = busy;
}
function checkVersion() {
  if (pack) {
    const mismatch = pack.variant !== $('board').value;
    status(mismatch ? '请核对硬件版本' : '固件校验通过', mismatch);
  }
  controls();
}
$('clear').onclick = () => $('log').textContent = '';
$('board').onchange = checkVersion;
$('agree').onchange = controls;
$('choose').onclick = () => $('package').click();
$('package').onchange = async event => {
  const file = event.target.files[0];
  if (!file) return;
  event.target.value = '';
  pack = null;
  busy = true;
  controls();
  $('name').textContent = file.name;
  $('digest').hidden = $('progress').hidden = true;
  $('summary').textContent = '正在检查固件…';
  try {
    if (file.size > maxSize) throw new Error('固件包过大');
    const bytes = await file.arrayBuffer();
    $('sha').textContent = await sha256(bytes);
    pack = await parsePackage(new TextDecoder().decode(bytes));
    $('digest').hidden = false;
    $('summary').textContent = [variants[pack.variant], pack.version, pack.flashMB + ' MB'].join(' / ') +
      (pack.variant === 'dev' ? '。测试包不可用于成品功率计。' : '');
    checkVersion();
  } catch (e) {
    $('summary').textContent = '请选择有效的 .pmfw 固件包。';
    status(e instanceof SyntaxError ? '文件格式错误' : e.message, true);
  } finally {
    busy = false;
    controls();
  }
};

async function closePort() {
  try { await transport?.disconnect(); }
  catch (e) { log('串口已移除或无法关闭 ' + e.message); }
  transport = loader = plan = null;
  $('agree').checked = false;
  busy = false;
  controls();
}
$('release').onclick = async () => {
  busy = true;
  controls();
  await closePort();
  status('已断开，如需运行原程序请手动复位');
};
$('connect').onclick = async () => {
  busy = true;
  controls();
  $('progress').hidden = true;
  try {
    const port = await navigator.serial.requestPort();
    transport = new Transport(port);
    controls();
    status('正在识别芯片和分区…');
    loader = new ESPLoader({transport, baudrate: 115200,
      terminal: { clean() {}, writeLine: log, write: str => { if (str.trim() && str !== '.') log(str); } }});
    await loader.main();
    plan = await inspect(loader, pack);
    $('plan').textContent = plan.label;
    $('ranges').textContent = plan.files.map(f => '0x' + f.address.toString(16) + ' – 0x' +
      (f.address + Math.ceil(f.data.length / 4096) * 4096 - 1).toString(16)).join('，');
    log(plan.label + ' ' + $('ranges').textContent);
    status('ESP32-C3 · ' + pack.flashMB + ' MB，等待确认');
    busy = false;
    controls();
  } catch (e) {
    await closePort();
    status(e.name === 'NotFoundError' ? '已取消选择串口' : '未写入 · ' + e.message, true);
  }
};
navigator.serial?.addEventListener('disconnect', async event => {
  if (!busy && transport?.device === event.target) {
    busy = true;
    controls();
    await closePort();
    status('设备已移除，请重新连接', true);
  }
});
$('flash').onclick = async () => {
  if (busy || !plan || !$('agree').checked) return;
  busy = true;
  controls();
  const progress = $('progress');
  progress.value = 0;
  progress.hidden = false;
  status('正在写入，请勿断开 USB');
  try {
    await writePlan(loader, plan, n => {
      progress.value = n;
      $('status').textContent = '写入与校验 ' + n + '%';
    });
    progress.value = 100;
    try {
      await loader.after('hard_reset');
      status('已写入并校验，请检查设备启动状态');
    } catch {
      status('已写入并校验，请手动复位');
    }
  } catch (e) {
    status('写入未完成，请重新进入下载模式 · ' + e.message, true);
  } finally {
    await closePort();
  }
};
