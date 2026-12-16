// Run: node tools/wechart/tests/zlib-upload.test.cjs
// 验证小程序上传入口在设备宣告 0x59 bit17 时发送 5 字节 FILE_LEN + zlib 流，
// 未宣告时回落原始 4 字节 FILE_LEN；并用 Node zlib 校验压缩流可被固件 inflate 还原。
const assert = require('node:assert/strict');
const zlib = require('node:zlib');

const sent = [];
let notifyValue = null;

global.wx = {
  getSystemInfoSync: () => ({ platform: 'android' }),
  onBLECharacteristicValueChange: (cb) => { notifyValue = cb; },
  writeBLECharacteristicValue: (opts) => {
    const pkt = new Uint8Array(opts.value);
    sent.push(pkt);
    setTimeout(() => {
      if (opts.success) opts.success();
      // 0x42 屏障：模拟设备立即回包放行
      if (pkt[1] === 0x42 && notifyValue) {
        const resp = new Uint8Array([0x55, 0x42, 0x00, 0x97]);
        notifyValue({ deviceId: 'dev1', value: resp });
      }
    }, 0);
  }
};

const U = require('../miniprogram/utils/ble-utils');
const ble = require('../miniprogram/platform/ble');
const store = require('../miniprogram/platform/store');
ble.init();
store.patch({
  connected: true,
  deviceId: 'dev1',
  serviceId: 'svc1',
  characteristicId: 'chr1',
  model: 'FRAMEFILM'
});

const film = new Uint8Array(32 + 720 * 480 / 2);
for (let i = 0; i < 32; i++) film[i] = i;
for (let i = 32; i < film.length; i++) film[i] = ((i >> 1) & 0x0f) | (((i >> 1) + 1) & 0x0f) << 4;

function parseSent(list) {
  const start = list[0];
  const name = list[1];
  const len = list[2];
  const stop = list[list.length - 1];
  const data = [];
  for (let i = 3; i < list.length - 1; i++) {
    if (list[i][1] === 0x02) data.push(list[i].subarray(3, list[i].length - 1));
  }
  return { start, name, len, stop, data };
}

function concat(chunks) {
  const total = chunks.reduce((n, c) => n + c.length, 0);
  const out = new Uint8Array(total);
  let off = 0;
  for (const c of chunks) { out.set(c, off); off += c.length; }
  return out;
}

(async () => {
  // 1) 支持压缩：0x59 bit17 置位
  store.patch({ capsSupported: true, capsFlags: U.BLE_CAPS_FLAG_ZLIB_UPLOAD });
  sent.length = 0;
  await ble.uploadFilm(film, 'test.film', () => {});
  let p = parseSent(sent);
  assert.equal(p.start[1], 0x03);
  assert.equal(p.name[1], 0x00);
  assert.equal(p.len[1], 0x01);
  assert.equal(p.len[2], 5, 'FILE_LEN 应为 5 字节');
  assert.equal(p.len.length, 9);
  assert.equal(p.len[7], 0x5A, '压缩标记应为 0x5A');
  const wireLen = ((p.len[3] << 24) | (p.len[4] << 16) | (p.len[5] << 8) | p.len[6]) >>> 0;
  const wire = concat(p.data);
  assert.equal(wire.length, wireLen);
  assert.ok(wireLen < film.length, '测试数据应可压缩');
  const restored = zlib.inflateSync(Buffer.from(wire));
  assert.equal(restored.length, film.length, '解压长度应与原始 film 一致');
  assert.ok(Buffer.from(film).equals(restored), '解压内容应与原始 film 完全一致');
  assert.equal(p.stop[1], 0x04);

  // 2) 设备不支持 bit17：回落 4 字节 FILE_LEN + 原始数据
  store.patch({ capsSupported: true, capsFlags: 0 });
  sent.length = 0;
  await ble.uploadFilm(film, 'test.film', () => {});
  p = parseSent(sent);
  assert.equal(p.len[2], 4, '回落时 FILE_LEN 应为 4 字节');
  assert.equal(p.len.length, 8);
  const rawLen = ((p.len[3] << 24) | (p.len[4] << 16) | (p.len[5] << 8) | p.len[6]) >>> 0;
  assert.equal(rawLen, film.length);
  assert.ok(concat(p.data).length === film.length, '回落时应发送原始数据');

  // 3) 未收到能力位：同样回落原始格式
  store.patch({ capsSupported: false, capsFlags: U.BLE_CAPS_FLAG_ZLIB_UPLOAD });
  sent.length = 0;
  await ble.uploadFilm(film, 'test.film', () => {});
  p = parseSent(sent);
  assert.equal(p.len[2], 4);

  // 4) 不可压缩数据：即使设备支持也回落原始格式
  store.patch({ capsSupported: true, capsFlags: U.BLE_CAPS_FLAG_ZLIB_UPLOAD });
  const noisy = new Uint8Array(4096);
  for (let i = 0; i < noisy.length; i++) noisy[i] = (Math.random() * 256) | 0;
  sent.length = 0;
  await ble.uploadFilm(noisy, 'noisy.film', () => {});
  p = parseSent(sent);
  assert.equal(p.len[2], 4, '压缩无收益时应回落 4 字节');

  console.log('zlib-upload.test: OK');
})().catch((e) => { console.error(e); process.exit(1); });
