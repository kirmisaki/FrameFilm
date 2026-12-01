// Film 格式常量
const FILM_HEADER_SIZE = 32;

// 设备配置表
// canvasWidth/Height = 竖屏编辑画布尺寸（内容呈竖屏方向）；screenWidth/Height = film 原生宽高
// isPortraitPanel：内容是否需要额外旋转 90°（物理面板横置，按竖屏产品使用）
const DEVICE_CONFIGS = {
  FRAMEFILMC3: {
    screenWidth: 768, screenHeight: 552,
    canvasWidth: 552, canvasHeight: 768,
    displayName: 'FrameFilm C3',
    isPortraitPanel: true,
    pixelLayout: 'row-major',
    colorCount: 4
  },
  FRAMEFILM: {
    screenWidth: 600, screenHeight: 400,
    canvasWidth: 400, canvasHeight: 600,
    displayName: 'FrameFilm',
    isPortraitPanel: true,   // 物理竖屏面板，需要旋转显示
    pixelLayout: 'rotated'   // 列优先翻转: (x * height) + (height - 1 - y)
  },
  FRAMEFILMPRO: {
    screenWidth: 792, screenHeight: 528,
    canvasWidth: 528, canvasHeight: 792,
    displayName: 'FrameFilm Pro',
    isPortraitPanel: true,     // 物理竖屏面板，需要旋转显示
    pixelLayout: 'row-major'   // 行优先: (y * width) + x，设备端采样方式不同无需旋转
  },
  FRAMEFILMMAX: {
    screenWidth: 1200, screenHeight: 1600,
    canvasWidth: 1200, canvasHeight: 1600,
    displayName: 'FrameFilm Max',
    isPortraitPanel: false,    // 原生即竖屏 1200×1600，无需旋转
    pixelLayout: 'row-major'
  },
  FRAMEFILMDOCK: {
    screenWidth: 760, screenHeight: 568,
    canvasWidth: 568, canvasHeight: 760,
    displayName: 'FrameFilm Dock',
    isPortraitPanel: true,     // 竖屏面板，需要旋转显示
    pixelLayout: 'row-major'
  }
};

// 屏幕面板 ID → 机型 + 像素排布（与固件 EPD_PANEL_ID 对应，同 ForFilm）
const PANEL_CONFIGS = {
  0x01: { deviceType: 'FRAMEFILMPRO', pixelLayout: 'row-major' },    // 3.68" 792×528
  0x02: { deviceType: 'FRAMEFILMPRO', pixelLayout: 'rotated-180' },  // 3.70" 720×480
  0x03: { deviceType: 'FRAMEFILM', pixelLayout: 'rotated' },         // 3.60" 600×400
  0x05: { deviceType: 'FRAMEFILMMAX', pixelLayout: 'row-major' },    // 7.09" 1200×1600
  0x06: { deviceType: 'FRAMEFILMDOCK', pixelLayout: 'row-major' },   // 3.64" 760×568（底座）
  0x07: { deviceType: 'FRAMEFILMPRO', pixelLayout: 'row-major' },    // 3.98" 768×552（SE0398，六色）
  0x08: { deviceType: 'FRAMEFILMPRO', pixelLayout: 'row-major', colorCount: 4 } // JD79665AA，四色
};

var currentDeviceType = 'FRAMEFILM';

function getDeviceConfig() {
  return DEVICE_CONFIGS[currentDeviceType] || DEVICE_CONFIGS['FRAMEFILM'];
}

function setDeviceType(type) {
  if (DEVICE_CONFIGS[type]) {
    currentDeviceType = type;
    DEVICE_CONFIGS[type].colorCount = type === 'FRAMEFILMC3' ? 4 : 6;
  }
}

function getDeviceType() {
  return currentDeviceType;
}

// 根据面板 ID 回传的屏幕参数（0x42 响应）更新机型、画布尺寸与像素排布
function applyScreenParams(panelId, width, height) {
  var panel = PANEL_CONFIGS[panelId];
  if (!panel) {
    console.warn('[film-utils] 未知屏幕面板 ID: 0x' + (panelId || 0).toString(16));
    return false;
  }
  // C3 is a board identity advertised over BLE, not another Pro variant.
  if (currentDeviceType !== 'FRAMEFILMC3') setDeviceType(panel.deviceType);
  var cfg = getDeviceConfig();
  cfg.screenWidth = width;
  cfg.screenHeight = height;
  cfg.pixelLayout = panel.pixelLayout;
  cfg.colorCount = panel.colorCount || 6;
  // 画布保持竖屏方向：竖屏面板（旋转显示）宽高互换，否则原生竖屏直接使用
  cfg.canvasWidth = cfg.isPortraitPanel ? height : width;
  cfg.canvasHeight = cfg.isPortraitPanel ? width : height;
  console.log('[film-utils] 屏幕参数已更新: panelId=0x' + (panelId || 0).toString(16) + ', ' + width + 'x' + height + ' (' + cfg.displayName + ', ' + cfg.pixelLayout + ')');
  return true;
}

// 根据像素排布返回线性索引（film 文件字节序）
function layoutIndex(layout, x, y, width, height) {
  if (layout === 'rotated') {
    // 老设备 FrameFilm: 列优先翻转
    return (x * height) + (height - 1 - y);
  }
  if (layout === 'rotated-180') {
    // 3.70" 720×480 面板: 与画布差 180°
    return (height - 1 - y) * width + (width - 1 - x);
  }
  // Pro/Max/Dock 及默认: 行优先
  return (y * width) + x;
}

// 由 film 文件宽高推导像素排布（文件头不含面板 ID，按已知分辨率匹配）
function layoutFromSize(sw, sh) {
  if (sw === 600 && sh === 400) return 'rotated';          // FrameFilm
  if (sw === 720 && sh === 480) return 'rotated-180';      // Pro 3.70"
  return 'row-major';                                      // Pro/Max/Dock
}

