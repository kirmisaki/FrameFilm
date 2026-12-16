// BLE 连接、命令队列、文件传输与设备状态同步
const U = require('../utils/ble-utils');
const filmCompress = require('../utils/film-compress');
const filmUtils = require('../utils/film-utils');
const store = require('./store');
const log = require('./log');

const TARGET_SERVICE = U.BLE_SERVICE_UUID;
const TARGET_CHAR = U.BLE_CHARACTERISTIC_UUID;

/* 数据包大小按平台适配：iOS(MTU 185) 用 178 避免长写；Android 可协商 247，用 240。 */
const IS_APPLE = (function () {
  try {
    const info = wx.getSystemInfoSync();
    return /ios/i.test(info.platform || info.system || '');
  } catch (e) {
    return true;
  }
})();
/* 连接后优先用手机实际协商到的 MTU：数据包 = MTU - 3(ATT) - 4(帧头)。
   拿不到 MTU 时退回平台默认：iOS 178 / 其他 240。 */
let currentMtu = 0;
function chunkSize() {
  if (currentMtu > 7) {
    return Math.max(20, Math.min(244, currentMtu - 7));
  }
  return IS_APPLE ? 178 : 240;
}

let inited = false;
let queue = [];
let pumping = false;
let responseHandlers = new Set();
let disconnectHandlers = new Set();
let scanHandler = null;
let scanTimer = null;
let scanDevices = {};
let abortFlag = false;
let fileRefreshActive = false;
let scanListenerReady = false;

const MODEL_FILM_TYPE = {
  FRAMEFILM: 'FRAMEFILM',
  FRAMEFILMPRO: 'FRAMEFILMPRO',
  FRAMEFILMMAX: 'FRAMEFILMMAX',
  FRAMEFILMDOCK: 'FRAMEFILMDOCK',
  FRAMEFILMC3: 'FRAMEFILMC3',
  // 通行证版与 Pro 3.70" 同屏同驱动，几何参数共用
  FRAMEFILMARK: 'FRAMEFILMPRO'
};

function detectModel(name) {
  const upper = String(name || '').toUpperCase();
  if (upper.indexOf('FRAMEFILMARK') === 0) return 'FRAMEFILMARK';
  if (upper.indexOf('FRAMEFILMC3') === 0) return 'FRAMEFILMC3';
  if (upper.indexOf('MAX') !== -1) return 'FRAMEFILMMAX';
  if (upper.indexOf('DOCK') !== -1) return 'FRAMEFILMDOCK';
  if (upper.indexOf('PRO') !== -1) return 'FRAMEFILMPRO';
  return 'FRAMEFILM';
}

function normalizeUuid(uuid) {
  return String(uuid || '').toLowerCase().replace(/-/g, '');
}

function toArrayBuffer(packet) {
  if (packet.byteOffset === 0 && packet.byteLength === packet.buffer.byteLength) {
    return packet.buffer;
  }
  return packet.buffer.slice(packet.byteOffset, packet.byteOffset + packet.byteLength);
}

function decodeUtf8(bytes) {
  let out = '';
  for (let i = 0; i < bytes.length; i++) {
    const c = bytes[i];
    if (c === 0) break;
    if (c < 0x80) {
      out += String.fromCharCode(c);
    } else if (c >= 0xc0 && c < 0xe0 && i + 1 < bytes.length) {
      out += String.fromCharCode(((c & 0x1f) << 6) | (bytes[i + 1] & 0x3f));
      i += 1;
    } else if (c >= 0xe0 && c < 0xf0 && i + 2 < bytes.length) {
      out += String.fromCharCode(((c & 0x0f) << 12) | ((bytes[i + 1] & 0x3f) << 6) | (bytes[i + 2] & 0x3f));
      i += 2;
    } else {
      out += '?';
    }
  }
  return out;
}

function readU32BE(data, offset) {
  return (((data[offset] << 24) | (data[offset + 1] << 16) |
    (data[offset + 2] << 8) | data[offset + 3]) >>> 0);
}

function bytesToHex(bytes) {
  let out = '';
  for (let i = 0; i < bytes.length; i++) {
    out += (bytes[i] < 16 ? '0' : '') + bytes[i].toString(16);
  }
  return out;
}

