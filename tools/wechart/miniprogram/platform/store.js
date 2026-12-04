// 全局状态：单例，页面与组件通过 subscribe 订阅
const state = {
  connected: false,
  connecting: false,
  scanning: false,
  devices: [],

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
  currentFileId: -1,

  sleepOnOff: 0,
  autoWake: 0,
  wakeMinutes: 60,

  /* 系统设置 TLV（0x62/0x6F） */
  settingsSupported: false,
  sleepTimeoutSec: 60,
  ledMode: 0,
  ledBrightness: 10,
  ledEffect: 0,
  ledBreathColor: 0xFFFFFF,
  ledRainbowColor: 0x00FFFF,
  language: 0,
  bootPage: 0,
  startApp: 0,
  screenshot: 0,
  screenshotSupported: false,
  nfc: 0,
  nfcSupported: false,
  btEnable: 1,

  /* 设备信息（0x54 / 0x56 / 0x59 / 0x5D） */
  deviceName: '',
  deviceNamePrefix: '',
  deviceNameSuffix: '',
  nameSuffixMax: 16,
  deviceNameSupported: false,
  fwVersion: '',
  fwProject: '',
  fwElfSha: '',
  otaMax: 0,
  buildInfoSupported: false,
  capsFlags: 0,
  capsSupported: false,
  hwTarget: '',
  hwChipId: 0,
  hwChipRev: 0,
  hwFlash: 0,
  hwPsram: 0,
  hwPsramBus: 0,
  hardwareInfoSupported: false,

  photoMode: 0,
  downloadState: 0,
  downloadProgress: 0,

  wifiEnable: 0,
  ssid: '',
  password: '',
  apiUrl: '',
  wifiConnected: 0,

  heartbeatUrl: '',
  heartbeatInterval: 60,

  // 页面间一次性的轻量数据，不落盘
  batchPaths: [],
  pendingImage: '',
  pendingName: ''
};

const listeners = new Set();

function get() {
  return state;
}

function patch(partial) {
  if (!partial) return state;
  Object.keys(partial).forEach(function (key) {
    state[key] = partial[key];
  });
  listeners.forEach(function (fn) {
    try {
      fn(state);
    } catch (e) {
      console.error('[store] listener error', e);
    }
  });
  return state;
}

function subscribe(fn) {
  listeners.add(fn);
  return function () {
    listeners.delete(fn);
  };
}

module.exports = { get, patch, subscribe };