// 动态尺寸 getter（向后兼容旧页面引用）
function getCanvasWidth() { return getDeviceConfig().canvasWidth; }
function getCanvasHeight() { return getDeviceConfig().canvasHeight; }
function getScreenWidth() { return getDeviceConfig().screenWidth; }
function getScreenHeight() { return getDeviceConfig().screenHeight; }
function getFilmPixelDataSize() { return (getScreenWidth() * getScreenHeight()) / 2; }
function getFilmFileTotalSize() { return FILM_HEADER_SIZE + getFilmPixelDataSize(); }

// 保留旧常量作为默认值（标准版），供已有页面顶部 var 引用
const CANVAS_WIDTH = 400;
const CANVAS_HEIGHT = 600;
const FILM_SCREEN_WIDTH = 600;
const FILM_SCREEN_HEIGHT = 400;
const FILM_PIXEL_DATA_SIZE = (FILM_SCREEN_WIDTH * FILM_SCREEN_HEIGHT) / 2;
const FILM_FILE_TOTAL_SIZE = FILM_HEADER_SIZE + FILM_PIXEL_DATA_SIZE;

// 颜色编码索引
const COLOR_CODE_BLACK = 0x00;
const COLOR_CODE_WHITE = 0x01;
const COLOR_CODE_YELLOW = 0x02;
const COLOR_CODE_RED = 0x03;
const COLOR_CODE_BLUE = 0x04;
const COLOR_CODE_GREEN = 0x05;

// 六色调色板
const rgbPalette = [
  { name: "黑色", r: 0, g: 0, b: 0, value: 0x00, code: COLOR_CODE_BLACK },
  { name: "白色", r: 255, g: 255, b: 255, value: 0xff, code: COLOR_CODE_WHITE },
  { name: "黄色", r: 255, g: 255, b: 0, value: 0xfc, code: COLOR_CODE_YELLOW },
  { name: "红色", r: 255, g: 0, b: 0, value: 0xe0, code: COLOR_CODE_RED },
  { name: "蓝色", r: 0, g: 0, b: 255, value: 0x03, code: COLOR_CODE_BLUE },
  { name: "绿色", r: 41, g: 204, b: 20, value: 0x1c, code: COLOR_CODE_GREEN }
];

function is4ColorMode() {
  return getDeviceConfig().colorCount === 4;
}

function findClosestFourColor(r, g, b) {
  var best = rgbPalette[0], distance = Infinity;
  for (var i = 0; i < 4; i++) {
    var c = rgbPalette[i];
    var d = (r-c.r)*(r-c.r) + (g-c.g)*(g-c.g) + (b-c.b)*(b-c.b);
    if (d < distance) { distance = d; best = c; }
  }
  return best;
}

function rgbToHsl(r, g, b) {
  r /= 255; g /= 255; b /= 255;
  const max = Math.max(r, g, b);
  const min = Math.min(r, g, b);
  let h = 0, s = 0, l = (max + min) / 2;
  if (max !== min) {
    const d = max - min;
    s = l > 0.5 ? d / (2 - max - min) : d / (max + min);
    switch (max) {
      case r: h = ((g - b) / d + (g < b ? 6 : 0)) / 6; break;
      case g: h = ((b - r) / d + 2) / 6; break;
      case b: h = ((r - g) / d + 4) / 6; break;
    }
  }
  return { h: h * 360, s: s, l: l };
}

/* sRGB(0~255) → 线性值查表：原来每像素 3 次 Math.pow，是 iOS 处理慢的主因之一 */
var _srgbLinear = new Float64Array(256);
for (var _si = 0; _si < 256; _si++) {
  var _sv = _si / 255;
  _srgbLinear[_si] = _sv > 0.04045 ? Math.pow((_sv + 0.055) / 1.055, 2.4) : _sv / 12.92;
}

function rgbToLab(r, g, b) {
  r = _srgbLinear[r & 255]; g = _srgbLinear[g & 255]; b = _srgbLinear[b & 255];
  r *= 100; g *= 100; b *= 100;
  let x = r * 0.4124 + g * 0.3576 + b * 0.1805;
  let y = r * 0.2126 + g * 0.7152 + b * 0.0722;
  let z = r * 0.0193 + g * 0.1192 + b * 0.9505;
  x /= 95.047; y /= 100.0; z /= 108.883;
  x = x > 0.008856 ? Math.pow(x, 1 / 3) : (7.787 * x) + (16 / 116);
  y = y > 0.008856 ? Math.pow(y, 1 / 3) : (7.787 * y) + (16 / 116);
  z = z > 0.008856 ? Math.pow(z, 1 / 3) : (7.787 * z) + (16 / 116);
  return { l: (116 * y) - 16, a: 500 * (x - y), b: 200 * (y - z) };
}

function labDistance(lab1, lab2) {
  const dl = lab1.l - lab2.l, da = lab1.a - lab2.a, db = lab1.b - lab2.b;
  return Math.sqrt(dl * dl + da * da + db * db);
}

const paletteHsl = rgbPalette.map(function (c) {
  return { color: c, hsl: rgbToHsl(c.r, c.g, c.b), lab: rgbToLab(c.r, c.g, c.b) };
});
/* 预计算常量：原来每个像素都要 rgbToLab(0,0,0)/(255,255,255)，
   每次含 6 次 Math.pow，是 iOS 上整图处理慢的主因。 */
const LAB_BLACK = rgbToLab(0, 0, 0);
const LAB_WHITE = rgbToLab(255, 255, 255);
const codeToColor = [];
const paletteCodeByRgb = {};
rgbPalette.forEach(function (c) {
  codeToColor[c.code] = c;
  paletteCodeByRgb[(c.r << 16) | (c.g << 8) | c.b] = c.code;
});

