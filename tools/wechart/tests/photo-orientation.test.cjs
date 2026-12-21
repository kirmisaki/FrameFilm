// Run: node tools/wechart/tests/photo-orientation.test.cjs
// 验证小程序批量上传的横竖识别：loadImageToCanvas({autoRotate:true}) 按图片与画布方向
// 自动顺时针转 90°（与 ForFilm 经典设备预览及高级编辑「旋转 90°」方向一致），
// 并返回横竖状态与旋转角；未开启时保持旧行为。
const assert = require('node:assert/strict');

global.wx = {};
const pipeline = require('../miniprogram/utils/film-pipeline');

function approx(actual, expected, label) {
  assert.ok(Math.abs(actual - expected) < 1e-6, label + ': ' + actual + ' != ' + expected);
}

function load(canvasW, canvasH, imgW, imgH, fillMode, opts) {
  const calls = { translate: [], rotate: [], drawImage: [] };
  const ctx = {
    imageSmoothingEnabled: false,
    clearRect() {},
    fillRect() {},
    save() {},
    restore() {},
    translate(x, y) { calls.translate.push([x, y]); },
    rotate(a) { calls.rotate.push(a); },
    drawImage(...args) { calls.drawImage.push(args); }
  };
  const canvas = {
    width: canvasW,
    height: canvasH,
    getContext() { return ctx; },
    createImage() {
      const img = { width: 0, height: 0, onload: null, onerror: null };
      Object.defineProperty(img, 'src', {
        set() {
          img.width = imgW;
          img.height = imgH;
          setTimeout(function () { if (img.onload) img.onload(); }, 0);
        }
      });
      return img;
    }
  };
  return pipeline.loadImageToCanvas('mock://photo', canvas, fillMode, opts).then(function (info) {
    return { info, calls };
  });
}

function assertRotated(result, translateX, dx, dy, dw, dh, label) {
  assert.deepEqual(result.calls.translate, [[translateX, 0]], label + ': translate');
  assert.equal(result.calls.rotate.length, 1, label + ': rotate once');
  approx(result.calls.rotate[0], Math.PI / 2, label + ': rotate +90deg');
  assert.equal(result.calls.drawImage.length, 1, label + ': draw once');
  const [, x, y, w, h] = result.calls.drawImage[0];
  approx(x, dx, label + ': x');
  approx(y, dy, label + ': y');
  approx(w, dw, label + ': draw width');
  approx(h, dh, label + ': draw height');
}

function assertNotRotated(result, dx, dy, dw, dh, label) {
  assert.deepEqual(result.calls.translate, [], label + ': no translate');
  assert.deepEqual(result.calls.rotate, [], label + ': no rotate');
  const [, x, y, w, h] = result.calls.drawImage[0];
  approx(x, dx, label + ': x');
  approx(y, dy, label + ': y');
  approx(w, dw, label + ': draw width');
  approx(h, dh, label + ': draw height');
}

(async () => {
  // 纯判定：横图/竖图/方图，以及与画布方向是否一致
  assert.equal(pipeline.imageOrientation(4000, 3000), 'landscape');
  assert.equal(pipeline.imageOrientation(3000, 4000), 'portrait');
  assert.equal(pipeline.imageOrientation(1000, 1000), 'square');
  assert.equal(pipeline.imageOrientation(0, 0), 'square');
  assert.equal(pipeline.needsRotation(4000, 3000, 480, 720), true);   // 竖屏画布 + 横图 → 转
  assert.equal(pipeline.needsRotation(3000, 4000, 480, 720), false);  // 竖屏画布 + 竖图 → 不转
  assert.equal(pipeline.needsRotation(3000, 4000, 720, 480), true);   // 横屏画布 + 竖图 → 转
  assert.equal(pipeline.needsRotation(4000, 3000, 720, 480), false);  // 横屏画布 + 横图 → 不转
  assert.equal(pipeline.needsRotation(1000, 1000, 480, 720), false);  // 方图 → 不转

  // 竖屏画布（小程序各机型画布均是竖屏）+ 横图：顺时针转 90° 后按 cover 铺满
  let r = await load(480, 720, 4000, 3000, 'cover', { autoRotate: true });
  assert.equal(r.info.rotation, 90);
  assert.equal(r.info.orientation, 'landscape');
  assertRotated(r, 480, 0, -30, 720, 540, 'portrait canvas + landscape');

  // 竖屏画布 + 竖图：直接 cover，不旋转
  r = await load(480, 720, 3000, 4000, 'cover', { autoRotate: true });
  assert.equal(r.info.rotation, 0);
  assert.equal(r.info.orientation, 'portrait');
  assertNotRotated(r, -30, 0, 540, 720, 'portrait canvas + portrait');

  // 横屏画布 + 竖图（横屏设备）：同样自动旋转
  r = await load(720, 480, 3000, 4000, 'cover', { autoRotate: true });
  assert.equal(r.info.rotation, 90);
  assert.equal(r.info.orientation, 'portrait');
  assertRotated(r, 720, -30, 0, 540, 720, 'landscape canvas + portrait');

  // 方图不旋转
  r = await load(480, 720, 1000, 1000, 'cover', { autoRotate: true });
  assert.equal(r.info.rotation, 0);
  assert.equal(r.info.orientation, 'square');
  assertNotRotated(r, -120, 0, 720, 720, 'square');

  // contain 模式在旋转后按长边适配，整张不裁切
  r = await load(480, 720, 4000, 3000, 'contain', { autoRotate: true });
  assertRotated(r, 480, 40, 0, 640, 480, 'contain after rotate');

  // 不开启 autoRotate 时保持旧行为：横图仍直接 cover 裁成竖条
  r = await load(480, 720, 4000, 3000, 'cover');
  assert.equal(r.info.rotation, 0);
  assertNotRotated(r, -240, 0, 960, 720, 'legacy no autoRotate');

  console.log('PASS mini program batch photo orientation: detection, rotation, cover/contain and legacy compatibility.');
})().catch(function (err) {
  console.error(err);
  process.exitCode = 1;
});
