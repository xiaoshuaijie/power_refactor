import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { dirname, join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { parseArgs } from 'node:util';
import { offsets, parsePackage, sha256, variants } from '../web/src/firmware.js';

const usage = `Usage: node tools/pack-firmware.mjs --build <build-dir> --variant <${Object.keys(variants).join('|')}> --out <output.pmfw> [--force] [--help]

Pack and validate an ESP-IDF build. Use --force to overwrite an existing package.`;

export async function packFirmware({ buildDir, variant, outPath, force = false }) {
  if (typeof variant !== 'string' || !Object.hasOwn(variants, variant)) {
    throw new Error(`Unknown firmware variant: ${variant}`);
  }
  if (!buildDir || typeof outPath !== 'string' || !outPath.endsWith('.pmfw')) {
    throw new Error('Expected a build directory and a .pmfw output path');
  }
  const args = JSON.parse(await readFile(join(buildDir, 'flasher_args.json'), 'utf8'));
  if (!args.flash_files || Object.keys(args.flash_files).length !== 3) {
    throw new Error('flasher_args.json must specify exactly three flash files');
  }
  const files = [];
  for (const [i, name] of ['bootloader', 'partition-table', 'app'].entries()) {
    const part = args[name];
    const offset = typeof part?.offset === 'string' && part.offset.trim() ? Number(part.offset) : part?.offset;
    if (offset !== offsets[i] || ![false, 'false'].includes(part.encrypted) ||
        typeof part.file !== 'string' || !part.file || args.flash_files[part.offset] !== part.file) {
      throw new Error(`Invalid or encrypted ${name} in flasher_args.json (expected offset 0x${offsets[i].toString(16)})`);
    }
    const bytes = await readFile(join(buildDir, part.file));
    files.push({ address: offsets[i], data: bytes.toString('base64'), sha256: await sha256(bytes) });
  }
  const raw = JSON.stringify({ format: 'pmfw-1', variant, chip: 'esp32c3', flashMB: 4, files });
  const pack = await parsePackage(raw);
  const digest = await sha256(Buffer.from(raw));
  await mkdir(dirname(outPath), { recursive: true });
  await writeFile(outPath, raw, { flag: force ? 'w' : 'wx' });
  return {
    outPath, project: pack.project, variant: pack.variant, version: pack.version,
    flashMB: pack.flashMB, size: Buffer.byteLength(raw), sha256: digest
  };
}

async function main() {
  const { values } = parseArgs({ options: {
    build: { type: 'string' }, variant: { type: 'string' }, out: { type: 'string' },
    force: { type: 'boolean' }, help: { type: 'boolean' }
  } });
  if (values.help) return console.log(usage);
  if (!values.build || !values.variant || !values.out) throw new Error(usage);
  const result = await packFirmware({
    buildDir: values.build, variant: values.variant, outPath: values.out, force: values.force
  });
  console.log(JSON.stringify(result, null, 2));
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  main().catch(error => {
    console.error(error.message);
    process.exitCode = 1;
  });
}