function findClosestColor(r, g, b) {
  if (is4ColorMode()) return findClosestFourColor(r, g, b);
  const input = rgbToHsl(r, g, b);
  if (input.s < 0.12) {
    return input.l > 0.5 ? rgbPalette[1] : rgbPalette[0];
  }
  let minDist = Infinity;
  let closestColor = rgbPalette[0];
  let labChosen = LAB_BLACK;
  for (let i = 2; i < paletteHsl.length; i++) {
    const p = paletteHsl[i];
    let hueDiff = Math.abs(input.h - p.hsl.h);
    if (hueDiff > 180) hueDiff = 360 - hueDiff;
    const satDiff = Math.abs(input.s - p.hsl.s);
    const lumDiff = Math.abs(input.l - p.hsl.l);
    const dist = hueDiff + satDiff * 120 + lumDiff * 80;
    if (dist < minDist) {
      minDist = dist;
      closestColor = p.color;
      labChosen = p.lab;
    }
  }
  const labInput = rgbToLab(r, g, b);
  const distBlack = labDistance(labInput, LAB_BLACK);
  const distWhite = labDistance(labInput, LAB_WHITE);
  const distNeutral = Math.min(distBlack, distWhite);
  const neutralColor = distBlack < distWhite ? rgbPalette[0] : rgbPalette[1];
  const distChosen = labDistance(labInput, labChosen);
  if (distNeutral < distChosen * 0.45) {
    return neutralColor;
  }
  return closestColor;
}

function adjustContrast(imageData, factor) {
  const data = imageData.data;
  for (let i = 0; i < data.length; i += 4) {
    data[i] = Math.min(255, Math.max(0, (data[i] - 128) * factor + 128));
    data[i + 1] = Math.min(255, Math.max(0, (data[i + 1] - 128) * factor + 128));
    data[i + 2] = Math.min(255, Math.max(0, (data[i + 2] - 128) * factor + 128));
  }
  return imageData;
}

// 饱和度调整（与 ForFilm adjustSaturation 一致：灰度加权 0.299/0.587/0.114）
function adjustSaturation(imageData, saturation) {
  const data = imageData.data;
  for (let i = 0; i < data.length; i += 4) {
    const r = data[i];
    const g = data[i + 1];
    const b = data[i + 2];
    const gray = 0.299 * r + 0.587 * g + 0.114 * b;
    data[i] = Math.min(255, Math.max(0, gray + (r - gray) * saturation));
    data[i + 1] = Math.min(255, Math.max(0, gray + (g - gray) * saturation));
    data[i + 2] = Math.min(255, Math.max(0, gray + (b - gray) * saturation));
  }
  return imageData;
}

function floydSteinbergDither(imageData, strength) {
  const width = imageData.width, height = imageData.height;
  const data = imageData.data;
  const tempData = new Uint8ClampedArray(data);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const idx = (y * width + x) * 4;
      const closest = findClosestColor(tempData[idx], tempData[idx + 1], tempData[idx + 2]);
      const errR = (tempData[idx] - closest.r) * strength;
      const errG = (tempData[idx + 1] - closest.g) * strength;
      const errB = (tempData[idx + 2] - closest.b) * strength;
      if (x + 1 < width) {
        const ri = idx + 4;
        tempData[ri] = Math.min(255, Math.max(0, tempData[ri] + errR * 7 / 16));
        tempData[ri + 1] = Math.min(255, Math.max(0, tempData[ri + 1] + errG * 7 / 16));
        tempData[ri + 2] = Math.min(255, Math.max(0, tempData[ri + 2] + errB * 7 / 16));
      }
      if (y + 1 < height) {
        if (x > 0) {
          const di = idx + width * 4 - 4;
          tempData[di] = Math.min(255, Math.max(0, tempData[di] + errR * 3 / 16));
          tempData[di + 1] = Math.min(255, Math.max(0, tempData[di + 1] + errG * 3 / 16));
          tempData[di + 2] = Math.min(255, Math.max(0, tempData[di + 2] + errB * 3 / 16));
        }
        const di = idx + width * 4;
        tempData[di] = Math.min(255, Math.max(0, tempData[di] + errR * 5 / 16));
        tempData[di + 1] = Math.min(255, Math.max(0, tempData[di + 1] + errG * 5 / 16));
        tempData[di + 2] = Math.min(255, Math.max(0, tempData[di + 2] + errB * 5 / 16));
        if (x + 1 < width) {
          const di2 = idx + width * 4 + 4;
          tempData[di2] = Math.min(255, Math.max(0, tempData[di2] + errR * 1 / 16));
          tempData[di2 + 1] = Math.min(255, Math.max(0, tempData[di2 + 1] + errG * 1 / 16));
          tempData[di2 + 2] = Math.min(255, Math.max(0, tempData[di2 + 2] + errB * 1 / 16));
        }
      }
    }
  }
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const idx = (y * width + x) * 4;
      const closest = findClosestColor(tempData[idx], tempData[idx + 1], tempData[idx + 2]);
      data[idx] = closest.r; data[idx + 1] = closest.g; data[idx + 2] = closest.b;
    }
  }
  return imageData;
}

function atkinsonDither(imageData, strength) {
  const width = imageData.width, height = imageData.height;
  const data = imageData.data;
  const tempData = new Uint8ClampedArray(data);
  const fraction = 1 / 8;
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const idx = (y * width + x) * 4;
      const closest = findClosestColor(tempData[idx], tempData[idx + 1], tempData[idx + 2]);
      data[idx] = closest.r; data[idx + 1] = closest.g; data[idx + 2] = closest.b;
      const errR = (tempData[idx] - closest.r) * strength;
      const errG = (tempData[idx + 1] - closest.g) * strength;
      const errB = (tempData[idx + 2] - closest.b) * strength;
      const offsets = [
        [1, 0], [2, 0], [-1, 1], [0, 1], [1, 1], [0, 2]
      ];
      for (const [dx, dy] of offsets) {
        const nx = x + dx, ny = y + dy;
        if (nx >= 0 && nx < width && ny < height) {
          const ni = (ny * width + nx) * 4;
          tempData[ni] = Math.min(255, Math.max(0, tempData[ni] + errR * fraction));
          tempData[ni + 1] = Math.min(255, Math.max(0, tempData[ni + 1] + errG * fraction));
          tempData[ni + 2] = Math.min(255, Math.max(0, tempData[ni + 2] + errB * fraction));
        }
      }
    }
  }
  return imageData;
}

