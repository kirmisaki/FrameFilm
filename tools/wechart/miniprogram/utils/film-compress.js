// 上传前 zlib 压缩（与 ForFilm 的 CompressionStream('deflate') 输出一致的标准 zlib 流）。
// 小程序没有 CompressionStream，使用本地 pako deflate 构建（ES5，仅 deflate，约 28KB）。
// 仅当设备宣告 0x59 bit17 且压缩后严格变小（>=32 字节）时才建议启用，调用方负责回落原始数据。
const pako = require('./pako-deflate');

function maybeCompressFilm(fileData) {
  if (!fileData || fileData.length < 64) return null;
  try {
    const src = fileData instanceof Uint8Array ? fileData : new Uint8Array(fileData);
    const compressed = pako.deflate(src);
    if (compressed && compressed.length >= 32 && compressed.length < src.length) {
      return compressed;
    }
  } catch (e) {
    console.warn('[film-compress] 压缩失败，回落原始传输:', e);
  }
  return null;
}

module.exports = { maybeCompressFilm };
