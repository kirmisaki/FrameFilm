// Run: node tools/ForFilm/tests/batch-orientation.test.cjs
// 验证 ForFilm 批量上传的横竖识别：横/竖图判定与 batchConvertImage 的旋转绘制一致。
const fs = require('node:fs');
const vm = require('node:vm');
const path = require('node:path');
const assert = require('node:assert/strict');

const draws = [];
let ctxCalls = null;

function fakeCtx() {
  const calls = { translate: [], rotate: [], drawImage: [] };
  ctxCalls = calls;
  return {
    fillStyle: '',
    save() {},
    restore() {},
    translate(x, y) { calls.translate.push([x, y]); },
    rotate(a) { calls.rotate.push(a); },
    fillRect() {},
    drawImage(...args) { calls.drawImage.push(args); },
    getImageData(x, y, w, h) {
      return { data: new Uint8ClampedArray(w * h * 4), width: w, height: h };
    },
    putImageData() {}
  };
}

const context = vm.createContext({
  console, Math, Uint8Array, Uint8ClampedArray, DataView, Promise, setTimeout, clearTimeout,
  document: {
    getElementById: () => null,
    querySelectorAll: () => [],
    querySelector: () => null,
    createElement: () => ({ width: 0, height: 0, getContext: () => fakeCtx() }),
    body: { appendChild() {}, removeChild() {} }
  },
  URL: { createObjectURL: () => 'blob:mock', revokeObjectURL() {} },
  Image: function () {},
  addEventListener() {},
  adjustContrast() {},
  decodeProcessedData: (d) => d,
  processImageData: (d) => new Uint8Array(context.getFilmFileTotalSize() - 32),
  atkinsonEnhancedQuantize: (d) => d,
  generateFilmHeader: () => new Uint8Array(32),
  formatFileSize: (n) => n + ' B',
  showMessage() {}
});
context.window = context;
context.getFilmFileTotalSize = () => 32 + 720 * 480 / 2;
for (const file of ['utils.js', 'batch.js']) {
  vm.runInContext(fs.readFileSync(path.join(__dirname, '../js', file), 'utf8'), context, { filename: file });
}

function convert(deviceType, width, height) {
  context.setDeviceType(deviceType);
  draws.length = 0;
  const img = { width, height };
  const file = context.batchConvertImage(img);
  assert.equal(file.length, context.getFilmFileTotalSize());
  return ctxCalls;
}

// 横屏设备（经典 600×400 / Pro / Ark/Ink 720×480）：竖图转 90°，横图与方图不转
context.setDeviceType('FRAMEFILM');
assert.equal(context.batchNeedsRotation(3000, 4000), true);
assert.equal(context.batchNeedsRotation(4000, 3000), false);
assert.equal(context.batchNeedsRotation(1000, 1000), false);
assert.equal(context.batchOrientationLabel(3000, 4000), '竖图');
assert.equal(context.batchOrientationLabel(4000, 3000), '横图');
assert.equal(context.batchOrientationLabel(1000, 1000), '');

let c = convert('FRAMEFILM', 3000, 4000);
assert.deepEqual(c.translate, [[0, 400]]);
assert.equal(c.rotate.length, 1);
assert.equal(Math.round(c.rotate[0] * 1000), Math.round(-Math.PI / 2 * 1000));
assert.equal(c.drawImage.length, 1);

c = convert('FRAMEFILM', 4000, 3000);
assert.deepEqual(c.translate, []);
assert.deepEqual(c.rotate, []);

// 竖屏设备（Max 1200×1600）：横图转 90°，竖图不转
context.setDeviceType('FRAMEFILMMAX');
assert.equal(context.batchNeedsRotation(4000, 3000), true);
assert.equal(context.batchNeedsRotation(3000, 4000), false);

c = convert('FRAMEFILMMAX', 4000, 3000);
assert.deepEqual(c.translate, [[0, 1600]]);
assert.equal(c.rotate.length, 1);

c = convert('FRAMEFILMMAX', 3000, 4000);
assert.deepEqual(c.translate, []);
assert.deepEqual(c.rotate, []);

// Ark / Ink（720×480）：与经典横向设备同一判定
context.setDeviceType('FRAMEFILMARK');
assert.equal(context.batchNeedsRotation(3000, 4000), true);
assert.equal(context.batchNeedsRotation(4000, 3000), false);
context.setDeviceType('FRAMEFILMINK');
assert.equal(context.batchNeedsRotation(3000, 4000), true);
assert.equal(context.batchNeedsRotation(4000, 3000), false);

console.log('PASS ForFilm batch orientation: labels and rotation for landscape/portrait/square on landscape and portrait devices.');