function stuckiDither(imageData, strength) {
  const width = imageData.width, height = imageData.height;
  const data = imageData.data;
  const tempData = new Uint8ClampedArray(data);
  const divisor = 42;
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const idx = (y * width + x) * 4;
      const closest = findClosestColor(tempData[idx], tempData[idx + 1], tempData[idx + 2]);
      const errR = (tempData[idx] - closest.r) * strength;
      const errG = (tempData[idx + 1] - closest.g) * strength;
      const errB = (tempData[idx + 2] - closest.b) * strength;
      const offsets = [
        [1, 0, 8], [2, 0, 4],
        [-2, 1, 2], [-1, 1, 4], [0, 1, 8], [1, 1, 4], [2, 1, 2],
        [-2, 2, 1], [-1, 2, 2], [0, 2, 4], [1, 2, 2], [2, 2, 1]
      ];
      for (const [dx, dy, w] of offsets) {
        const nx = x + dx, ny = y + dy;
        if (nx >= 0 && nx < width && ny < height) {
          const ni = (ny * width + nx) * 4;
          tempData[ni] = Math.min(255, Math.max(0, tempData[ni] + errR * w / divisor));
          tempData[ni + 1] = Math.min(255, Math.max(0, tempData[ni + 1] + errG * w / divisor));
          tempData[ni + 2] = Math.min(255, Math.max(0, tempData[ni + 2] + errB * w / divisor));
        }
      }
    }
  }
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const idx = (y * width + x) * 4;
      const closest = findClosestColor(tempData[idx], tempData[idx + 1], tempData[idx + 2]);
      data[idx] = closest.r; data[idx + 1] = closest.g; data[idx + 2] = closest.b;
    }
  }
  return imageData;
}

function jarvisDither(imageData, strength) {
  const width = imageData.width, height = imageData.height;
  const data = imageData.data;
  const tempData = new Uint8ClampedArray(data);
  const divisor = 48;
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const idx = (y * width + x) * 4;
      const closest = findClosestColor(tempData[idx], tempData[idx + 1], tempData[idx + 2]);
      data[idx] = closest.r; data[idx + 1] = closest.g; data[idx + 2] = closest.b;
      const errR = (tempData[idx] - closest.r) * strength;
      const errG = (tempData[idx + 1] - closest.g) * strength;
      const errB = (tempData[idx + 2] - closest.b) * strength;
      const offsets = [
        [1, 0, 7], [2, 0, 5],
        [-2, 1, 3], [-1, 1, 5], [0, 1, 7], [1, 1, 5], [2, 1, 3],
        [-2, 2, 1], [-1, 2, 3], [0, 2, 5], [1, 2, 3], [2, 2, 1]
      ];
      for (const [dx, dy, w] of offsets) {
        const nx = x + dx, ny = y + dy;
        if (nx >= 0 && nx < width && ny < height) {
          const ni = (ny * width + nx) * 4;
          tempData[ni] = Math.min(255, Math.max(0, tempData[ni] + errR * w / divisor));
          tempData[ni + 1] = Math.min(255, Math.max(0, tempData[ni + 1] + errG * w / divisor));
          tempData[ni + 2] = Math.min(255, Math.max(0, tempData[ni + 2] + errB * w / divisor));
        }
      }
    }
  }
  return imageData;
}

function computeEdgeMap(data, width, height) {
  var edges = new Float32Array(width * height);
  for (var y = 1; y < height - 1; y++) {
    for (var x = 1; x < width - 1; x++) {
      var tl = data[((y-1)*width+x-1)*4]*0.299 + data[((y-1)*width+x-1)*4+1]*0.587 + data[((y-1)*width+x-1)*4+2]*0.114;
      var tc = data[((y-1)*width+x)*4]*0.299 + data[((y-1)*width+x)*4+1]*0.587 + data[((y-1)*width+x)*4+2]*0.114;
      var tr = data[((y-1)*width+x+1)*4]*0.299 + data[((y-1)*width+x+1)*4+1]*0.587 + data[((y-1)*width+x+1)*4+2]*0.114;
      var ml = data[(y*width+x-1)*4]*0.299 + data[(y*width+x-1)*4+1]*0.587 + data[(y*width+x-1)*4+2]*0.114;
      var mr = data[(y*width+x+1)*4]*0.299 + data[(y*width+x+1)*4+1]*0.587 + data[(y*width+x+1)*4+2]*0.114;
      var bl = data[((y+1)*width+x-1)*4]*0.299 + data[((y+1)*width+x-1)*4+1]*0.587 + data[((y+1)*width+x-1)*4+2]*0.114;
      var bc = data[((y+1)*width+x)*4]*0.299 + data[((y+1)*width+x)*4+1]*0.587 + data[((y+1)*width+x)*4+2]*0.114;
      var br = data[((y+1)*width+x+1)*4]*0.299 + data[((y+1)*width+x+1)*4+1]*0.587 + data[((y+1)*width+x+1)*4+2]*0.114;
      var gx = -tl - 2*ml - bl + tr + 2*mr + br;
      var gy = -tl - 2*tc - tr + bl + 2*bc + br;
      edges[y * width + x] = Math.sqrt(gx * gx + gy * gy);
    }
  }
  return edges;
}

