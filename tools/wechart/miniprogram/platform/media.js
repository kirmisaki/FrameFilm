// 小程序侧媒体与文件辅助
/* 统一转成可被 canvas 解码的 JPEG。
   iPhone 相册默认给 HEIC，canvas.createImage() 解码会失败（表现为画布空白），
   所以这里先要求 compressed，再兜底 compressImage。 */
function normalizeImage(file) {
  return new Promise(function (resolve) {
    const item = {
      path: file.tempFilePath,
      size: file.size,
      name: file.name || '',
      /* 横竖状态：chooseMedia 已带回宽高，getImageInfo 再兜底补齐 */
      width: file.width || 0,
      height: file.height || 0
    };

    const compress = function () {
      if (typeof wx.compressImage !== 'function') {
        resolve(item);
        return;
      }
      wx.compressImage({
        src: item.path,
        quality: 90,
        success: function (res) {
          item.path = res.tempFilePath || item.path;
          resolve(item);
        },
        fail: function () {
          resolve(item);
        }
      });
    };

    if (typeof wx.getImageInfo !== 'function') {
      compress();
      return;
    }
    /* 先探测格式：HEIC/HEIF 才转 JPEG，普通 JPG/PNG 保持原样，避免二次压缩 */
    wx.getImageInfo({
      src: item.path,
      success: function (info) {
        if (info && info.width && info.height) {
          item.width = info.width;
          item.height = info.height;
        }
        if (info && info.type && /heic|heif/i.test(String(info.type))) {
          compress();
          return;
        }
        if (info && info.path) item.path = info.path;
        resolve(item);
      },
      fail: compress
    });
  });
}

function chooseImages(opts) {
  const options = opts || {};
  return new Promise(function (resolve, reject) {
    wx.chooseMedia({
      count: options.count || 1,
      mediaType: ['image'],
      sourceType: options.sourceType || ['album'],
      /* 只要压缩图：避免 iPhone 返回 HEIC 原图导致 canvas 无法解码 */
      sizeType: ['compressed'],
      success: function (res) {
        const files = res.tempFiles || [];
        Promise.all(files.map(normalizeImage)).then(resolve);
      },
      fail: reject
    });
  });
}

function chooseFirmware() {
  return new Promise(function (resolve, reject) {
    wx.chooseMessageFile({
      count: 1,
      type: 'file',
      extension: ['bin'],
      success: function (res) {
        const file = (res.tempFiles || [])[0];
        if (!file) {
          reject(new Error('未选择文件'));
          return;
        }
        resolve(file);
      },
      fail: reject
    });
  });
}

function readFile(path) {
  return new Promise(function (resolve, reject) {
    wx.getFileSystemManager().readFile({
      filePath: path,
      success: function (res) {
        resolve(res.data);
      },
      fail: reject
    });
  });
}

module.exports = { chooseImages, chooseFirmware, readFile };
