import md5 from 'js-md5'
import { checkDevice, inspect, offsets } from './firmware.js'

const flashBytes = 4 * 1024 * 1024
const tableBytes = 0xc00
const erased = bytes => bytes.every(b => b === 255)
export const sameBytes = (a, b) => a.length === b.length && a.every((v, i) => v === b[i])

// Accept other ESP-IDF layouts for display only. Firmware packages still pass
// the stricter project layout check in parsePackage.
export function decodeTable(bytes) {
  const entries = []
  const invalid = reason => ({entries, state: 'invalid', reason})
  if (bytes.length !== tableBytes) return invalid('分区表长度错误')
  if (erased(bytes)) return {entries, state: 'blank', reason: '分区表区域为空白'}
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.length)
  const decoder = new TextDecoder()
  for (let p = 0; p < bytes.length; p += 32) {
    const magic = view.getUint16(p, true)
    if (magic === 0xebeb) {
      const digest = md5.array(bytes.subarray(0, p))
      if (!entries.length || !sameBytes(digest, bytes.subarray(p + 16, p + 32)) ||
          !erased(bytes.subarray(p + 32))) return invalid('分区表校验失败')
      return {entries, state: 'valid', reason: '分区表 MD5 通过'}
    }
    if (magic === 0xffff && entries.length && erased(bytes.subarray(p))) {
      return {entries, state: 'unchecked', reason: '分区表没有内置 MD5'}
    }
    if (magic !== 0x50aa) return invalid('无法识别分区表格式')
    const name = decoder.decode(bytes.subarray(p + 12, p + 28)).split('\0')[0]
    const address = view.getUint32(p + 4, true), size = view.getUint32(p + 8, true)
    if (!name || !size || address + size > flashBytes ||
        entries.some(e => e.name === name || (address < e.address + e.size && e.address < address + size))) {
      return invalid('分区名称或范围异常')
    }
    entries.push({name, address, size, type: bytes[p + 2], subtype: bytes[p + 3], flags: view.getUint32(p + 28, true)})
  }
  return invalid('分区表缺少结束标记')
}

export function compareTables(current, target) {
  const index = table => new Map(table?.entries.map(entry => [entry.name, entry]))
  const old = index(current), next = index(target)
  return [...new Set([...old.keys(), ...next.keys()])].map(name => {
    const before = old.get(name), after = next.get(name)
    const change = !current || !target ? '—' : current.state === 'invalid' ? '未知'
      : !before ? '新增' : !after ? '移除'
      : ['address','size','type','subtype','flags'].some(key => before[key] !== after[key]) ? '变化' : '相同'
    return {name, before, after, change}
  })
}

export async function readTable(loader) {
  await checkDevice(loader)
  const bytes = await loader.readFlash(offsets[1], tableBytes)
  if (bytes.length !== tableBytes || await loader.flashMd5sum(offsets[1], tableBytes) !== md5(bytes)) {
    throw new Error('分区表读回不一致，已停止操作')
  }
  return bytes
}

export async function planFlashWrites(loader, pack, mode = 'upgrade', actual) {
  actual ??= await readTable(loader)
  if (mode === 'install') {
    return {files: pack.files, erase: true, label: '擦除全部 Flash，再写入三段固件'}
  }
  if (mode !== 'upgrade' || !sameBytes(actual, pack.files[1].data)) {
    throw new Error('分区表不匹配，无法正常升级。请先备份，再选择首次安装')
  }
  return inspect(loader, pack)
}

export async function backupFlash(loader, report) {
  await checkDevice(loader)
  const bytes = new Uint8Array(flashBytes)
  // esptool-js copies the accumulated buffer per packet. Bound that cost.
  const chunk = 128 * 1024
  for (let start = 0; start < flashBytes; start += chunk) {
    const block = await loader.readFlash(start, chunk, (_, count) =>
      report(Math.floor(99 * (start + count) / flashBytes)))
    if (block.length !== chunk) throw new Error('备份读回长度异常，未生成文件')
    bytes.set(block, start)
  }
  if (await loader.flashMd5sum(0, flashBytes) !== md5(bytes)) {
    throw new Error('完整 Flash 校验失败，未生成文件')
  }
  report(100)
  return bytes
}

export async function eraseFlash(loader) {
  await checkDevice(loader)
  await loader.eraseFlash()
  if (await loader.flashMd5sum(0, flashBytes) !== md5(new Uint8Array(flashBytes).fill(255))) {
    throw new Error('全片擦除校验失败，已停止操作')
  }
}