function analyzeImageAdvanced(imageData) {
  var data = imageData.data;
  var width = imageData.width, height = imageData.height;
  var pixelCount = width * height;
  var brightnessSum = 0, rSum = 0, gSum = 0, bSum = 0, saturationSum = 0;
  for (var i = 0; i < data.length; i += 4) {
    var r = data[i], g = data[i+1], b = data[i+2];
    rSum += r; gSum += g; bSum += b;
    brightnessSum += r * 0.299 + g * 0.587 + b * 0.114;
    var max = Math.max(r, g, b), min = Math.min(r, g, b);
    saturationSum += max > 0 ? (max - min) / max : 0;
  }
  var edges = computeEdgeMap(data, width, height);
  var edgeSum = 0, edgeCount = 0;
  for (var i = 0; i < edges.length; i++) {
    edgeSum += edges[i];
    if (edges[i] > 20) edgeCount++;
  }
  var innerPixels = (width - 2) * (height - 2);
  return {
    brightness: brightnessSum / pixelCount / 255,
    edgeDensity: innerPixels > 0 ? edgeCount / innerPixels : 0,
    avgGradient: innerPixels > 0 ? edgeSum / innerPixels / 255 : 0,
    saturation: saturationSum / pixelCount
  };
}

function downsampleImageData(imageData, tw, th) {
  var srcCanvas = wx.createOffscreenCanvas({ type: '2d', width: imageData.width, height: imageData.height });
  var srcCtx = srcCanvas.getContext('2d');
  var srcImgData = srcCtx.createImageData(imageData.width, imageData.height);
  srcImgData.data.set(imageData.data);
  srcCtx.putImageData(srcImgData, 0, 0);
  var dstCanvas = wx.createOffscreenCanvas({ type: '2d', width: tw, height: th });
  var dstCtx = dstCanvas.getContext('2d');
  dstCtx.drawImage(srcCanvas, 0, 0, tw, th);
  return dstCtx.getImageData(0, 0, tw, th);
}

function generateAdaptiveCandidates(analysis) {
  var candidates = [];
  var algos = ['floydSteinberg', 'atkinson', 'stucki', 'jarvis'];
  var strengths;
  if (analysis.edgeDensity > 0.2) {
    strengths = [0.6, 0.8, 1.0, 1.2, 1.4, 1.6];
  } else if (analysis.saturation > 0.3) {
    strengths = [0.7, 0.9, 1.0, 1.2, 1.4, 1.6, 1.8];
  } else {
    strengths = [0.6, 0.8, 1.0, 1.2, 1.5, 1.8, 2.0];
  }
  for (var ai = 0; ai < algos.length; ai++) {
    for (var si = 0; si < strengths.length; si++) {
      candidates.push({ type: algos[ai], strength: strengths[si] });
    }
  }
  return candidates;
}

function evaluateDitherResult(original, dithered) {
  var d1 = original.data, d2 = dithered.data;
  var width = original.width, height = original.height;
  var n = d1.length / 4;
  var totalLabError = 0, maxError = 0;
  for (var i = 0; i < d1.length; i += 4) {
    var lab1 = rgbToLab(d1[i], d1[i+1], d1[i+2]);
    var lab2 = rgbToLab(d2[i], d2[i+1], d2[i+2]);
    var dist = labDistance(lab1, lab2);
    totalLabError += dist;
    if (dist > maxError) maxError = dist;
  }
  var avgLabError = totalLabError / n;
  var origEdges = computeEdgeMap(d1, width, height);
  var dithEdges = computeEdgeMap(d2, width, height);
  var edgeCorrelation = 0, origEdgeEnergy = 0, dithEdgeEnergy = 0;
  for (var i = 0; i < origEdges.length; i++) {
    edgeCorrelation += origEdges[i] * dithEdges[i];
    origEdgeEnergy += origEdges[i] * origEdges[i];
    dithEdgeEnergy += dithEdges[i] * dithEdges[i];
  }
  var edgePreservation = origEdgeEnergy > 0 && dithEdgeEnergy > 0 ?
    edgeCorrelation / Math.sqrt(origEdgeEnergy * dithEdgeEnergy) : 0;
  var colorMap = {};
  for (var i = 0; i < d2.length; i += 4) {
    var key = (d2[i] << 16) | (d2[i+1] << 8) | d2[i+2];
    colorMap[key] = (colorMap[key] || 0) + 1;
  }
  var colorCounts = Object.values(colorMap).sort(function(a,b){ return b-a; });
  var colorEntropy = 0;
  for (var i = 0; i < colorCounts.length; i++) {
    var p = colorCounts[i] / n;
    if (p > 0) colorEntropy -= p * Math.log2(p);
  }
  var maxEntropy = Math.log2(Math.min(6, colorCounts.length));
  var colorBalance = maxEntropy > 0 ? colorEntropy / maxEntropy : 0;
  var score = avgLabError * 0.4 + (1 - edgePreservation) * 80 * 0.35 + (1 - colorBalance) * 30 * 0.25;
  return { score: score, avgLabError: avgLabError, edgePreservation: edgePreservation, colorBalance: colorBalance, maxError: maxError };
}

var _lastAdaptiveChoice = { type: 'floydSteinberg', strength: 1.0 };

