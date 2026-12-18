import assert from 'node:assert/strict';
import { mkdir, mkdtemp, readFile, readdir, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';
import { fileURLToPath } from 'node:url';
import md5 from 'js-md5';
import { inspect, maxSize, parseCatalog, parsePackage, sha256, variants, writePlan } from '../src/firmware.js';
import { flashSegments } from '../src/flash-panel.js';
import { backupFlash, compareTables, decodeTable, eraseFlash, planFlashWrites, readTable } from '../src/flash-device.js';
import { packFirmware } from '../../tools/pack-firmware.mjs';
import { assemblePages } from '../../tools/assemble-pages.mjs';

function makeTable(legacy) {
  const data = Buffer.alloc(0xc00, 255);
  const entries = legacy
    ? [[1,2,0x9000,0x5000,'nvs'],[1,0,0xe000,0x2000,'otadata'],[0,16,0x10000,0x300000,'app0'],
       [1,130,0x310000,0xe0000,'spiffs'],[1,3,0x3f0000,0x10000,'coredump']]
    : [[1,2,0x9000,0x6000,'nvs'],[1,1,0xf000,0x1000,'phy_init'],[0,0,0x10000,0x300000,'factory']];
  entries.forEach(([type,sub,start,len,name], i) => {
    const p = i * 32;
    data.fill(0,p,p+32);
    data.writeUInt16LE(0x50aa,p);
    data[p+2] = type;
    data[p+3] = sub;
    data.writeUInt32LE(start,p+4);
    data.writeUInt32LE(len,p+8);
    data.write(name,p+12);
  });
  const end = entries.length * 32;
  data.writeUInt16LE(0xebeb,end);
  data.set(md5.array(data.subarray(0,end)),end+16);
  return data;
}
async function makeImage(project) {
  const image = Buffer.alloc(256);
  image[0] = 0xe9;
  image[3] = 0x2f;
  image[12] = 5;
  image[23] = 1;
  if (project) {
    image.writeUInt32LE(0xabcd5432,32);
    image.write('v1.2.3',48);
    image.write(project,80);
  }
  image.write(await sha256(image.subarray(0,-32)),224,'hex');
  return image;
}
const boot = await makeImage();
const table = makeTable(false);
const app = await makeImage('power_sample');
const remote = await makeImage('power_meter_remote');
async function makePackage(variant, application) {
  const files = await Promise.all([boot, table, application].map(async (b,i) => ({
    address:[0,0x8000,0x10000][i], data:b.toString('base64'), sha256:await sha256(b)
  })));
  return {format:'pmfw-1',variant,chip:'esp32c3',flashMB:4,files};
}
const raw = await makePackage('normal', app);
const pack = await parsePackage(JSON.stringify(raw));
function device(current = table) {
  return {
    chip:{CHIP_NAME:'ESP32-C3'}, IS_STUB:true,
    getSecurityInfo:async () => ({chipId:5, flashCryptCnt:0,parsedFlags:{}}),
    detectFlashSize:async () => '4MB',
    readFlash:async () => current,
    flashMd5sum:async address => md5(address === 0 ? boot : current)
  };
}

test('package rejects chip, variant, address, segment order and digest errors', async () => {
  for (const change of [
    p => p.chip = 'esp32', p => p.variant = 'unknown', p => p.files[1].address = 0x9000,
    p => p.files.reverse(), p => p.files[2].sha256 = 'bad', p => p.files.pop()
  ]) {
    const bad = structuredClone(raw);
    change(bad);
    await assert.rejects(parsePackage(JSON.stringify(bad)));
  }
});
test('matching bootloader and table only update factory app', async () => {
  const plan = await inspect(device(),pack);
  assert.deepEqual(plan.files.map(f=>f.address),[0x10000]);
});
test('blank layout requires explicit install, bootloader change permits disjoint upgrade writes', async () => {
  const changed = device();
  changed.flashMd5sum = async a => a === 0 ? 'other' : md5(table);
  const blank = device(Buffer.alloc(0xc00,255));
  await assert.rejects(planFlashWrites(blank, pack), /首次安装/);
  for (const loader of [blank, changed]) {
    const plan = await planFlashWrites(loader,pack,loader === blank ? 'install' : 'upgrade');
    assert.equal(!!plan.erase, loader === blank);
    assert.deepEqual(plan.files.map(f=>f.address),[0,0x8000,0x10000]);
    loader.writeFlash = async opts => {
      assert.equal(opts.eraseAll,false);
      assert.equal(opts.flashSize,'keep');
      assert.equal(opts.calculateMD5Hash(opts.fileArray[2].data),md5(app));
      opts.reportProgress(2,100,100);
    };
    let value;
    await writePlan(loader,plan,n=>value=n);
    assert.equal(value,99);
  }
});
test('reject foreign layouts, wrong chip, encryption and capacity mismatch', async () => {
  await assert.rejects(inspect(device(Buffer.alloc(0xc00)),pack));
  await assert.rejects(inspect({...device(), chip:{CHIP_NAME:'ESP32'}},pack));
  await assert.rejects(inspect({...device(), getSecurityInfo:async()=>({chipId:5,parsedFlags:{},flashCryptCnt:1})},pack));
  await assert.rejects(inspect({...device(), detectFlashSize:async()=> '2MB'},pack));
  for (const variant of ['normal', 'pro', 'dev']) {
    await assert.rejects(inspect(device(makeTable(true)),{...pack, variant}));
  }
});
test('write failure propagates to the caller', async () => {
  const loader = device();
  loader.writeFlash = async () => { throw new Error('disconnect'); };
  await assert.rejects(writePlan(loader,await inspect(loader,pack),()=>{}),/disconnect/);
});

test('reject incompatible package header and corrupt components with recomputed outer hash', async () => {
  for (const change of [{format:'pmfw-2'}, {flashMB:8}, {variant:'constructor'}]) {
    await assert.rejects(parsePackage(JSON.stringify({...raw, ...change})))
  }
  for (const [index, bytes, pattern] of [
    [1, makeTable(true), /布局/],
    [1, table.subarray(0, 128), /长度/],
    [1, Buffer.from(table).fill(0,112,128), /分区表校验/],
    [2, Buffer.from(app).fill(0,224), /内部摘要/],
    [0, Buffer.from(boot).fill(0,0,1), /格式/],
  ]) {
    const bad = structuredClone(raw)
    Object.assign(bad.files[index], {data: bytes.toString('base64'), sha256: await sha256(bytes)})
    await assert.rejects(parsePackage(JSON.stringify(bad)), pattern)
  }
})
test('reject secure boot, restricted download and missing stub', async () => {
  await assert.rejects(inspect({...device(), IS_STUB:false}, pack))
  for (const key of ['SECURE_BOOT_EN', 'SECURE_DOWNLOAD_ENABLE']) {
    const getSecurityInfo = async () => ({chipId:5, flashCryptCnt:0, parsedFlags:{[key]:true}})
    await assert.rejects(inspect({...device(), getSecurityInfo}, pack))
  }
})

test('a valid ESP app image must fit entirely inside the factory partition', async () => {
  const image = Buffer.alloc(0x300000 + 16)
  app.copy(image, 0, 0, 224)
  image.write(await sha256(image.subarray(0, -32)), image.length - 32, 'hex')
  const bad = structuredClone(raw)
  Object.assign(bad.files[2], {data: image.toString('base64'), sha256: await sha256(image)})
  await assert.rejects(parsePackage(JSON.stringify(bad)), /超过 factory 分区/)
})

const boardsPath = fileURLToPath(new URL('../boards.json', import.meta.url));
const boards = JSON.parse(await readFile(boardsPath, 'utf8'));

test('both remote variants pass package and device checks, and projects cannot be interchanged', async () => {
  for (const variant of ['remote-portable', 'remote-estop']) {
    const parsed = await parsePackage(JSON.stringify(await makePackage(variant, remote)));
    assert.equal(parsed.project, 'power_meter_remote');
    assert.equal(parsed.variant, variant);
    assert.equal(parsed.version, 'v1.2.3');
    assert.deepEqual((await inspect(device(), parsed)).files, [parsed.files[2]]);
    await assert.rejects(parsePackage(JSON.stringify(await makePackage(variant, app))), /项目名与板型/);
  }
  for (const variant of ['normal', 'pro', 'dev']) {
    assert.equal((await parsePackage(JSON.stringify({...raw, variant}))).project, 'power_sample');
    await assert.rejects(parsePackage(JSON.stringify(await makePackage(variant, remote))), /项目名与板型/);
  }
});

test('flash panel requires matching readback and verifies each segment before reporting completion', async () => {
  const blank = Buffer.alloc(table.length, 255);
  for (const readback of [blank, table.subarray(1), Buffer.alloc(table.length)]) {
    await assert.rejects(planFlashWrites({...device(), readFlash: async () => readback}, pack), /读回/);
  }
  const loader = {...device(blank), readFlash: async () => blank};
  const plan = await planFlashWrites(loader, pack, 'install');
  const verified = [], progress = [];
  let erases = 0;
  loader.eraseFlash = async () => { erases++ };
  loader.flashMd5sum = async () => md5(Buffer.alloc(0x400000, 255));
  loader.writeFlash = async options => {
    assert.equal(erases, 1);
    assert.equal(options.eraseAll, false);
    assert.equal(options.fileArray.length, 1);
    const [file] = options.fileArray;
    assert.equal(options.calculateMD5Hash(file.data), md5(file.data));
    options.reportProgress(0, 1, 1);
    verified.push(file.address);
  };
  await flashSegments(loader, plan, (file, percent, total) => {
    assert.equal(verified.includes(file.address), percent === 100);
    progress.push(total);
  });
  assert.deepEqual(verified, [0, 0x8000, 0x10000]);
  assert.deepEqual(progress, [...progress].sort((a,b) => a-b));
  assert.equal(progress.at(-1), 100);
  loader.flashMd5sum = async () => 'not erased';
  await assert.rejects(flashSegments(loader, plan, () => assert.fail()), /全片擦除校验失败/);
  loader.writeFlash = async () => { throw new Error('MD5 mismatch'); };
  await assert.rejects(flashSegments(loader, await planFlashWrites(device(), pack), () => assert.fail()), /MD5/);
  assert.equal(erases, 2);
});

test('display and compare legacy, blank and damaged tables without permitting normal upgrade', async () => {
  const legacy = makeTable(true)
  const current = decodeTable(await readTable(device(legacy)))
  const target = decodeTable(table)
  assert.equal(current.state, 'valid')
  assert.deepEqual(current.entries[0], {name:'nvs', address:0x9000, size:0x5000, type:1, subtype:2, flags:0})
  assert.deepEqual(compareTables(current, target).map(row => [row.name, row.change]), [
    ['nvs','变化'], ['otadata','移除'], ['app0','移除'], ['spiffs','移除'], ['coredump','移除'],
    ['phy_init','新增'], ['factory','新增']
  ])
  for (const key of ['address', 'flags', 'type', 'subtype']) {
    const changed = structuredClone(target)
    changed.entries[0][key]++
    assert.deepEqual(compareTables(changed, target).map(row => row.change), ['变化','相同','相同'])
  }
  assert.equal(decodeTable(Buffer.alloc(table.length, 255)).state, 'blank')
  assert.equal(decodeTable(Buffer.from(table).fill(255, 96)).state, 'unchecked')
  const corrupt = Buffer.from(table).fill(0, 112, 128)
  assert.equal(decodeTable(corrupt).state, 'invalid')
  for (const bytes of [legacy, corrupt, Buffer.alloc(table.length)]) {
    await assert.rejects(planFlashWrites(device(bytes), pack, 'upgrade'), /分区表/)
    const plan = await planFlashWrites(device(bytes), pack, 'install')
    assert.equal(plan.erase, true)
    assert.deepEqual(plan.files, pack.files)
  }
})

test('full backup covers history and requires the correct length and hash', async () => {
  const flash = Buffer.alloc(0x400000)
  flash[flash.length - 1] = 0xaa
  let next = 0
  const loader = {...device(), readFlash: async (start, size, report) => {
    assert.equal(start, next)
    next += size
    report(null, size, size)
    return flash.subarray(start, next)
  }, flashMd5sum: async (addr, size) => {
    assert.deepEqual([addr, size], [0, flash.length])
    return md5(flash)
  }}
  const progress = []
  const bytes = await backupFlash(loader, p => progress.push(p))
  assert.equal(Buffer.compare(bytes, flash), 0)
  assert.equal(progress.at(-1), 100)
  assert.ok(progress.slice(0, -1).every(p => p < 100))
  next = 0
  await assert.rejects(backupFlash({...loader, flashMd5sum: async () => 'bad'}, () => {}), /校验/)
  await assert.rejects(backupFlash(device(), () => {}), /长度/)
})

test('unsafe devices cannot be installed, backed up or erased, and full erase is verified', async () => {
  let erases = 0
  const loader = {...device(), eraseFlash: async () => erases++}
  for (const override of [{IS_STUB:false}, {chip:{CHIP_NAME:'ESP32'}}, {detectFlashSize:async () => '8MB'},
    {getSecurityInfo:async () => ({chipId:5, flashCryptCnt:1, parsedFlags:{}})}]) {
    const unsafe = {...loader, ...override}
    await assert.rejects(eraseFlash(unsafe))
    await assert.rejects(backupFlash(unsafe, () => {}))
    await assert.rejects(planFlashWrites(unsafe, pack, 'install'))
  }
  assert.equal(erases, 0)
  await assert.rejects(eraseFlash(loader), /校验/)
  loader.flashMd5sum = async (addr, length) => {
    assert.deepEqual([addr, length], [0, 0x400000])
    return md5(Buffer.alloc(length, 255))
  }
  await eraseFlash(loader)
  assert.equal(erases, 2)
})

const catalogBoard = {
  ...boards[0], available: true, url: './firmware/' + boards[0].asset,
  sha256: 'a'.repeat(64), size: 1200, firmwareVersion: 'v1.2.3',
  mergedUrl: './firmware/' + boards[0].mergedBin, mergedSha256: 'b'.repeat(64), mergedSize: 500
};
const catalog = {
  format: 'pmfw-catalog-1', version: 'v1', generatedAt: '2026-01-01T00:00:00Z', boards: [catalogBoard]
};

test('catalog accepts JSON or objects, keeps only known fields and validates all download metadata', () => {
  assert.deepEqual(parseCatalog(JSON.stringify(catalog)), catalog);
  assert.deepEqual(parseCatalog({...catalog, extra: true, boards: [{...catalogBoard, extra: 1}]}), catalog);
  for (const change of [
    {format: 'other'}, {version: 1}, {generatedAt: null}, {boards: {}}, {boards: [catalogBoard, catalogBoard]}
  ]) assert.throws(() => parseCatalog({...catalog, ...change}));
  for (const change of [
    {id: ''}, {variant: 'constructor'}, {variant: 'unknown'}, {project: 'power_meter_remote'},
    {chip: 'ESP32'}, {name: ' '}, {badge: null}, {description: 5}, {bootNote: ''}, {available: 1},
    {asset: '../x.pmfw'}, {asset: 'dir/x.pmfw'}, {asset: 'dir\\x.pmfw'}, {asset: 'x.bin'},
    {url: '../x.pmfw'}, {url: './firmware/../x.pmfw'}, {url: './firmware/%2e%2e/x.pmfw'},
    {url: 'https://example.com/x.pmfw'}, {sha256: 'bad'}, {sha256: 'A'.repeat(64)},
    {size: 0}, {size: maxSize + 1}, {size: 1.5}, {firmwareVersion: null},
    {mergedUrl: './firmware/../x.bin'}, {mergedSha256: 'bad'}, {mergedSize: undefined}, {mergedSize: -1}
  ]) assert.throws(() => parseCatalog({...catalog, boards: [{...catalogBoard, ...change}]}), JSON.stringify(change));
});

async function tempDir(t) {
  const dir = await mkdtemp(join(tmpdir(), 'wp4-'));
  t.after(() => rm(dir, {recursive: true, force: true}));
  return dir;
}

async function makeBuild(buildDir, application) {
  const args = {flash_files: {}};
  await mkdir(buildDir, {recursive: true});
  for (const [name, offset, bytes] of [
    ['bootloader', '0x0', boot], ['partition-table', '0x8000', table], ['app', '0x10000', application]
  ]) {
    const file = name + '.bin';
    args[name] = {file, offset, encrypted: 'false'};
    args.flash_files[offset] = file;
    await writeFile(join(buildDir, file), bytes);
  }
  await writeFile(join(buildDir, 'flasher_args.json'), JSON.stringify(args));
  return args;
}

async function packBoard(dir, board) {
  const buildDir = join(dir, board.variant);
  const outPath = join(dir, 'images', board.asset);
  await makeBuild(buildDir, board.project === 'power_sample' ? app : remote);
  return packFirmware({buildDir, variant: board.variant, outPath});
}

test('packFirmware validates all four official builds and returns exact file metadata', async t => {
  const dir = await tempDir(t);
  assert.deepEqual(boards.map(b => b.variant), ['normal', 'pro', 'remote-portable', 'remote-estop']);
  for (const board of boards) {
    assert.equal(board.name, variants[board.variant]);
    const result = await packBoard(dir, board);
    const bytes = await readFile(result.outPath);
    const parsed = await parsePackage(bytes.toString());
    assert.equal(parsed.project, board.project);
    assert.equal(parsed.variant, board.variant);
    assert.deepEqual(result, {
      outPath: join(dir, 'images', board.asset), project: board.project, variant: board.variant,
      version: 'v1.2.3', flashMB: 4, size: bytes.length, sha256: await sha256(bytes)
    });
  }
});

test('packFirmware refuses overwrite without force and validates before replacing a file', async t => {
  const dir = await tempDir(t);
  const outPath = join(dir, 'test.pmfw');
  const options = {buildDir: dir, variant: 'normal', outPath};
  await makeBuild(dir, app);
  await writeFile(outPath, 'original');
  await assert.rejects(packFirmware(options), {code: 'EEXIST'});
  assert.equal(await readFile(outPath, 'utf8'), 'original');
  await packFirmware({...options, force: true});
  const saved = await readFile(outPath, 'utf8');
  assert.equal((await parsePackage(saved)).variant, 'normal');
  await assert.rejects(packFirmware({...options, variant: 'remote-estop', force: true}), /项目名与板型/);
  await makeBuild(dir, remote);
  await assert.rejects(packFirmware({...options, force: true}), /项目名与板型/);
  assert.equal(await readFile(outPath, 'utf8'), saved);
});

test('packFirmware rejects unknown variants, wrong extensions and unsafe flash arguments', async t => {
  const dir = await tempDir(t);
  const options = {buildDir: dir, variant: 'pro', outPath: join(dir, 'test.pmfw')};
  const args = await makeBuild(dir, app);
  await assert.rejects(packFirmware({...options, variant: 'constructor'}), /variant/);
  await assert.rejects(packFirmware({...options, outPath: join(dir, 'wrong.bin')}), /pmfw/);
  for (const change of [
    a => a.flash_files['0x9000'] = 'extra.bin', a => a.bootloader.encrypted = 'true',
    a => a['partition-table'].encrypted = true, a => delete a.app.encrypted,
    a => a.app.offset = '0x11000', a => a.flash_files['0x0'] = 'app.bin'
  ]) {
    const bad = structuredClone(args);
    change(bad);
    await writeFile(join(dir, 'flasher_args.json'), JSON.stringify(bad));
    await assert.rejects(packFirmware(options), /flasher_args/);
  }
  assert.ok(!(await readdir(dir)).includes('test.pmfw'));
});

test('assemblePages publishes four packages with matching merged binaries and hashes', async t => {
  const dir = await tempDir(t);
  const imagesDir = join(dir, 'images'), outDir = join(dir, 'public');
  for (const board of boards) {
    await packBoard(dir, board);
    await writeFile(join(imagesDir, board.mergedBin), Buffer.from([0xff, 0, ...Buffer.from(board.id)]));
  }
  const result = await assemblePages({boardsPath, imagesDir, outDir, version: 'v1.2.3'});
  assert.equal(result.availableCount, 4);
  assert.equal(result.totalCount, 4);
  assert.equal(result.catalogPath, join(outDir, 'firmware', 'catalog.json'));
  const published = parseCatalog(await readFile(result.catalogPath, 'utf8'));
  assert.deepEqual(published, result.catalog);
  assert.equal(published.version, 'v1.2.3');
  assert.equal(new Date(published.generatedAt).toISOString(), published.generatedAt);
  for (const [i, board] of published.boards.entries()) {
    assert.equal(board.id, boards[i].id);
    assert.equal(board.available, true);
    assert.equal(board.firmwareVersion, 'v1.2.3');
    for (const [name, url, digest, size] of [
      [boards[i].asset, board.url, board.sha256, board.size],
      [boards[i].mergedBin, board.mergedUrl, board.mergedSha256, board.mergedSize]
    ]) {
      assert.equal(url, './firmware/' + name);
      const bytes = await readFile(join(outDir, url));
      assert.deepEqual(bytes, await readFile(join(imagesDir, name)));
      assert.equal(digest, await sha256(bytes));
      assert.equal(size, bytes.length);
    }
  }
});

test('partial and empty releases remove stale assets while keeping unrelated files', async t => {
  const dir = await tempDir(t);
  const imagesDir = join(dir, 'images'), outDir = join(dir, 'public');
  const output = join(outDir, 'firmware');
  await mkdir(output, {recursive: true});
  for (const name of ['old.pmfw', 'old-merged.bin', 'catalog.json', 'keep.bin']) {
    await writeFile(join(output, name), 'old');
  }
  for (const board of [boards[1], boards[3]]) await packBoard(dir, board);
  await writeFile(join(imagesDir, boards[0].mergedBin), 'orphaned');
  const partial = await assemblePages({boardsPath, imagesDir, outDir});
  assert.equal(partial.availableCount, 2);
  assert.deepEqual(partial.catalog.boards.map(b => b.available), [false, true, false, true]);
  assert.deepEqual((await readdir(output)).sort(), ['catalog.json', 'keep.bin', boards[1].asset, boards[3].asset].sort());
  for (const board of partial.catalog.boards) {
    assert.equal(board.mergedUrl, undefined);
    if (!board.available) {
      assert.equal(board.unavailableReason, '当前版本未包含该目标固件');
      assert.equal(board.url, undefined);
    }
  }
  await mkdir(join(dir, 'empty'));
  for (const source of [join(dir, 'empty'), join(dir, 'missing'), undefined]) {
    const result = await assemblePages({boardsPath, imagesDir: source, outDir});
    assert.equal(result.availableCount, 0);
    assert.equal(result.totalCount, 4);
    assert.equal(result.catalog.version, 'dev');
    assert.ok(result.catalog.boards.every(b => !b.available && b.unavailableReason));
    assert.deepEqual(parseCatalog(await readFile(result.catalogPath, 'utf8')), result.catalog);
    assert.deepEqual((await readdir(output)).sort(), ['catalog.json', 'keep.bin']);
  }
});

test('assemblePages rejects misnamed packages and unsafe manifests before replacing a catalog', async t => {
  const dir = await tempDir(t);
  const imagesDir = join(dir, 'images'), outDir = join(dir, 'public');
  const options = {boardsPath, imagesDir, outDir};
  const previous = await assemblePages(options);
  for (const board of [boards[3], boards[1]]) {
    const {outPath} = await packBoard(dir, board);
    await writeFile(join(imagesDir, boards[0].asset), await readFile(outPath));
    await assert.rejects(assemblePages(options), /power-sample-normal\.pmfw: expected normal.*got (remote-estop|pro)/);
  }
  const path = join(dir, 'bad.json');
  for (const invalid of [{}, [], [{...boards[0], mergedBin: '../evil-merged.bin'}],
    [{...boards[0], asset: '../evil.pmfw'}], [{...boards[0], project: 'other'}]]) {
    await writeFile(path, JSON.stringify(invalid));
    await assert.rejects(assemblePages({...options, boardsPath: path}));
  }
  assert.deepEqual(parseCatalog(await readFile(previous.catalogPath, 'utf8')), previous.catalog);
});
