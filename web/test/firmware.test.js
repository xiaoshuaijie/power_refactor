import assert from 'node:assert/strict';
import test from 'node:test';
import md5 from 'js-md5';
import { inspect, parsePackage, sha256, writePlan } from '../src/firmware.js';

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
async function makeImage(app) {
  const image = Buffer.alloc(256);
  image[0] = 0xe9;
  image[3] = 0x2f;
  image[12] = 5;
  image[23] = 1;
  if (app) {
    image.writeUInt32LE(0xabcd5432,32);
    image.write('power_sample',80);
  }
  image.write(await sha256(image.subarray(0,-32)),224,'hex');
  return image;
}
const boot = await makeImage(false);
const table = makeTable(false);
const app = await makeImage(true);
const files = await Promise.all([boot, table, app].map(async (b,i) => ({
  address:[0,0x8000,0x10000][i], data:b.toString('base64'), sha256:await sha256(b)
})));
const raw = {format:'pmfw-1',variant:'normal',chip:'esp32c3',flashMB:4,files};
const pack = await parsePackage(JSON.stringify(raw));
function device(current = table) {
  return {
    chip:{CHIP_NAME:'ESP32-C3'}, IS_STUB:true,
    getSecurityInfo:async () => ({chipId:5, flashCryptCnt:0,parsedFlags:{}}),
    detectFlashSize:async () => '4MB',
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
test('blank layout and bootloader change use three disjoint writes', async () => {
  const changed = device();
  changed.flashMd5sum = async a => a === 0 ? 'other' : md5(table);
  for (const loader of [device(Buffer.alloc(0xc00,255)), changed]) {
    const plan = await inspect(loader,pack);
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