function adaptiveDither(imageData) {
  var width = imageData.width, height = imageData.height;
  var evalScale = 3;
  var evalW = Math.max(30, Math.floor(width / evalScale));
  var evalH = Math.max(30, Math.floor(height / evalScale));
  var evalData = downsampleImageData(imageData, evalW, evalH);
  var analysis = analyzeImageAdvanced(evalData);
  var candidates = generateAdaptiveCandidates(analysis);
  var bestScore = Infinity;
  var bestConfig = candidates[0];
  for (var ci = 0; ci < candidates.length; ci++) {
    var config = candidates[ci];
    var copy = { data: new Uint8ClampedArray(evalData.data), width: evalW, height: evalH };
    applyDitherByType(copy, config.type, config.strength);
    var result = evaluateDitherResult(evalData, copy);
    if (result.score < bestScore) {
      bestScore = result.score;
      bestConfig = config;
    }
  }
  // 记录本次自适应选择（供 UI 展示「自适应选择：X，强度 Y」，与 ForFilm 结果行一致）
  _lastAdaptiveChoice = { type: bestConfig.type, strength: bestConfig.strength };
  return applyDitherByType(imageData, bestConfig.type, bestConfig.strength);
}

function getLastAdaptiveChoice() {
  return { type: _lastAdaptiveChoice.type, strength: _lastAdaptiveChoice.strength };
}

// 高级算法引擎由分包页面注入（pkgCreate/utils/dither-advanced.js）。
// 避免把 1.4MB 的 Atkinson LUT 静态带进主包（主包不能依赖分包，故分包页面加载后主动注册）
var _ditherAdvanced = null;

function _getDitherAdvanced() {
  if (!_ditherAdvanced) {
    throw new Error('高级抖动引擎未注入，请先调用 filmUtils.attachDitherAdvanced()');
  }
  return _ditherAdvanced;
}

function attachDitherAdvanced(mod) {
  _ditherAdvanced = mod;
}

function applyDitherByType(imageData, type, strength) {
  if (is4ColorMode() && /^e4(Photo|Portrait|Vintage|Text)$/.test(type)) {
    var presets = { e4Photo: 'photo', e4Portrait: 'portrait', e4Vintage: 'vintage', e4Text: 'text' };
    var processor = require('./e4-image').createProcessor(imageData, {preset: presets[type]});
    processor.step(imageData.height);
    return imageData;
  }
  // Six-colour LUTs/calibration must never generate blue or green on E4.
  if (is4ColorMode() && ['gammaFloydSteinberg', 'bayer', 'atkinsonEnhanced',
      'atkinsonSzCalib', 'szEnhanced'].indexOf(type) >= 0) {
    return floydSteinbergDither(imageData, strength == null ? 1 : strength);
  }
  switch (type) {
    case 'adaptive': return adaptiveDither(imageData);
    case 'floydSteinberg': return floydSteinbergDither(imageData, strength);
    case 'atkinson': return atkinsonDither(imageData, strength);
    case 'stucki': return stuckiDither(imageData, strength);
    case 'jarvis': return jarvisDither(imageData, strength);
    // 高级算法（分包引擎，由页面在进入时注入）
    case 'gammaFloydSteinberg':
      return _getDitherAdvanced().gammaFloydSteinbergDither(imageData, strength);
    case 'bayer':
      return _getDitherAdvanced().bayerDither(imageData, strength);
    case 'atkinsonEnhanced':
      return _getDitherAdvanced().atkinsonEnhancedQuantize(imageData);
    case 'atkinsonSzCalib':
      return _getDitherAdvanced().atkinsonSzCalibQuantize(imageData);
    case 'szEnhanced':
      return _getDitherAdvanced().szEnhancedDither(imageData);
    default: return imageData;
  }
}

// 从竖屏画布提取横屏数据（标准版90°旋转）或直接提取（Pro版无需旋转）
function extractLandscapeData(portraitCanvas) {
  var cfg = getDeviceConfig();
  var sw = cfg.screenWidth;
  var sh = cfg.screenHeight;
  if (cfg.isPortraitPanel) {
    // 标准版：竖屏面板，需要旋转90°得到横屏数据
    var landscapeCanvas = wx.createOffscreenCanvas({ type: '2d', width: sw, height: sh });
    var ctx = landscapeCanvas.getContext('2d');
    ctx.save();
    ctx.translate(0, sh);
    ctx.rotate(-Math.PI / 2);
    ctx.drawImage(portraitCanvas, 0, 0, cfg.canvasWidth, cfg.canvasHeight, 0, 0, cfg.canvasWidth, cfg.canvasHeight);
    ctx.restore();
    return ctx.getImageData(0, 0, sw, sh);
  } else {
    // Pro版：横屏面板，画布已是横屏方向，直接提取
    return portraitCanvas.getContext('2d').getImageData(0, 0, sw, sh);
  }
}

// 处理图像数据为 Film 格式并回显到画布
function processAndDisplay(portraitCanvas, portraitCtx, ditherType, ditherStrength, contrast, saturation) {
  var cfg = getDeviceConfig();
  var sw = cfg.screenWidth;
  var sh = cfg.screenHeight;
  var cw = cfg.canvasWidth;
  var ch = cfg.canvasHeight;

  var landscapeData = extractLandscapeData(portraitCanvas);
  // 与原版 ForFrame 一致：先应用外部对比度/饱和度，再抖动。
  // SZ 增强例外：其流水线以原始 cover 图输入（对应 Web 端隐藏对比度/饱和度），
  // 叠加会破坏 V5 seed 的压缩动态范围前提，故跳过。
  if (ditherType !== 'szEnhanced') {
    if (contrast && contrast !== 1.0) {
      adjustContrast(landscapeData, contrast);
    }
    if (saturation && saturation !== 1.0) {
      adjustSaturation(landscapeData, saturation);
    }
  }
  if (ditherType === 'adaptive') {
    landscapeData = adaptiveDither(landscapeData);
  } else if (ditherType) {
    landscapeData = applyDitherByType(landscapeData, ditherType, ditherStrength || 1.0);
  }
  var processedData = processImageData(landscapeData);
  var decoded = decodeProcessedData(processedData, sw, sh);

  if (cfg.isPortraitPanel) {
    // 标准版：将横屏结果旋转回竖屏用于显示
    var tempCanvas = wx.createOffscreenCanvas({ type: '2d', width: sw, height: sh });
    var tempCtx = tempCanvas.getContext('2d');
    var imgData = tempCtx.createImageData(sw, sh);
    imgData.data.set(decoded.data);
    tempCtx.putImageData(imgData, 0, 0);
    portraitCtx.clearRect(0, 0, cw, ch);
    portraitCtx.save();
    portraitCtx.translate(cw, 0);
    portraitCtx.rotate(Math.PI / 2);
    portraitCtx.drawImage(tempCanvas, 0, 0, sw, sh, 0, 0, sw, sh);
    portraitCtx.restore();
  } else {
    // Pro版：画布已是横屏，直接回显
    var imgData = portraitCtx.createImageData(sw, sh);
    imgData.data.set(decoded.data);
    portraitCtx.clearRect(0, 0, cw, ch);
    portraitCtx.putImageData(imgData, 0, 0);
  }
  return processedData;
}

