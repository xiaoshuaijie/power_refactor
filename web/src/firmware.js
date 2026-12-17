import md5 from 'js-md5';

export const variants = {
  normal: '功率计 · 普通版（INA226）',
  pro: '功率计 · Pro 版（INA228）',
  'remote-portable': '无线遥控器 · 便携按键版',
  'remote-estop': '无线遥控器 · 常在线急停版',
  dev: '开发板 · 仅供测试'
};
export const variantProjects = {
  normal: 'power_sample',
  pro: 'power_sample',
  'remote-portable': 'power_meter_remote',
  'remote-estop': 'power_meter_remote',
  dev: 'power_sample'
};
export const offsets = [0, 0x8000, 0x10000];
export const maxSize = 6 * 1024 * 1024;
export async function sha256(data) {
  const bytes = new Uint8Array(await crypto.subtle.digest('SHA-256', data));
  return Array.from(bytes, b => b.toString(16).padStart(2, '0')).join('');
}

function check(ok, message) {
  if (!ok) throw new Error(message);
}

// Only accept the clean 4 MB single-factory layout used by this project.
function checkTable(bytes, flashMB, appSize) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.length);
  const layout = [
    [1, 2, 0x9000, 0x6000, 'nvs'],
    [1, 1, 0xf000, 0x1000, 'phy_init'],
    [0, 0, 0x10000, 0x300000, 'factory']
  ];
  check(flashMB === 4, '仅支持 4 MB ESP32-C3 布局');
  check(bytes.length === 0xc00, '分区表长度错误');
  layout.forEach(([type, sub, start, size, label], i) => {
    const p = i * 32;
    const name = new TextDecoder().decode(bytes.slice(p + 12, p + 28)).split('\0')[0];
    check(view.getUint16(p, true) === 0x50aa && bytes[p+2] === type && bytes[p+3] === sub &&
      view.getUint32(p+4, true) === start && view.getUint32(p+8, true) === size &&
      view.getUint32(p+28, true) === 0 && name === label, '分区布局不兼容');
    if (type === 0) check(appSize <= size, '应用超过 factory 分区');
  });
  const end = layout.length * 32;
  check(view.getUint16(end, true) === 0xebeb &&
    md5.array(bytes.slice(0, end)).every((b, i) => b === bytes[end + 16 + i]) &&
    bytes.subarray(end + 32).every(b => b === 255), '分区表校验失败');
}

export async function parsePackage(raw) {
  check(raw.length <= maxSize, '固件包过大');
  const pack = JSON.parse(raw);
  check(pack.format === 'pmfw-1' && pack.chip === 'esp32c3' &&
    typeof pack.variant === 'string' && Object.hasOwn(variants, pack.variant) &&
    pack.flashMB === 4 && Array.isArray(pack.files) && pack.files.length === 3,
    '仅支持本项目的 4 MB ESP32-C3 固件包');
  const files = [];
  for (const [i, part] of pack.files.entries()) {
    check(part.address === offsets[i] && typeof part.data === 'string', '写入地址或数据格式错误');
    const data = Uint8Array.from(atob(part.data), c => c.charCodeAt(0));
    check(await sha256(data) === part.sha256, '固件 SHA-256 不匹配');
    if (i !== 1) {
      check(data.length >= 128 && data[0] === 0xe9 && data[12] === 5 && data[13] === 0 &&
        data[23] === 1 && data.length % 16 === 0, '镜像不是支持的 ESP32-C3 格式');
      const digest = await sha256(data.subarray(0, -32));
      check(digest === Array.from(data.slice(-32), b => b.toString(16).padStart(2,'0')).join(''),
        'ESP 镜像内部摘要损坏');
    }
    files.push({ address: part.address, data });
  }
  const [boot, table, app] = files.map(f => f.data);
  check(boot.length <= 0x8000 && (1 << (boot[3] >>> 4)) === pack.flashMB, '引导程序容量配置错误');
  check(new DataView(app.buffer).getUint32(32, true) === 0xabcd5432, '应用描述符错误');
  const field = p => new TextDecoder().decode(app.slice(p, p+32)).split('\0')[0];
  const project = field(80);
  check(project === variantProjects[pack.variant], '应用项目名与板型不匹配');
  checkTable(table, pack.flashMB, app.length);
  return { files, variant: pack.variant, project, flashMB: pack.flashMB, version: field(48) };
}

const nonempty = value => typeof value === 'string' && value.trim().length > 0;
const validSize = value => Number.isSafeInteger(value) && value > 0;
const validDigest = value => typeof value === 'string' && /^[0-9a-f]{64}$/.test(value);
// Restrict paths to plain relative components, including on Windows and after URL decoding.
const validFilename = value => nonempty(value) && /^[\w-][\w.-]*$/.test(value) && !value.includes('..');
const validUrl = value => nonempty(value) && value.startsWith('./firmware/') &&
  value.slice('./firmware/'.length).split('/').every(validFilename);

