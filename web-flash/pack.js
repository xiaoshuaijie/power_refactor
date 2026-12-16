import { readFile, writeFile } from 'node:fs/promises';
import { join } from 'node:path';
import { offsets, parsePackage, sha256 } from './src/firmware.js';

const [build, variant, output] = process.argv.slice(2);
if (!build || !variant || !output?.endsWith('.pmfw')) {
  throw new Error('用法 node pack.js <build目录> <dev|normal|pro> <输出.pmfw>');
}
const args = JSON.parse(await readFile(join(build, 'flasher_args.json'), 'utf8'));
if (Object.keys(args.flash_files).length !== 3) throw new Error('不支持多余的分区镜像');
const files = [];
for (const [i, key] of ['bootloader','partition-table','app'].entries()) {
  const part = args[key];
  if (String(part.encrypted) !== 'false' || Number(part.offset) !== offsets[i] ||
      args.flash_files[part.offset] !== part.file) throw new Error('不支持的烧录配置 ' + key);
  const bytes = await readFile(join(build, part.file));
  files.push({address: offsets[i], data: bytes.toString('base64'), sha256: await sha256(bytes)});
}
const raw = JSON.stringify({ format: 'pmfw-1', chip: args.extra_esptool_args.chip, variant,
  flashMB: Number(args.flash_settings.flash_size.replace(/MB$/, '')), files });
const pack = await parsePackage(raw);
await writeFile(output, raw, {flag: 'wx'});
console.log(output, pack.version, pack.variant, pack.flashMB + 'MB', 'SHA-256', await sha256(Buffer.from(raw)));
