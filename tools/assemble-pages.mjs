import { lstat, mkdir, readFile, readdir, realpath, unlink, writeFile } from 'node:fs/promises';
import { join, relative } from 'node:path';
import { pathToFileURL } from 'node:url';
import { parseArgs } from 'node:util';
import { parseBoardDefinition, parseCatalog, parsePackage, sha256 } from '../web/src/firmware.js';

const usage = `Usage: node tools/assemble-pages.mjs --boards <web/boards.json> --images <dir> --version <tag> --out <web/public> [--help]

Defaults: --boards web/boards.json --version dev --out web/public
Omit --images to publish the board list without release assets.`;

async function optionalFile(path) {
  try {
    return await readFile(path);
  } catch (error) {
    if (error.code !== 'ENOENT') throw error;
  }
}

export async function assemblePages({
  boardsPath = 'web/boards.json', imagesDir, version = 'dev', outDir = 'web/public'
}) {
  const definitions = JSON.parse(await readFile(boardsPath, 'utf8'));
  if (!Array.isArray(definitions) || !definitions.length) throw new Error('Expected a non-empty boards array');
  // Validate filenames before using them for any filesystem access.
  const boards = definitions.map(parseBoardDefinition);
  const names = new Set();
  const assets = new Map();
  for (const board of boards) {
    for (const name of [board.asset, board.mergedBin].filter(Boolean)) {
      if (names.has(name.toLowerCase())) throw new Error(`Duplicate asset: ${name}`);
      names.add(name.toLowerCase());
    }
    const bytes = imagesDir && await optionalFile(join(imagesDir, board.asset));
    if (!bytes) {
      board.available = false;
      board.unavailableReason = '当前版本未包含该目标固件';
      continue;
    }
    const pack = await parsePackage(bytes.toString('utf8'));
    if (pack.variant !== board.variant || pack.project !== board.project) {
      throw new Error(`${board.asset}: expected ${board.variant} (${board.project}), got ${pack.variant} (${pack.project})`);
    }
    assets.set(board.asset, bytes);
    Object.assign(board, {
      available: true, url: './firmware/' + board.asset, sha256: await sha256(bytes),
      size: bytes.length, firmwareVersion: pack.version || ''
    });
    const merged = board.mergedBin && await optionalFile(join(imagesDir, board.mergedBin));
    if (merged) {
      assets.set(board.mergedBin, merged);
      Object.assign(board, {
        mergedUrl: './firmware/' + board.mergedBin, mergedSha256: await sha256(merged),
        mergedSize: merged.length
      });
    }
  }
  const catalog = parseCatalog({
    format: 'pmfw-catalog-1', version, generatedAt: new Date().toISOString(), boards
  });
  // Replace old release files only after the complete release has passed validation.
  const target = join(outDir, 'firmware');
  await mkdir(target, { recursive: true });
  if ((await lstat(target)).isSymbolicLink()) throw new Error('Refusing to clear a linked firmware directory');
  if (imagesDir) {
    const source = await realpath(imagesDir).catch(error => {
      if (error.code !== 'ENOENT') throw error;
    });
    if (source && !relative(source, await realpath(target))) {
      throw new Error('The images and output firmware directories must be different');
    }
  }
  for (const entry of await readdir(target, { withFileTypes: true })) {
    if (!entry.isDirectory() && /(?:\.pmfw|-merged\.bin|^catalog\.json)$/i.test(entry.name)) {
      await unlink(join(target, entry.name));
    }
  }
  for (const [name, bytes] of assets) await writeFile(join(target, name), bytes, { flag: 'wx' });
  const catalogPath = join(target, 'catalog.json');
  await writeFile(catalogPath, JSON.stringify(catalog, null, 2) + '\n', { flag: 'wx' });
  return {
    catalog, catalogPath, availableCount: catalog.boards.filter(board => board.available).length,
    totalCount: catalog.boards.length
  };
}

async function main() {
  const { values } = parseArgs({ options: {
    boards: { type: 'string' }, images: { type: 'string' }, version: { type: 'string' },
    out: { type: 'string' }, help: { type: 'boolean' }
  } });
  if (values.help) return console.log(usage);
  const result = await assemblePages({
    boardsPath: values.boards, imagesDir: values.images, version: values.version, outDir: values.out
  });
  console.log(`${result.catalogPath}: ${result.availableCount}/${result.totalCount} targets available`);
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  main().catch(error => {
    console.error(error.message);
    process.exitCode = 1;
  });
}