export function parseBoardDefinition(board) {
  check(nonempty(board?.id), '固件目录板型 ID 无效');
  const { id, variant, project, chip, name, badge, description, bootNote, asset, mergedBin } = board;
  check(nonempty(variant) && Object.hasOwn(variants, variant) && project === variantProjects[variant],
    '固件目录项目名与板型不匹配');
  check(chip === 'ESP32-C3' && [name, badge, description, bootNote].every(nonempty), '固件目录板型信息错误');
  check(validFilename(asset) && asset.endsWith('.pmfw'), '固件文件名无效');
  const result = { id, variant, project, chip, name, badge, description, bootNote, asset };
  if (mergedBin !== undefined) {
    check(validFilename(mergedBin) && mergedBin.endsWith('-merged.bin'), '合并镜像文件名无效');
    result.mergedBin = mergedBin;
  }
  return result;
}

export function parseCatalog(raw) {
  const catalog = typeof raw === 'string' ? JSON.parse(raw) : raw;
  check(catalog?.format === 'pmfw-catalog-1' && typeof catalog.version === 'string' &&
    typeof catalog.generatedAt === 'string' && Array.isArray(catalog.boards), '固件目录格式错误');
  const ids = new Set();
  const boards = catalog.boards.map(board => {
    const result = parseBoardDefinition(board);
    check(!ids.has(board.id), '固件目录板型 ID 重复');
    ids.add(board.id);
    check(typeof board.available === 'boolean', '固件发布状态无效');
    result.available = board.available;
    if (board.available) {
      const { url, sha256, size, firmwareVersion } = board;
      check(validUrl(url), '固件下载路径无效');
      check(validDigest(sha256), '固件 SHA-256 无效');
      check(validSize(size) && size <= maxSize && typeof firmwareVersion === 'string', '固件大小或版本无效');
      Object.assign(result, { url, sha256, size, firmwareVersion });
    } else if (nonempty(board.unavailableReason)) {
      result.unavailableReason = board.unavailableReason;
    }
    const { mergedUrl, mergedSha256, mergedSize } = board;
    if (mergedUrl !== undefined || mergedSha256 !== undefined || mergedSize !== undefined) {
      check(validUrl(mergedUrl) && typeof mergedSha256 === 'string' &&
        validDigest(mergedSha256.toLowerCase()) && validSize(mergedSize), '合并镜像下载信息无效');
      Object.assign(result, { mergedUrl, mergedSha256: mergedSha256.toLowerCase(), mergedSize });
    }
    return result;
  });
  return { format: catalog.format, version: catalog.version, generatedAt: catalog.generatedAt, boards };
}

export async function inspect(loader, pack) {
  check(loader.chip.CHIP_NAME === 'ESP32-C3' && loader.IS_STUB, '需要 ESP32-C3 和正常下载模式');
  const info = await loader.getSecurityInfo();
  check(info.chipId === 5 && !info.parsedFlags.SECURE_BOOT_EN &&
    !info.parsedFlags.SECURE_DOWNLOAD_ENABLE && info.flashCryptCnt === 0,
    '仅支持未启用安全启动、加密或受限下载的开发设备');
  const size = await loader.detectFlashSize();
  check(size === pack.flashMB + 'MB', 'Flash 容量不匹配或未知，检测结果 ' + (size || '未知'));
  const [boot, table, app] = pack.files;
  const sum = await loader.flashMd5sum(table.address, table.data.length);
  if (sum === md5(table.data)) {
    if (await loader.flashMd5sum(0, boot.data.length) === md5(boot.data)) {
      return { files: [app], label: '仅更新应用' };
    }
    return { files: pack.files, label: '引导程序不同，安装全部三段' };
  }
  if (sum === md5(new Uint8Array(table.data.length).fill(255))) {
    return { files: pack.files, label: '空白分区表，安装全部三段' };
  }
  throw new Error('现有分区不兼容。请先备份并核对分区，已停止写入');
}

export function writePlan(loader, plan, progress) {
  return loader.writeFlash({
    fileArray: plan.files, flashSize: 'keep', flashMode: 'keep', flashFreq: 'keep',
    eraseAll: false, compress: true, calculateMD5Hash: data => md5(data),
    reportProgress: (i, written, total) => {
      if (total > 0) progress(Math.min(99, Math.floor((i + written / total) * 100 / plan.files.length)));
    }
  });
}
