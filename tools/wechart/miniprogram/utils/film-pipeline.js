// 统一渲染管线：画布/图片 -> v1 4bpp film 文件
const filmUtils = require('./film-utils');
const sourcefit = require('./sourcefit');

function buildFromImageData(imageData, opts) {
  const options = opts || {};
  const type = options.ditherType || 'floydSteinberg';
  const strength = options.strength == null ? 1 : options.strength;
  const ditherEnabled = options.ditherEnabled !== false;
  const isSZ = type === 'szEnhanced';

  if (!isSZ) {
    if (options.contrast && options.contrast !== 1) {
      filmUtils.adjustContrast(imageData, options.contrast);
    }
    if (options.saturation && options.saturation !== 1) {
      filmUtils.adjustSaturation(imageData, options.saturation);
    }
    if (type !== 'atkinsonSzCalib' && (options.rangeFit || options.warmChroma)) {
      sourcefit.apply(imageData, options.rangeFit, options.warmChroma, sourcefit.profiles.native6);
    }
  }

  const processed = ditherEnabled
    ? filmUtils.applyDitherByType(imageData, type, strength)
    : imageData;

  const pixelData = filmUtils.processImageData(processed);
  const header = filmUtils.generateFilmHeader();
  const fileData = new Uint8Array(header.length + pixelData.length);
  fileData.set(header, 0);
  fileData.set(pixelData, header.length);

  const cfg = filmUtils.getDeviceConfig();
  const preview = filmUtils.decodeProcessedData(pixelData, cfg.screenWidth, cfg.screenHeight);
  return { fileData: fileData, preview: preview, pixelData: pixelData };
}

function buildFromCanvas(canvas, opts) {
  const imageData = filmUtils.extractLandscapeData(canvas);
  return buildFromImageData(imageData, opts);
}

// 把横屏预览数据按面板方向画回竖屏画布
function paintPreview(portraitCtx, preview, canvasWidth, canvasHeight) {
  const cfg = filmUtils.getDeviceConfig();
  const sw = preview.width;
  const sh = preview.height;
  const temp = wx.createOffscreenCanvas({ type: '2d', width: sw, height: sh });
  const tctx = temp.getContext('2d');
  const imgData = tctx.createImageData(sw, sh);
  imgData.data.set(preview.data);
  tctx.putImageData(imgData, 0, 0);

  portraitCtx.clearRect(0, 0, canvasWidth, canvasHeight);
  if (cfg.isPortraitPanel) {
    portraitCtx.save();
    portraitCtx.translate(canvasWidth, 0);
    portraitCtx.rotate(Math.PI / 2);
    portraitCtx.drawImage(temp, 0, 0, sw, sh, 0, 0, sw, sh);
    portraitCtx.restore();
  } else {
    portraitCtx.drawImage(temp, 0, 0, sw, sh, 0, 0, canvasWidth, canvasHeight);
  }
}

/* 照片横竖状态：landscape 横图 / portrait 竖图 / square 方图 */
function imageOrientation(width, height) {
  if (!width || !height || width === height) return 'square';
  return width > height ? 'landscape' : 'portrait';
}

/* 照片与画布长宽方向不一致时需要旋转 90°；方图不转 */
function needsRotation(imgWidth, imgHeight, canvasWidth, canvasHeight) {
  if (!imgWidth || !imgHeight || imgWidth === imgHeight) return false;
  return (imgWidth > imgHeight) !== (canvasWidth > canvasHeight);
}

function loadImageToCanvas(path, canvas, fillMode, opts) {
  return new Promise(function (resolve, reject) {
    const ctx = canvas.getContext('2d');
    const img = canvas.createImage();
    let settled = false;
    const autoRotate = !!(opts && opts.autoRotate);
    /* iOS 上偶发 onload/onerror 都不触发（离屏画布解码卡住），加超时避免静默空白 */
    const timer = setTimeout(function () {
      if (settled) return;
      settled = true;
      reject(new Error('图片解码超时'));
    }, 10000);
    const fail = function (err) {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      reject(err || new Error('图片解码失败'));
    };
    img.onload = function () {
      if (settled) return;
      try {
        const cw = canvas.width;
        const ch = canvas.height;
        /* 批量上传：按图片与画布的长宽方向自动决定是否转 90°，避免横图被裁成一条竖条 */
        const rotation = autoRotate && needsRotation(img.width, img.height, cw, ch);
        const effW = rotation ? ch : cw;
        const effH = rotation ? cw : ch;

        ctx.clearRect(0, 0, cw, ch);
        ctx.fillStyle = '#ffffff';
        ctx.fillRect(0, 0, cw, ch);
        ctx.save();
        if (rotation) {
          /* 顺时针转 90°：与 ForFilm 经典横向画布设备（CSS rotate(90deg) 显示）及
             高级编辑「旋转 90°」按钮方向一致，转完铺进整块竖屏画布 */
          ctx.translate(cw, 0);
          ctx.rotate(Math.PI / 2);
        }
        const scale = fillMode === 'contain'
          ? Math.min(effW / img.width, effH / img.height)
          : Math.max(effW / img.width, effH / img.height);
        const dw = img.width * scale;
        const dh = img.height * scale;
        ctx.imageSmoothingEnabled = true;
        ctx.drawImage(img, (effW - dw) / 2, (effH - dh) / 2, dw, dh);
        ctx.restore();
        settled = true;
        clearTimeout(timer);
        resolve({
          image: img,
          width: img.width,
          height: img.height,
          orientation: imageOrientation(img.width, img.height),
          rotation: rotation ? 90 : 0
        });
      } catch (e) {
        fail(e);
      }
    };
    img.onerror = fail;
    img.src = path;
  });
}

module.exports = {
  buildFromImageData,
  buildFromCanvas,
  paintPreview,
  loadImageToCanvas,
  imageOrientation,
  needsRotation
};
