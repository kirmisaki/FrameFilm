// 创作默认算法：设置页选择，拾光/定影/一言/批量等一键出图入口共用。
// 只收录主包可直接执行的算法；AE / SZ / Bayer 等高级算法在 render 分包，
// 仅 Film 编辑器可用，不能作为一键出图的默认值。
const ALGOS = [
  { label: '自适应', value: 'adaptive' },
  { label: 'Floyd-Steinberg', value: 'floydSteinberg' },
  { label: 'Atkinson', value: 'atkinson' },
  { label: 'Stucki', value: 'stucki' },
  { label: 'Jarvis-Judice-Ninke', value: 'jarvis' }
];

const STORAGE_KEY = 'ff_create_dither_type';
const DEFAULT_TYPE = 'adaptive';

function options() {
  return ALGOS.map(function (item) {
    return { label: item.label, value: item.value };
  });
}

function isValid(value) {
  return ALGOS.some(function (item) {
    return item.value === value;
  });
}

function getType() {
  let saved = '';
  try {
    saved = wx.getStorageSync(STORAGE_KEY) || '';
  } catch (e) {}
  return isValid(saved) ? saved : DEFAULT_TYPE;
}

function setType(value) {
  if (!isValid(value)) return false;
  try {
    wx.setStorageSync(STORAGE_KEY, value);
  } catch (e) {}
  return true;
}

module.exports = {
  options: options,
  isValid: isValid,
  getType: getType,
  setType: setType,
  DEFAULT_TYPE: DEFAULT_TYPE,
  STORAGE_KEY: STORAGE_KEY
};