function processImageData(imageData) {
  const width = imageData.width, height = imageData.height;
  const data = imageData.data;
  var cfg = getDeviceConfig();
  const processedData = new Uint8Array(getFilmPixelDataSize());
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const index = (y * width + x) * 4;
      /* 抖动后的像素已是调色板原色，直接查表，跳过昂贵的 Lab 计算 */
      const key = (data[index] << 16) | (data[index + 1] << 8) | data[index + 2];
      var code = paletteCodeByRgb[key];
      if (code === undefined) {
        code = findClosestColor(data[index], data[index + 1], data[index + 2]).code;
      }
      var newIndex = layoutIndex(cfg.pixelLayout, x, y, width, height);
      const byteIndex = Math.floor(newIndex / 2);
      if (newIndex % 2 === 0) {
        processedData[byteIndex] = (code << 4) | (processedData[byteIndex] & 0x0F);
      } else {
        processedData[byteIndex] = (processedData[byteIndex] & 0xF0) | code;
      }
    }
  }
  return processedData;
}

function decodeProcessedData(processedData, width, height) {
  var cfg = getDeviceConfig();
  const pixels = new Uint8ClampedArray(width * height * 4);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      var newIndex = layoutIndex(cfg.pixelLayout, x, y, width, height);
      const byteIndex = Math.floor(newIndex / 2);
      const byte = processedData[byteIndex];
      const code = (newIndex % 2 === 0) ? (byte >> 4) & 0x0F : byte & 0x0F;
      const color = codeToColor[code] || rgbPalette[1];
      const index = (y * width + x) * 4;
      pixels[index] = color.r;
      pixels[index + 1] = color.g;
      pixels[index + 2] = color.b;
      pixels[index + 3] = 255;
    }
  }
  return { data: pixels, width, height };
}

function generateFilmHeader() {
  const header = new Uint8Array(FILM_HEADER_SIZE);
  var pixelDataSize = getFilmPixelDataSize();
  var sw = getScreenWidth();
  var sh = getScreenHeight();
  header[0] = pixelDataSize & 0xFF;
  header[1] = (pixelDataSize >> 8) & 0xFF;
  header[2] = (pixelDataSize >> 16) & 0xFF;
  header[3] = (pixelDataSize >> 24) & 0xFF;
  header[4] = sw & 0xFF;
  header[5] = (sw >> 8) & 0xFF;
  header[6] = sh & 0xFF;
  header[7] = (sh >> 8) & 0xFF;
  header[8] = is4ColorMode() ? 4 : 6;
  header[16] = 0x00;
  header[17] = 0xFF;
  header[18] = 0xFC;
  header[19] = 0xE0;
  header[20] = 0x03;
  header[21] = 0x1C;
  return header;
}

function wrapText(ctx, text, fontSize, maxWidth) {
  var lines = [];
  var paragraphs = text.split('\n');
  for (var p = 0; p < paragraphs.length; p++) {
    var currentLine = '';
    var chars = Array.from(paragraphs[p]);
    if (chars.length === 0) { lines.push(''); continue; }
    for (var i = 0; i < chars.length; i++) {
      var char = chars[i];
      var testLine = currentLine + char;
      var metrics = ctx.measureText(testLine);
      if (metrics.width > maxWidth && currentLine.length > 0) {
        lines.push(currentLine);
        currentLine = char;
      } else {
        currentLine = testLine;
      }
    }
    if (currentLine.length > 0) lines.push(currentLine);
  }
  return lines;
}

// 生成随机 Film 文件名：固定前缀 + 随机后缀
function generateRandomFilename(prefix) {
  prefix = prefix || 'frame';
  var chars = '0123456789abcdef';
  var suffix = '';
  for (var i = 0; i < 6; i++) {
    suffix += chars[Math.floor(Math.random() * chars.length)];
  }
  return prefix + '_' + suffix + '.film';
}

// 从 film 文件数据解析像素（自包含，不依赖当前设备配置）
// fileData: Uint8Array，返回 { data: RGBA, width, height, portrait }；失败返回 null
function decodeFilmFile(fileData) {
  if (!fileData || fileData.length <= FILM_HEADER_SIZE) return null;
  var sw = fileData[4] | (fileData[5] << 8);
  var sh = fileData[6] | (fileData[7] << 8);
  if (!sw || !sh) return null;
  // 由文件宽高推导像素排布：标准版(600x400)为列优先翻转、Pro 3.70"(720x480)为 180° 旋转，其余按行优先
  var layout = layoutFromSize(sw, sh);
  // 竖版产品（STD/Pro/Dock）的 film 原生为横屏数据（宽>高，物理面板横置），
  // 预览/缩略图需旋转回竖屏显示；Max 原生即竖屏（1200×1600），无需旋转
  var portrait = (sw > sh);
  var pixelData = fileData.subarray(FILM_HEADER_SIZE);
  var pixels = new Uint8ClampedArray(sw * sh * 4);
  for (var y = 0; y < sh; y++) {
    for (var x = 0; x < sw; x++) {
      var newIndex = layoutIndex(layout, x, y, sw, sh);
      var byteIndex = newIndex >> 1;
      var byte = byteIndex < pixelData.length ? pixelData[byteIndex] : 0;
      var code = (newIndex % 2 === 0) ? (byte >> 4) & 0x0F : byte & 0x0F;
      var color = rgbPalette.find(function (c) { return c.code === code; }) || rgbPalette[1];
      var idx = (y * sw + x) * 4;
      pixels[idx] = color.r;
      pixels[idx + 1] = color.g;
      pixels[idx + 2] = color.b;
      pixels[idx + 3] = 255;
    }
  }
  return { data: pixels, width: sw, height: sh, portrait: portrait };
}