function utf8Encode(text) {
  const bytes = [];
  const str = String(text || '');
  for (let i = 0; i < str.length; i++) {
    let code = str.charCodeAt(i);
    if (code >= 0xD800 && code <= 0xDBFF && i + 1 < str.length) {
      const next = str.charCodeAt(i + 1);
      if (next >= 0xDC00 && next <= 0xDFFF) {
        code = 0x10000 + ((code - 0xD800) << 10) + (next - 0xDC00);
        i += 1;
      }
    }
    if (code < 0x80) {
      bytes.push(code);
    } else if (code < 0x800) {
      bytes.push(0xC0 | (code >> 6), 0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
      bytes.push(0xE0 | (code >> 12), 0x80 | ((code >> 6) & 0x3F), 0x80 | (code & 0x3F));
    } else {
      bytes.push(0xF0 | (code >> 18), 0x80 | ((code >> 12) & 0x3F),
        0x80 | ((code >> 6) & 0x3F), 0x80 | (code & 0x3F));
    }
  }
  return new Uint8Array(bytes);
}

function splitDeviceName(full) {
  const name = String(full || '');
  const dash = name.indexOf('-');
  if (dash < 0) {
    return { prefix: name ? name + '-' : '', suffix: name };
  }
  return { prefix: name.slice(0, dash + 1), suffix: name.slice(dash + 1) };
}

function nameSuffixLimit(prefix) {
  return Math.min(16, Math.max(1, 29 - String(prefix || '').length));
}

function applyDeviceName(full, supported) {
  const parts = splitDeviceName(full);
  store.patch({
    deviceName: full || '',
    deviceNamePrefix: parts.prefix,
    deviceNameSuffix: parts.suffix,
    nameSuffixMax: nameSuffixLimit(parts.prefix),
    deviceNameSupported: !!supported
  });
}

function parseNamePayload(data, len) {
  if (len < 1) return { ok: false, message: '设备名称回包为空' };
  const status = data[3];
  if (status === 1) return { ok: false, message: '名称参数无效' };
  if (status === 2) return { ok: false, message: '设备保存失败' };
  if (status !== 0) return { ok: false, message: '未知状态 ' + status };
  return { ok: true, name: decodeUtf8(data.subarray(4, 3 + len)) };
}

function parseBuildInfo(data, len) {
  if (len < 37 || data[3] !== 1) return null;
  const otaMax = readU32BE(data, 4);
  const elfSha = bytesToHex(data.subarray(8, 40));
  let off = 40;
  let version = '';
  while (off < 3 + len && data[off] !== 0) {
    version += String.fromCharCode(data[off]);
    off += 1;
  }
  off += 1;
  let project = '';
  while (off < 3 + len && data[off] !== 0) {
    project += String.fromCharCode(data[off]);
    off += 1;
  }
  return { otaMax: otaMax, elfSha: elfSha, version: version, project: project };
}

function parseHardwareInfo(data, len) {
  if (len < 14 || data[3] !== 1) return null;
  return {
    chipId: (data[4] << 8) | data[5],
    chipRev: (data[6] << 8) | data[7],
    flash: readU32BE(data, 8),
    psram: readU32BE(data, 12),
    psramBus: data[16],
    target: decodeUtf8(data.subarray(17, 3 + len))
  };
}

let nameRequest = null;

function finishNameRequest(error, name) {
  if (!nameRequest) return;
  const pending = nameRequest;
  nameRequest = null;
  clearTimeout(pending.timer);
  if (error) pending.reject(error);
  else pending.resolve(name);
}

function requestName(channel, payload) {
  if (!store.get().connected) return Promise.reject(new Error('请先连接设备'));
  if (nameRequest) return Promise.reject(new Error('上一条名称命令尚未完成'));
  return new Promise(function (resolve, reject) {
    const timer = setTimeout(function () {
      finishNameRequest(new Error('设备未响应'));
    }, 3000);
    nameRequest = { resolve: resolve, reject: reject, timer: timer };
    send(channel, payload).catch(function (err) {
      finishNameRequest(err);
    });
  });
}

function setDeviceName(suffix) {
  const bytes = utf8Encode(suffix);
  const payload = new Uint8Array(bytes.length + 1);
  payload.set(bytes);
  return requestName(U.BLE_FILM_TRANS_CH_DEVICE_NAME_SET, payload);
}

/* ------------------------------ 初始化 ------------------------------ */

function init() {
  if (inited) return;
  inited = true;

  if (typeof wx.onBLEConnectionStateChange === 'function') {
    wx.onBLEConnectionStateChange(function (res) {
      const current = store.get();
      if (!res.connected && res.deviceId === current.deviceId) {
        handleDisconnect();
      }
    });
  }

  const onValue = function (res) {
    const current = store.get();
    if (res.deviceId && current.deviceId && res.deviceId !== current.deviceId) return;
    const resp = U.parseBleResponse(res.value);
    if (!resp) return;
    handleResponse(resp);
    responseHandlers.forEach(function (fn) {
      try {
        fn(resp);
      } catch (e) {
        console.error('[ble] response handler error', e);
      }
    });
  };

  if (typeof wx.onBLECharacteristicValueChange === 'function') {
    wx.onBLECharacteristicValueChange(onValue);
  } else if (typeof wx.onBLECharacteristicValueChanged === 'function') {
    wx.onBLECharacteristicValueChanged(onValue);
  }
}

function onResponse(fn) {
  responseHandlers.add(fn);
  return function () {
    responseHandlers.delete(fn);
  };
}

function onDisconnect(fn) {
  disconnectHandlers.add(fn);
  return function () {
    disconnectHandlers.delete(fn);
  };
}

/* ------------------------------ 扫描 ------------------------------ */

function startScan(onUpdate) {
  init();
  scanHandler = onUpdate || null;
  scanDevices = {};
  store.patch({ scanning: true, devices: [] });

  wx.openBluetoothAdapter({
    success: function () {
      if (!scanListenerReady) {
        scanListenerReady = true;
        wx.onBluetoothDeviceFound(function (res) {
        const found = res.devices || [];
        found.forEach(function (d) {
          const name = d.name || d.localName || '';
          if (name.toUpperCase().indexOf('FRAMEFILM') === -1) return;
          const item = {
            deviceId: d.deviceId,
            name: name,
            model: detectModel(name),
            RSSI: d.RSSI || -100
          };
          const old = scanDevices[item.deviceId];
          if (!old || old.RSSI !== item.RSSI) {
            scanDevices[item.deviceId] = item;
            const list = Object.keys(scanDevices).map(function (k) {
              return scanDevices[k];
            }).sort(function (a, b) {
              return b.RSSI - a.RSSI;
            });
            store.patch({ devices: list });
            if (scanHandler) scanHandler(list);
          }
        });
        });
      }

      wx.startBluetoothDevicesDiscovery({
        services: [],
        allowDuplicatesKey: true,
        interval: 0,
        success: function () {
          if (scanTimer) clearTimeout(scanTimer);
          scanTimer = setTimeout(stopScan, 15000);
        },
        fail: function () {
          store.patch({ scanning: false });
        }
      });
    },
    fail: function () {
      store.patch({ scanning: false });
    }
  });
}

function stopScan() {
  if (scanTimer) {
    clearTimeout(scanTimer);
    scanTimer = null;
  }
  wx.stopBluetoothDevicesDiscovery({
    complete: function () {
      store.patch({ scanning: false });
    }
  });
}

/* ------------------------------ 连接 ------------------------------ */

function connect(device, onStatus) {
  init();
  const status = function (text) {
    if (onStatus) onStatus(text);
  };
  stopScan();
  currentMtu = 0;
  store.patch({ connecting: true });

  return new Promise(function (resolve, reject) {
    wx.createBLEConnection({
      deviceId: device.deviceId,
      timeout: 12000,
      success: function () {
        status('已连接，正在协商 MTU');
        const afterMtu = function () {
          const discover = function () {
            status('正在发现服务');
            setTimeout(function () {
              discoverServices(device, status).then(function () {
                status('正在读取设备信息');
                store.patch({ connecting: false });
                resolve();
                setTimeout(function () {
                  sendInitQueries();
                }, 200);
              }).catch(function (err) {
                store.patch({ connecting: false });
                reject(err);
              });
            }, 300);
          };
          /* iOS 微信也可能实际协商到更大 MTU（如 251），优先读真实值再定包大小 */
          if (typeof wx.getBLEMTU === 'function') {
            wx.getBLEMTU({
              deviceId: device.deviceId,
              writeType: 'write',
              success: function (res) {
                currentMtu = (res && res.mtu) || 0;
                log.push('MTU ' + currentMtu, 'info');
                discover();
              },
              fail: discover
            });
          } else {
            discover();
          }
        };
        if (typeof wx.setBLEMTU === 'function') {
          wx.setBLEMTU({
            deviceId: device.deviceId,
            mtu: 247,
            complete: afterMtu
          });
        } else {
          afterMtu();
        }
      },
      fail: function (err) {
        store.patch({ connecting: false });
        reject(err);
      }
    });
  });
}

function discoverServices(device, status) {
  return new Promise(function (resolve, reject) {
    wx.getBLEDeviceServices({
      deviceId: device.deviceId,
      success: function (res) {
        const list = res.services || [];
        let matched = '';
        for (let i = 0; i < list.length; i++) {
          if (normalizeUuid(list[i].uuid) === normalizeUuid(TARGET_SERVICE)) {
            matched = list[i].uuid;
            break;
          }
        }
        if (!matched) {
          reject(new Error('未找到目标服务'));
          return;
        }
        status('正在发现特征值');
        wx.getBLEDeviceCharacteristics({
          deviceId: device.deviceId,
          serviceId: matched,
          success: function (charRes) {
            const chars = charRes.characteristics || [];
            let charId = '';
            for (let j = 0; j < chars.length; j++) {
              if (normalizeUuid(chars[j].uuid) === normalizeUuid(TARGET_CHAR)) {
                charId = chars[j].uuid;
                break;
              }
            }
            if (!charId) {
              reject(new Error('未找到目标特征值'));
              return;
            }
            enableNotify(device, matched, charId).then(resolve).catch(reject);
          },
          fail: reject
        });
      },
      fail: reject
    });
  });
}

function enableNotify(device, serviceId, characteristicId) {
  return new Promise(function (resolve, reject) {
    wx.notifyBLECharacteristicValueChange({
      deviceId: device.deviceId,
      serviceId: serviceId,
      characteristicId: characteristicId,
      state: true,
      success: function () {
        const model = detectModel(device.name);
        const filmType = MODEL_FILM_TYPE[model] || 'FRAMEFILM';
        const nameInfo = splitDeviceName(device.name || '');
        filmUtils.setDeviceType(filmType);
        const cfg = filmUtils.getDeviceConfig();
        store.patch({
          connected: true,
          connecting: false,
          deviceId: device.deviceId,
          serviceId: serviceId,
          characteristicId: characteristicId,
          name: device.name,
          model: model,
          screenName: cfg.displayName,
          width: cfg.screenWidth,
          height: cfg.screenHeight,
          panelId: 0,
          fileList: [],
          currentFileId: -1,
          settingsSupported: false,
          screenshotSupported: false,
          nfcSupported: false,
          deviceName: device.name || '',
          deviceNamePrefix: nameInfo.prefix,
          deviceNameSuffix: nameInfo.suffix,
          nameSuffixMax: nameSuffixLimit(nameInfo.prefix),
          deviceNameSupported: false,
          buildInfoSupported: false,
          capsSupported: false,
          hardwareInfoSupported: false
        });
        if (typeof wx.setKeepScreenOn === 'function') {
          wx.setKeepScreenOn({ keepScreenOn: true });
        }
        try {
          wx.setStorageSync('ff_last_device', {
            deviceId: device.deviceId,
            name: device.name || ''
          });
        } catch (e) {}
        resolve();
      },
      fail: reject
    });
  });
}

function handleDisconnect() {
  if (typeof wx.setKeepScreenOn === 'function') {
    wx.setKeepScreenOn({ keepScreenOn: false });
  }
  store.patch({
    connected: false,
    connecting: false,
    deviceId: '',
    serviceId: '',
    characteristicId: '',
    name: '',
    model: '',
    screenName: '',
    panelId: 0,
    width: 0,
    height: 0,
    battery: 0,
    fileList: [],
    currentFileId: -1
  });
  disconnectHandlers.forEach(function (fn) {
    try {
      fn();
    } catch (e) {}
  });
}

function disconnect() {
  const current = store.get();
  if (!current.deviceId) {
    handleDisconnect();
    return Promise.resolve();
  }
  return new Promise(function (resolve) {
    wx.closeBLEConnection({
      deviceId: current.deviceId,
      complete: function () {
        handleDisconnect();
        resolve();
      }
    });
  });
}

function isConnected() {
  return !!store.get().connected;
}

function reconnectLast() {
  let cached = null;
  try {
    cached = wx.getStorageSync('ff_last_device');
  } catch (e) {}
  if (!cached || !cached.deviceId) {
    return Promise.reject(new Error('没有可重连的设备'));
  }
  return connect({ deviceId: cached.deviceId, name: cached.name || 'FrameFilm' });
}

// 网络下载测试：0x3C 触发，1 秒轮询 0x3D，直到完成/失败
function downloadTest(onStatus) {
  store.patch({ downloadState: 0, downloadProgress: 0 });
  return send(U.BLE_FILM_TRANS_CH_CTRL_FILM_DOWNLOAD).then(function () {
    return new Promise(function (resolve, reject) {
      let elapsed = 0;
      const timer = setInterval(function () {
        elapsed += 1000;
        send(U.BLE_FILM_TRANS_CH_CTRL_FILM_DOWNLOAD_STATE).catch(function () {});
        const s = store.get();
        if (onStatus) onStatus(s.downloadState, s.downloadProgress);
        if (s.downloadState === 2 || s.downloadState === 3) {
          clearInterval(timer);
          resolve(s);
        } else if (elapsed > 120000) {
          clearInterval(timer);
          reject(new Error('下载超时'));
        }
      }, 1000);
    });
  });
}

/* ------------------------------ 收发 ------------------------------ */

function enqueue(task) {
  return new Promise(function (resolve, reject) {
    queue.push({ task: task, resolve: resolve, reject: reject });
    pump();
  });
}

function pump() {
  if (pumping) return;
  const item = queue.shift();
  if (!item) {
    pumping = false;
    return;
  }
  pumping = true;
  item.task().then(item.resolve).catch(item.reject).then(function () {
    pumping = false;
    setTimeout(pump, 0);
  });
}

function sendPacket(packet, delay) {
  return enqueue(function () {
    return new Promise(function (resolve, reject) {
      const s = store.get();
      if (!s.connected || !s.deviceId) {
        reject(new Error('未连接设备'));
        return;
      }
      const channel = packet[1];
      if (channel !== 0x02 && channel !== 0x11) {
        log.push('TX 0x' + channel.toString(16).toUpperCase() + ' LEN ' + packet[2], 'tx');
      }
      wx.writeBLECharacteristicValue({
        deviceId: s.deviceId,
        serviceId: s.serviceId,
        characteristicId: s.characteristicId,
        value: toArrayBuffer(packet),
        success: function () {
          const wait = delay === undefined ? U.BLE_CTRL_DELAY : delay;
          if (!(wait > 0)) { resolve(); return; }
          setTimeout(resolve, wait);
        },
        fail: reject
      });
    });
  });
}

function send(cmd, data, delay) {
  const packet = U.buildCmdPacket(cmd, data);
  if (!packet) return Promise.reject(new Error('无效的数据包'));
  return sendPacket(packet, delay);
}

function sendString(cmd, text, maxLen) {
  return sendPacket(U.buildStringPacket(cmd, text, maxLen || 128), U.BLE_CTRL_DELAY);
}

function sendInitQueries() {
  const cmds = [
    U.BLE_FILM_TRANS_CH_CTRL_SCREEN_RESOLUTION_GET,
    U.BLE_FILM_TRANS_CH_CTRL_PWRREAD,
    U.BLE_FILM_TRANS_CH_DEVICE_NAME_GET,
    U.BLE_FILM_TRANS_CH_BUILD_INFO_GET,
    U.BLE_FILM_TRANS_CH_CAPABILITIES_GET,
    U.BLE_FILM_TRANS_CH_HARDWARE_INFO_GET,
    U.BLE_FILM_TRANS_CH_CTRL_SLEEPONOFF_GET,
    U.BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_GET,
    U.BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_TIME_GET,
    U.BLE_FILM_TRANS_CH_CTRL_LED_MODE_GET,
    U.BLE_FILM_TRANS_CH_CTRL_SETTINGS_GET,
    U.BLE_FILM_TRANS_CH_CTRL_MODE_GET,
    U.BLE_FILM_TRANS_CH_CTRL_WIFI_ENABLE_GET,
    U.BLE_FILM_TRANS_CH_CTRL_WIFI_SSID_GET,
    U.BLE_FILM_TRANS_CH_CTRL_WIFI_PASSWORD_GET,
    U.BLE_FILM_TRANS_CH_CTRL_FILM_API_URL_GET,
    U.BLE_FILM_TRANS_CH_CTRL_WIFI_CONNECT_GET,
    U.BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_URL_GET,
    U.BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_INTERVAL_GET
  ];
  cmds.reduce(function (p, cmd) {
    return p.then(function () {
      return send(cmd).catch(function () {});
    });
  }, Promise.resolve()).then(function () {
    refreshFileList().catch(function () {});
  });
}

/* ------------------------------ 响应 ------------------------------ */

function applySettingsSnapshot(data, len) {
  const values = {};
  const end = 3 + len;
  let i = 3;
  while (i + 2 <= end) {
    const tag = data[i];
    const size = data[i + 1];
    if (i + 2 + size > end) break;
    if (size === 1) values[tag] = data[i + 2];
    else if (size === 2) values[tag] = (data[i + 2] << 8) | data[i + 3];
    else if (size === 3) {
      values[tag] = (data[i + 2] << 16) | (data[i + 3] << 8) | data[i + 4];
    }
    i += 2 + size;
  }

  const patch = { settingsSupported: true };
  if (values[U.BLE_SETTINGS_TAG_SLEEP_TIMEOUT] !== undefined) {
    patch.sleepTimeoutSec = values[U.BLE_SETTINGS_TAG_SLEEP_TIMEOUT];
  }
  if (values[U.BLE_SETTINGS_TAG_LED_BRIGHTNESS] !== undefined) {
    patch.ledBrightness = values[U.BLE_SETTINGS_TAG_LED_BRIGHTNESS];
  }
  if (values[U.BLE_SETTINGS_TAG_LED_MODE] !== undefined) {
    patch.ledMode = values[U.BLE_SETTINGS_TAG_LED_MODE];
  }
  if (values[U.BLE_SETTINGS_TAG_LED_EFFECT] !== undefined) {
    patch.ledEffect = values[U.BLE_SETTINGS_TAG_LED_EFFECT];
  }
  if (values[U.BLE_SETTINGS_TAG_LED_BREATH_COLOR] !== undefined) {
    patch.ledBreathColor = values[U.BLE_SETTINGS_TAG_LED_BREATH_COLOR];
  }
  if (values[U.BLE_SETTINGS_TAG_LED_RAINBOW_COLOR] !== undefined) {
    patch.ledRainbowColor = values[U.BLE_SETTINGS_TAG_LED_RAINBOW_COLOR];
  }
  if (values[U.BLE_SETTINGS_TAG_LANGUAGE] !== undefined) {
    patch.language = values[U.BLE_SETTINGS_TAG_LANGUAGE];
  }
  if (values[U.BLE_SETTINGS_TAG_BOOT_PAGE] !== undefined) {
    patch.bootPage = values[U.BLE_SETTINGS_TAG_BOOT_PAGE];
  }
  if (values[U.BLE_SETTINGS_TAG_START_APP] !== undefined) {
    patch.startApp = values[U.BLE_SETTINGS_TAG_START_APP];
  }
  if (values[U.BLE_SETTINGS_TAG_SCREENSHOT] !== undefined) {
    patch.screenshot = values[U.BLE_SETTINGS_TAG_SCREENSHOT];
    patch.screenshotSupported = true;
  }
  if (values[U.BLE_SETTINGS_TAG_NFC] !== undefined) {
    patch.nfc = values[U.BLE_SETTINGS_TAG_NFC];
    patch.nfcSupported = true;
  }
  if (values[U.BLE_SETTINGS_TAG_BT] !== undefined) {
    patch.btEnable = values[U.BLE_SETTINGS_TAG_BT];
  }
  if (values[U.BLE_SETTINGS_TAG_WIFI] !== undefined) {
    patch.wifiEnable = values[U.BLE_SETTINGS_TAG_WIFI];
  }
  if (values[U.BLE_SETTINGS_TAG_SLEEP_MODE] !== undefined) {
    patch.sleepOnOff = values[U.BLE_SETTINGS_TAG_SLEEP_MODE];
  }
  if (values[U.BLE_SETTINGS_TAG_AUTO_WAKE] !== undefined) {
    patch.autoWake = values[U.BLE_SETTINGS_TAG_AUTO_WAKE];
  }
  if (values[U.BLE_SETTINGS_TAG_WAKE_INTERVAL] !== undefined) {
    patch.wakeMinutes = values[U.BLE_SETTINGS_TAG_WAKE_INTERVAL];
  }
  store.patch(patch);
}

function handleResponse(resp) {
  const data = resp.data;
  const len = resp.cmdLen;
  if (resp.cmdType !== 0x02 && resp.cmdType !== 0x11 && resp.cmdType !== 0x06) {
    log.push('RX 0x' + resp.cmdType.toString(16).toUpperCase() + ' LEN ' + len, 'rx');
  }
  switch (resp.cmdType) {
    case U.BLE_FILM_TRANS_CH_CTRL_PWRREAD:
      if (len === 1) store.patch({ battery: data[3] });
      break;

    case U.BLE_FILM_TRANS_CH_CTRL_SCREEN_RESOLUTION_GET:
      /* 传输屏障的 0x42 只用于放行，不重复刷新机型/屏幕参数 */
      if (!barrierProbeActive) {
        applyScreen(len === 5 ? data[3] : 0,
          len === 5 ? ((data[4] << 8) | data[5]) : ((data[3] << 8) | data[4]),
          len === 5 ? ((data[6] << 8) | data[7]) : ((data[5] << 8) | data[6]));
      }
      break;

    case U.BLE_FILM_TRANS_CH_DEVICE_NAME_GET:
    case U.BLE_FILM_TRANS_CH_DEVICE_NAME_SET: {
      const parsed = parseNamePayload(data, len);
      if (parsed.ok) {
        applyDeviceName(parsed.name, true);
        finishNameRequest(null, parsed.name);
      } else {
        finishNameRequest(new Error(parsed.message));
      }
      break;
    }

    case U.BLE_FILM_TRANS_CH_BUILD_INFO_GET: {
      const build = parseBuildInfo(data, len);
      if (build) {
        store.patch({
          fwVersion: build.version,
          fwProject: build.project,
          fwElfSha: build.elfSha,
          otaMax: build.otaMax,
          buildInfoSupported: true
        });
      }
      break;
    }

    case U.BLE_FILM_TRANS_CH_CAPABILITIES_GET:
      if (len === 5 && data[3] === 1) {
        store.patch({ capsFlags: readU32BE(data, 4), capsSupported: true });
      }
      break;

    case U.BLE_FILM_TRANS_CH_HARDWARE_INFO_GET: {
      const hw = parseHardwareInfo(data, len);
      if (hw) {
        store.patch({
          hwTarget: hw.target,
          hwChipId: hw.chipId,
          hwChipRev: hw.chipRev,
          hwFlash: hw.flash,
          hwPsram: hw.psram,
          hwPsramBus: hw.psramBus,
          hardwareInfoSupported: true
        });
      }
      break;
    }

    case U.BLE_FILM_TRANS_CH_FILE_LIST:
      parseFileList(data, len);
      break;

    case U.BLE_FILM_TRANS_CH_FILE_DISPLAY_GET:
      if (len === 1) store.patch({ currentFileId: data[3] });
      break;

    case U.BLE_FILM_TRANS_CH_CTRL_SLEEPONOFF_GET:
      if (len === 1) store.patch({ sleepOnOff: data[3] });
      break;

    case U.BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_GET:
      if (len === 1) store.patch({ autoWake: data[3] });
      break;

    case U.BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_TIME_GET:
      if (len === 2) store.patch({ wakeMinutes: (data[3] << 8) | data[4] });
      break;

    case U.BLE_FILM_TRANS_CH_CTRL_LED_MODE_GET:
      if (len === 1) store.patch({ ledMode: data[3] });
      break;

    case U.BLE_FILM_TRANS_CH_CTRL_SETTINGS:
    case U.BLE_FILM_TRANS_CH_CTRL_SETTINGS_GET:
      if (len > 0) applySettingsSnapshot(data, len);
      break;

    case U.BLE_FILM_TRANS_CH_CTRL_MODE_GET:
      if (len === 1) store.patch({ photoMode: data[3] });
      break;

    case U.BLE_FILM_TRANS_CH_CTRL_FILM_DOWNLOAD_STATE:
      if (len === 2) store.patch({ downloadState: data[3], downloadProgress: data[4] });
      break;

    case U.BLE_FILM_TRANS_CH_CTRL_WIFI_ENABLE_GET:
      if (len === 1) store.patch({ wifiEnable: data[3] });
      break;

    case U.BLE_FILM_TRANS_CH_CTRL_WIFI_SSID_GET:
      if (len > 0) store.patch({ ssid: decodeUtf8(data.subarray(3, 3 + len)) });
      break;

    case U.BLE_FILM_TRANS_CH_CTRL_WIFI_PASSWORD_GET:
      if (len > 0) store.patch({ password: decodeUtf8(data.subarray(3, 3 + len)) });
      break;

    case U.BLE_FILM_TRANS_CH_CTRL_FILM_API_URL_GET:
      if (len > 0) store.patch({ apiUrl: decodeUtf8(data.subarray(3, 3 + len)) });
      break;

    case U.BLE_FILM_TRANS_CH_CTRL_WIFI_CONNECT_GET:
      if (len === 1) store.patch({ wifiConnected: data[3] });
      break;

    case U.BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_URL_GET:
      if (len > 0) store.patch({ heartbeatUrl: decodeUtf8(data.subarray(3, 3 + len)) });
      break;

    case U.BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_INTERVAL_GET:
      if (len === 1) store.patch({ heartbeatInterval: data[3] });
      break;

    default:
      break;
  }
}

function applyScreen(panelId, width, height) {
  if (!width || !height) return;
  const current = store.get();
  const isArk = current.model === 'FRAMEFILMARK';

  if (panelId && filmUtils.PANEL_CONFIGS[panelId]) {
    filmUtils.applyScreenParams(panelId, width, height);
    // 通行证版身份由广播名决定，屏幕参数只校正几何
    if (isArk) filmUtils.setDeviceType('FRAMEFILMPRO');
  } else {
    const cfg = filmUtils.getDeviceConfig();
    cfg.screenWidth = width;
    cfg.screenHeight = height;
    cfg.canvasWidth = cfg.isPortraitPanel ? height : width;
    cfg.canvasHeight = cfg.isPortraitPanel ? width : height;
  }

  const cfg = filmUtils.getDeviceConfig();
  if (isArk && cfg.colorCount === 4) cfg.colorCount = 6;
  store.patch({
    panelId: panelId || current.panelId,
    width: cfg.screenWidth,
    height: cfg.screenHeight,
    screenName: cfg.displayName
  });
}

function parseFileList(data, len) {
  if (len < 2) return;
  const fileId = data[3];
  const nameLen = data[4];
  if (nameLen <= 0 || 5 + nameLen > data.length) return;
  const name = decodeUtf8(data.subarray(5, 5 + nameLen));
  const list = (store.get().fileList || []).slice();
  let found = false;
  for (let i = 0; i < list.length; i++) {
    if (list[i].fileId === fileId) {
      list[i].name = name;
      found = true;
      break;
    }
  }
  if (!found) list.push({ fileId: fileId, name: name });
  list.sort(function (a, b) {
    return a.fileId - b.fileId;
  });
  store.patch({ fileList: list });
}

/* ------------------------------ 文件列表 ------------------------------ */

function refreshFileList() {
  if (fileRefreshActive) return Promise.resolve(store.get().fileList);
  fileRefreshActive = true;
  store.patch({ fileList: [] });

  return send(U.BLE_FILM_TRANS_CH_FILE_LIST).then(function () {
    return new Promise(function (resolve) {
      const started = Date.now();
      let last = -1;
      let stable = 0;
      const timer = setInterval(function () {
        const count = (store.get().fileList || []).length;
        if (count === last) stable += 1;
        else stable = 0;
        last = count;
        const elapsed = Date.now() - started;
        if ((stable >= 2 && elapsed > 1200) || elapsed > 15000) {
          clearInterval(timer);
          send(U.BLE_FILM_TRANS_CH_FILE_DISPLAY_GET).catch(function () {});
          resolve(store.get().fileList);
        }
      }, 600);
    });
  }).then(function (list) {
    fileRefreshActive = false;
    return list;
  }).catch(function (err) {
    fileRefreshActive = false;
    throw err;
  });
}

/* ------------------------------ 文件传输 ------------------------------ */

function normalizeFileName(name) {
  let base = String(name || 'image.film').replace(/[^\x20-\x7e]/g, '');
  base = base.replace(/[\/\\:*?"<>|]/g, '_').trim();
  if (!base || base === '.film') base = 'image.film';
  if (!/\.film$/i.test(base)) base += '.film';
  if (base.length > 50) {
    base = base.slice(0, 45) + '.film';
  }
  return base || 'image.film';
}

function cancelTransfer() {
  abortFlag = true;
}

/* 数据包窗口化发送：不逐包等回调，保持若干包在途，避免每个连接事件都被 JS 回调间隔拖慢。
   控制命令仍走 enqueue 串行；数据包直接写，顺序由 BLE 栈保证。 */
/* iOS 的 CoreBluetooth 队列更保守，窗口小一些；Android 可以更大 */
const DATA_WINDOW = IS_APPLE ? 4 : 8;
const DATA_BARRIER = 16;
/* 微信默认写模式是「iOS 用 write（带响应）、Android 用 writeNoResponse」，
   带响应写在 15ms 连接间隔下每包都要等一个 ATT 回执，200KB 约 40s。
   特征本身带 WRITE_NR 属性，这里显式指定无响应写；老基础库会忽略该参数，
   特征不支持时（errCode 10007）自动退回带响应写。 */
let dataWriteMode = 'writeNoResponse';
let barrierProbeActive = false;

function writeDataWindow(makePacket, total, onProgress) {
  return new Promise(function (resolve, reject) {
    log.push('数据写入模式 ' + dataWriteMode + '，' + total + ' 包', 'info');
    let next = 0;
    let inflight = 0;
    let completed = 0;
    let sinceBarrier = 0;
    let barrierWaiting = false;
    let settled = false;
    let lastPct = -1;

    const fail = function (err) {
      if (settled) return;
      settled = true;
      reject(err);
    };

    const reportProgress = function (pct) {
      if (!onProgress || pct === lastPct) return;
      lastPct = pct;
      onProgress(pct);
    };

    const writeRaw = function (packet, onSuccess, onFail, forceWrite, retried) {
      const s = store.get();
      const opts = {
        deviceId: s.deviceId,
        serviceId: s.serviceId,
        characteristicId: s.characteristicId,
        value: toArrayBuffer(packet),
        success: onSuccess,
        fail: function (err) {
          /* 特征不支持无响应写时退回带响应写，整条传输只降级一次 */
          if (!forceWrite && dataWriteMode === 'writeNoResponse' && err && err.errCode === 10007) {
            dataWriteMode = 'write';
            writeRaw(packet, onSuccess, onFail, true, retried);
            return;
          }
          /* 无响应写并发发送偶发系统错误，退避后重发一次 */
          if (!forceWrite && !retried) {
            setTimeout(function () { writeRaw(packet, onSuccess, onFail, forceWrite, true); }, 20);
            return;
          }
          if (onFail) onFail(err);
        }
      };
      if (!forceWrite) opts.writeType = dataWriteMode;
      wx.writeBLECharacteristicValue(opts);
    };

    /* 0x42 屏障：数据包发到第 N 包时先停发，等设备回包再继续，保证进度条不虚跑 */
    const sendBarrier = function (finalBarrier) {
      barrierWaiting = true;
      barrierProbeActive = true;
      const packet = U.buildCmdPacket(U.BLE_FILM_TRANS_CH_CTRL_SCREEN_RESOLUTION_GET);
      let done = false;
      const finish = function (err) {
        if (done) return;
        done = true;
        off();
        clearTimeout(timer);
        barrierWaiting = false;
        barrierProbeActive = false;
        if (err) { fail(err); return; }
        sinceBarrier = 0;
        if (finalBarrier) {
          reportProgress(100);
          if (!settled) { settled = true; resolve(); }
          return;
        }
        pump();
      };
      const off = onResponse(function (resp) {
        if (resp && resp.cmdType === U.BLE_FILM_TRANS_CH_CTRL_SCREEN_RESOLUTION_GET) {
          finish(null);
        }
      });
      const timer = setTimeout(function () { finish(new Error('设备处理超时')); }, 10000);
      /* 屏障本身用带响应写，保证这条命令一定送达（回包仍以 0x42 通知为准） */
      writeRaw(packet, function () { /* 屏障以 0x42 回包为准，不看写回执 */ },
        function (err) { finish(new Error((err && err.errMsg) || '屏障写入失败')); }, true);
    };

    const pump = function () {
      if (settled || barrierWaiting) return;
      if (next >= total && inflight === 0) {
        if (sinceBarrier > 0) { sendBarrier(true); }
        else if (!settled) { settled = true; resolve(); }
        return;
      }
      if (abortFlag) {
        fail(new Error('已取消'));
        return;
      }
      while (inflight < DATA_WINDOW && next < total) {
        if (sinceBarrier >= DATA_BARRIER) {
          sendBarrier(false);
          return;
        }
        const index = next++;
        sinceBarrier += 1;
        inflight += 1;
        writeRaw(makePacket(index), function () {
          inflight -= 1;
          completed += 1;
          /* 最后还有屏障，先不报 100%，避免进度满了设备还在收 */
          reportProgress(Math.min(99, Math.round(completed / total * 100)));
          pump();
        }, function (err) {
          fail(new Error((err && err.errMsg) || '写入失败'));
        });
      }
    };

    if (total <= 0) {
      resolve();
      return;
    }
    pump();
  });
}

function supportsZlibUpload() {
  const s = store.get();
  return !!(s.capsSupported && (s.capsFlags & U.BLE_CAPS_FLAG_ZLIB_UPLOAD));
}

function uploadFilm(fileData, fileName, onProgress) {
  abortFlag = false;
  const name = normalizeFileName(fileName);
  /* 设备宣告 0x59 bit17 时先做 zlib 压缩；无收益/失败自动回落原始文件 */
  let wireData = fileData;
  let compressed = false;
  if (supportsZlibUpload()) {
    const packed = filmCompress.maybeCompressFilm(fileData);
    if (packed) {
      wireData = packed;
      compressed = true;
      log.push('zlib 压缩: ' + fileData.length + ' -> ' + packed.length + ' 字节 (' +
        Math.round(packed.length * 100 / fileData.length) + '%)', 'info');
    }
  }
  return send(U.BLE_FILM_TRANS_CH_FILE_START)
    .then(function () {
      return sendPacket(U.buildFileNamePacket(name), U.BLE_CTRL_DELAY);
    })
    .then(function () {
      return sendPacket(U.buildFileLenPacket(wireData.length, compressed), U.BLE_CTRL_DELAY);
    })
    .then(function () {
      const CHUNK = chunkSize();
      const total = Math.ceil(wireData.length / CHUNK);
      const make = function (index) {
        const start = index * CHUNK;
        const end = Math.min(start + CHUNK, wireData.length);
        const chunk = wireData.subarray ? wireData.subarray(start, end) : wireData.slice(start, end);
        return U.buildFileDataPacket(chunk);
      };
      return writeDataWindow(make, total, onProgress);
    })
    .then(function () {
      return send(U.BLE_FILM_TRANS_CH_FILE_STOP);
    });
}

function uploadOta(fileData, onProgress) {
  abortFlag = false;
  const lenPacket = (function () {
    const p = new Uint8Array(8);
    p[0] = U.BLE_CMD_HEAD;
    p[1] = U.BLE_FILM_TRANS_CH_OTA_LEN;
    p[2] = 4;
    p[3] = (fileData.length >> 24) & 0xFF;
    p[4] = (fileData.length >> 16) & 0xFF;
    p[5] = (fileData.length >> 8) & 0xFF;
    p[6] = fileData.length & 0xFF;
    p[7] = U.calculateChecksum(p, 7);
    return p;
  })();

  // OTA_LEN 会同步擦除分区，必须等设备就绪
  return sendPacket(lenPacket, 5000).then(function () {
    const CHUNK = chunkSize();
    const total = Math.ceil(fileData.length / CHUNK);
    const make = function (index) {
      const start = index * CHUNK;
      const end = Math.min(start + CHUNK, fileData.length);
      const chunk = fileData.subarray ? fileData.subarray(start, end) : fileData.slice(start, end);
      const packet = new Uint8Array(4 + chunk.length);
      packet[0] = U.BLE_CMD_HEAD;
      packet[1] = U.BLE_FILM_TRANS_CH_OTA_DATA;
      packet[2] = chunk.length;
      packet.set(chunk, 3);
      packet[packet.length - 1] = U.calculateChecksum(packet, packet.length - 1);
      return packet;
    };
    return writeDataWindow(make, total, onProgress);
  }).then(function () {
    return send(U.BLE_FILM_TRANS_CH_OTA_STOP);
  });
}

module.exports = {
  init,
  onResponse,
  onDisconnect,
  startScan,
  stopScan,
  connect,
  disconnect,
  isConnected,
  reconnectLast,
  downloadTest,
  setDeviceName,
  send,
  sendString,
  sendPacket,
  refreshFileList,
  uploadFilm,
  uploadOta,
  cancelTransfer,
  normalizeFileName,
  detectModel
};