// 渲染 film 文件缩略图并导出临时图片路径
// callback(path)：path 为临时图片路径，失败时传空字符串；maxSize 控制最长边（默认 150）
function renderFilmThumbnail(fileData, callback, maxSize) {
  var decoded = decodeFilmFile(fileData);
  if (!decoded) { callback(''); return; }
  try {
    var sw = decoded.width;
    var sh = decoded.height;
    // 按展示方向渲染完整画面（标准版竖屏旋转 90°，Pro 横屏直出）
    var dispW = decoded.portrait ? sh : sw;
    var dispH = decoded.portrait ? sw : sh;
    var srcCanvas = wx.createOffscreenCanvas({ type: '2d', width: sw, height: sh });
    var srcCtx = srcCanvas.getContext('2d');
    var imgData = srcCtx.createImageData(sw, sh);
    imgData.data.set(decoded.data);
    srcCtx.putImageData(imgData, 0, 0);
    var dispCanvas = wx.createOffscreenCanvas({ type: '2d', width: dispW, height: dispH });
    var dispCtx = dispCanvas.getContext('2d');
    if (decoded.portrait) {
      dispCtx.translate(dispW, 0);
      dispCtx.rotate(Math.PI / 2);
      dispCtx.drawImage(srcCanvas, 0, 0, sw, sh, 0, 0, sw, sh);
    } else {
      dispCtx.drawImage(srcCanvas, 0, 0, sw, sh, 0, 0, dispW, dispH);
    }
    // 缩略图缩放（最长边上限 maxSize，防止比例过大）
    var maxSide = maxSize || 150;
    var thumbW = maxSide;
    var thumbH = Math.round(thumbW * dispH / dispW);
    if (thumbH > maxSide) {
      thumbH = maxSide;
      thumbW = Math.round(thumbH * dispW / dispH);
    }
    var thumbCanvas = wx.createOffscreenCanvas({ type: '2d', width: thumbW, height: thumbH });
    var ctx = thumbCanvas.getContext('2d');
    ctx.drawImage(dispCanvas, 0, 0, dispW, dispH, 0, 0, thumbW, thumbH);
    wx.canvasToTempFilePath({
      canvas: thumbCanvas,
      success: function (res) { callback(res.tempFilePath || ''); },
      fail: function () { callback(''); }
    });
  } catch (e) {
    callback('');
  }
}

// 本地图片 → film 文件数据（按当前设备类型转换，自适应抖动）
// src: 本地图片路径; callback(fileData)：成功返回 Uint8Array，失败传 null
function imageToFilmData(src, callback) {
  wx.getImageInfo({
    src: src,
    success: function (info) {
      try {
        var cfg = getDeviceConfig();
        var cw = cfg.canvasWidth;
        var ch = cfg.canvasHeight;
        var sw = cfg.screenWidth;
        var sh = cfg.screenHeight;
        var canvas = wx.createOffscreenCanvas({ type: '2d', width: cw, height: ch });
        var ctx = canvas.getContext('2d');
        var img = canvas.createImage();
        img.onload = function () {
          try {
            // cover 等比缩放居中填充
            var scale = Math.max(cw / img.width, ch / img.height);
            var dw = img.width * scale;
            var dh = img.height * scale;
            ctx.drawImage(img, (cw - dw) / 2, (ch - dh) / 2, dw, dh);
            var landscapeData = extractLandscapeData(canvas);
            var dithered = adaptiveDither(landscapeData);
            var processedData = processImageData(dithered);
            var fileData = new Uint8Array(getFilmFileTotalSize());
            fileData.set(generateFilmHeader(), 0);
            fileData.set(processedData, FILM_HEADER_SIZE);
            callback(fileData);
          } catch (e) {
            callback(null);
          }
        };
        img.onerror = function () { callback(null); };
        img.src = src;
      } catch (e) {
        callback(null);
      }
    },
    fail: function () { callback(null); }
  });
}

module.exports = {
  CANVAS_WIDTH, CANVAS_HEIGHT,
  FILM_SCREEN_WIDTH, FILM_SCREEN_HEIGHT,
  FILM_HEADER_SIZE, FILM_PIXEL_DATA_SIZE, FILM_FILE_TOTAL_SIZE,
  DEVICE_CONFIGS, PANEL_CONFIGS,
  setDeviceType, getDeviceType, getDeviceConfig, applyScreenParams,
  getCanvasWidth, getCanvasHeight, getScreenWidth, getScreenHeight,
  getFilmPixelDataSize, getFilmFileTotalSize,
  rgbPalette, is4ColorMode,
  findClosestColor,
  adjustContrast, adjustSaturation,
  floydSteinbergDither, atkinsonDither, stuckiDither, jarvisDither,
  applyDitherByType,
  attachDitherAdvanced,
  getLastAdaptiveChoice,
  processImageData, decodeProcessedData,
  extractLandscapeData,
  processAndDisplay,
  generateFilmHeader,
  wrapText,
  generateRandomFilename,
  decodeFilmFile,
  renderFilmThumbnail,
  imageToFilmData
};
