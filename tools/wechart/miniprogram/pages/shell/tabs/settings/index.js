const store = require('../../../../platform/store');
const ble = require('../../../../platform/ble');
const media = require('../../../../platform/media');
const toast = require('../../../../platform/toast');
const U = require('../../../../utils/ble-utils');
const debugLog = require('../../../../platform/log');
const createDefaults = require('../../../../utils/create-defaults');

const VERSION = '1.1.0';

const SLEEP_TIMEOUT_OPTIONS = [
  { label: '30秒', value: '30' },
  { label: '1分钟', value: '60' },
  { label: '2分钟', value: '120' },
  { label: '5分钟', value: '300' },
  { label: '10分钟', value: '600' },
  { label: '30分钟', value: '1800' }
];
const LED_MODE_OPTIONS = [
  { label: '常亮', value: '0' },
  { label: '常灭', value: '1' },
  { label: '自动', value: '2' }
];
const LED_EFFECT_OPTIONS = [
  { label: '呼吸', value: '0' },
  { label: '渐变', value: '1' }
];
const LANGUAGE_OPTIONS = [
  { label: '简体中文', value: '0' },
  { label: 'English', value: '1' }
];
const BOOT_PAGE_OPTIONS = [
  { label: '显示开机画面', value: '0' },
  { label: '跳过', value: '1' }
];
const START_APP_OPTIONS = [
  { label: '主菜单', value: '0' },
  { label: '上次应用', value: '1' },
  { label: '图片', value: '2' },
  { label: '模板', value: '3' },
  { label: '时钟', value: '4' },
  { label: '动图', value: '5' },
  { label: '系统设置', value: '6' },
  { label: '通行证', value: '7' },
  { label: '卡包', value: '8' },
  { label: '宠物', value: '9' }
];
const CAP_LABELS = [
  [0, '8bpp 彩色'], [1, 'WiFi 传图'], [2, '目录清单'], [3, '原子打开'],
  [4, 'SoftAP'], [5, 'ABC9'], [6, '硬件识别'], [7, 'NFC'],
  [8, '文件管理'], [9, '截图'], [10, '全屏通行证'], [12, '校验 OTA'],
  [16, '灯效设置'], [17, 'zlib 压缩传图']
];

function rgbToCss(rgb) {
  const value = Number(rgb) & 0xFFFFFF;
  return '#' + ('000000' + value.toString(16)).slice(-6).toUpperCase();
}

function hsvToRgb(h, s, v) {
  h = ((h % 360) + 360) % 360;
  s = Math.max(0, Math.min(1, s));
  v = Math.max(0, Math.min(1, v));
  const c = v * s;
  const hp = h / 60;
  const x = c * (1 - Math.abs((hp % 2) - 1));
  let r = 0, g = 0, b = 0;
  if (hp < 1) { r = c; g = x; }
  else if (hp < 2) { r = x; g = c; }
  else if (hp < 3) { g = c; b = x; }
  else if (hp < 4) { g = x; b = c; }
  else if (hp < 5) { r = x; b = c; }
  else { r = c; b = x; }
  const m = v - c;
  return ((Math.round((r + m) * 255) << 16) |
          (Math.round((g + m) * 255) << 8) |
          Math.round((b + m) * 255)) >>> 0;
}

function rgbToHsv(rgb) {
  const value = Number(rgb) & 0xFFFFFF;
  const r = ((value >> 16) & 0xFF) / 255;
  const g = ((value >> 8) & 0xFF) / 255;
  const b = (value & 0xFF) / 255;
  const max = Math.max(r, g, b);
  const min = Math.min(r, g, b);
  const delta = max - min;
  let h = 0;
  if (delta !== 0) {
    if (max === r) h = ((g - b) / delta) % 6;
    else if (max === g) h = (b - r) / delta + 2;
    else h = (r - g) / delta + 4;
    h *= 60;
    if (h < 0) h += 360;
  }
  return { h: h, s: max === 0 ? 0 : delta / max, v: max };
}

function wheelPosFromHsv(hue, sat) {
  const angle = (hue - 90) * Math.PI / 180;
  return {
    x: 50 + Math.cos(angle) * sat * 43.3,
    y: 50 + Math.sin(angle) * sat * 43.3
  };
}

function wheelPos(rgb, hueOnly) {
  const hsv = rgbToHsv(rgb);
  const hue = hueOnly && hsv.s < 0.05 ? 180 : hsv.h;
  return wheelPosFromHsv(hue, hueOnly ? 1 : hsv.s);
}

function formatMB(bytes) {
  if (!bytes) return '未知';
  const mb = bytes / (1024 * 1024);
  return (mb % 1 === 0 ? mb.toFixed(0) : mb.toFixed(1)) + ' MB';
}

function describeCaps(flags) {
  if (!flags) return '基础';
  const names = [];
  CAP_LABELS.forEach(function (item) {
    if (flags & (1 << item[0])) names.push(item[1]);
  });
  return names.length ? names.join(' / ') : '基础';
}

function utf8Length(text) {
  const str = String(text || '');
  let bytes = 0;
  for (let i = 0; i < str.length; i++) {
    const code = str.charCodeAt(i);
    if (code < 0x80) {
      bytes += 1;
    } else if (code < 0x800) {
      bytes += 2;
    } else if (code >= 0xD800 && code <= 0xDBFF && i + 1 < str.length) {
      bytes += 4;
      i += 1;
    } else {
      bytes += 3;
    }
  }
  return bytes;
}

Component({
  options: {
    styleIsolation: 'apply-shared'
  },
  data: {
    connected: false,
    sleepOnOff: 0,
    autoWake: 0,
    wakeMinutes: 60,
    wakeLabel: '1小时',

    isArk: false,
    isDock: false,
    hasLed: true,
    settingsSupported: false,
    sleepTimeoutValue: '60',
    sleepTimeoutOptions: SLEEP_TIMEOUT_OPTIONS,
    ledModeValue: '0',
    ledModeOptions: LED_MODE_OPTIONS,
    ledEffectValue: '0',
    ledEffectOptions: LED_EFFECT_OPTIONS,
    ledBreathColorValue: '16777215',
    ledRainbowColorValue: '65535',
    ledBreathColorCss: '#FFFFFF',
    ledRainbowColorCss: '#00FFFF',
    ledBreathWheelX: 50,
    ledBreathWheelY: 50,
    ledRainbowWheelX: 50,
    ledRainbowWheelY: 93.3,
    ledExtendedSupported: false,
    ledBrightness: 10,
    languageValue: '0',
    languageOptions: LANGUAGE_OPTIONS,
    bootPageValue: '0',
    bootPageOptions: BOOT_PAGE_OPTIONS,
    startAppValue: '0',
    startAppOptions: START_APP_OPTIONS,
    screenshot: 0,
    screenshotSupported: false,
    nfc: 0,
    nfcSupported: false,
    btEnable: 1,

    deviceName: '',
    deviceNameSuffix: '',
    nameSuffixMax: 16,
    deviceNameSupported: false,
    nameInput: '',
    nameBytes: 0,
    nameSaving: false,
    fwText: '',
    fwElfShort: '',
    otaMaxText: '',
    capsText: '',
    hwTarget: '',
    hwChipText: '',
    hwFlashText: '',
    hwPsramText: '',
    hasBuildInfo: false,
    hasCaps: false,
    hasHardwareInfo: false,

    fileList: [],
    selectedCount: 0,
    allSelected: false,
    photoMode: 0,
    wifiEnable: 0,

    otaName: '',
    otaSize: 0,
    otaProgress: 0,
    otaRunning: false,
    otaStatus: '',

    debugOpen: false,
    logs: [],

    algoValue: createDefaults.DEFAULT_TYPE,
    algoOptions: createDefaults.options(),
    version: VERSION
  },

  lifetimes: {
    attached: function () {
      this._selected = {};
      this._unsub = store.subscribe(this._sync.bind(this));
      this._unsubLog = debugLog.subscribe(this._onLog.bind(this));
      this._sync(store.get());

      this.setData({ algoValue: createDefaults.getType() });
    },
    detached: function () {
      if (this._unsub) this._unsub();
      if (this._unsubLog) this._unsubLog();
    }
  },

  methods: {
    _sync: function (state) {
      const wifi = state.wifiEnable || 0;
      const mode = (!wifi && state.photoMode === 2) ? 1 : (state.photoMode || 0);
      const upper = String(state.name || '').toUpperCase();
      const sleepSec = state.sleepTimeoutSec || 60;
      const ledBrightness = state.ledBrightness === undefined ? 10 : state.ledBrightness;
      const ledBreathColor = state.ledBreathColor === undefined ? 16777215 : state.ledBreathColor;
      const ledRainbowColor = state.ledRainbowColor === undefined ? 65535 : state.ledRainbowColor;
      const breathPos = wheelPos(ledBreathColor, false);
      const rainbowPos = wheelPos(ledRainbowColor, true);
      const fwElf = state.fwElfSha || '';
      const fwText = [state.fwVersion, state.fwProject].filter(Boolean).join(' · ');
      const hwChipText = state.hardwareInfoSupported
        ? '0x' + Number(state.hwChipId || 0).toString(16).toUpperCase() +
          ' rev ' + Number(state.hwChipRev || 0)
        : '';
      const busName = state.hwPsramBus === 2 ? 'Octal' : (state.hwPsramBus === 1 ? 'Quad' : '');
      const hwPsramText = state.hwPsram
        ? formatMB(state.hwPsram) + (busName ? ' · ' + busName : '')
        : '';
      this.setData({
        connected: state.connected,
        sleepOnOff: state.sleepOnOff,
        autoWake: state.autoWake,
        wakeMinutes: state.wakeMinutes,
        wakeLabel: U.formatDuration(state.wakeMinutes || 60),
        photoMode: mode,
        wifiEnable: wifi,
        isArk: state.model === 'FRAMEFILMARK',
        isDock: state.model === 'FRAMEFILMDOCK',
        hasLed: upper.indexOf('MAX') === -1 && upper.indexOf('BLUINK') === -1,
        settingsSupported: !!state.settingsSupported,
        sleepTimeoutValue: String(sleepSec),
        ledModeValue: String(state.ledMode || 0),
        ledEffectValue: String(state.ledEffect || 0),
        ledBreathColorValue: String(ledBreathColor),
        ledRainbowColorValue: String(ledRainbowColor),
        ledBreathColorCss: rgbToCss(ledBreathColor),
        ledRainbowColorCss: rgbToCss(ledRainbowColor),
        ledBreathWheelX: breathPos.x,
        ledBreathWheelY: breathPos.y,
        ledRainbowWheelX: rainbowPos.x,
        ledRainbowWheelY: rainbowPos.y,
        ledExtendedSupported: !!(state.capsFlags & (1 << 16)),
        ledBrightness: ledBrightness,
        languageValue: String(state.language || 0),
        bootPageValue: String(state.bootPage || 0),
        startAppValue: String(state.startApp || 0),
        screenshot: state.screenshot || 0,
        screenshotSupported: !!state.screenshotSupported,
        nfc: state.nfc || 0,
        nfcSupported: !!state.nfcSupported,
        btEnable: state.btEnable === undefined ? 1 : state.btEnable,
        deviceName: state.deviceName || '',
        deviceNameSuffix: state.deviceNameSuffix || '',
        nameSuffixMax: state.nameSuffixMax || 16,
        deviceNameSupported: !!state.deviceNameSupported,
        fwText: fwText,
        fwElfShort: fwElf ? fwElf.slice(0, 16) + '…' : '',
        otaMaxText: state.otaMax ? formatMB(state.otaMax) : '',
        capsText: describeCaps(state.capsFlags),
        hwTarget: state.hwTarget || '',
        hwChipText: hwChipText,
        hwFlashText: state.hwFlash ? formatMB(state.hwFlash) : '',
        hwPsramText: hwPsramText,
        hasBuildInfo: !!state.buildInfoSupported,
        hasCaps: !!state.capsSupported,
        hasHardwareInfo: !!state.hardwareInfoSupported
      });
      this._syncFiles(state);
    },

    _syncFiles: function (state) {
      const selected = this._selected || {};
      const list = (state.fileList || []).map(function (item) {
        return {
          fileId: item.fileId,
          name: item.name,
          selected: !!selected[item.fileId],
          current: item.fileId === state.currentFileId
        };
      });
      const selectedCount = list.filter(function (item) {
        return item.selected;
      }).length;
      this.setData({
        fileList: list,
        selectedCount: selectedCount,
        allSelected: list.length > 0 && selectedCount === list.length
      });
    },

    _onLog: function (logs) {
      if (!this.data.debugOpen) return;
      this.setData({ logs: logs.slice(-80) });
    },

    onRefreshFiles: function () {
      if (!this.data.connected) {
        toast.show('请先连接设备', 'warn');
        return;
      }
      ble.refreshFileList().then(function (list) {
        toast.show('已刷新，共 ' + (list || []).length + ' 个文件', 'ok');
      }).catch(function () {
        toast.show('刷新失败', 'error');
      });
    },

    toggleSelect: function (e) {
      const id = Number(e.currentTarget.dataset.id);
      if (Number.isNaN(id)) return;
      this._selected[id] = !this._selected[id];
      if (!this._selected[id]) delete this._selected[id];
      this._syncFiles(store.get());
    },

    toggleSelectAll: function () {
      if (this.data.allSelected) {
        this._selected = {};
      } else {
        const selected = {};
        this.data.fileList.forEach(function (item) {
          selected[item.fileId] = true;
        });
        this._selected = selected;
      }
      this._syncFiles(store.get());
    },

    deleteSelected: function () {
      if (!this._requireConnected()) return;
      const ids = Object.keys(this._selected).map(Number);
      if (!ids.length) return;
      wx.showModal({
        title: '删除文件',
        content: '确定删除选中的 ' + ids.length + ' 个文件？',
        confirmText: '删除',
        confirmColor: '#B3261E',
        success: function (res) {
          if (!res.confirm) return;
          let chain = Promise.resolve();
          ids.forEach(function (id) {
            chain = chain.then(function () {
              return ble.send(U.BLE_FILM_TRANS_CH_FILE_DELETE, id);
            });
          });
          chain.then(function () {
            this._selected = {};
            toast.show('已删除', 'ok');
            return ble.refreshFileList();
          }.bind(this)).catch(function () {
            toast.show('删除失败', 'error');
          });
        }.bind(this)
      });
    },

    displaySelected: function () {
      if (!this._requireConnected()) return;
      const ids = Object.keys(this._selected).map(Number);
      if (ids.length !== 1) {
        toast.show('请选择 1 个文件', 'warn');
        return;
      }
      ble.send(U.BLE_FILM_TRANS_CH_FILE_DISPLAY, ids[0]).then(function () {
        store.patch({ currentFileId: ids[0] });
        toast.show('已切换显示', 'ok');
      }).catch(function () {
        toast.show('切换失败', 'error');
      });
    },

    setPhotoMode: function (e) {
      if (!this._requireConnected()) return;
      const mode = e.currentTarget.dataset.mode;
      const map = { manual: 0, auto: 1, wifi: 2 };
      const value = map[mode];
      if (value === undefined) return;
      if (mode === 'wifi' && !this.data.wifiEnable) {
        toast.show('请先启用 WiFi', 'warn');
        return;
      }
      const previous = this.data.photoMode;
      store.patch({ photoMode: value });
      ble.send(U.BLE_FILM_TRANS_CH_CTRL_MODE, value).catch(function () {
        store.patch({ photoMode: previous });
        toast.show('设置失败', 'error');
      });
    },

    _requireConnected: function () {
      if (!this.data.connected) {
        toast.show('请先连接设备', 'warn');
        return null;
      }
      return store.get();
    },

    onSleepToggle: function () {
      if (!this._requireConnected()) return;
      const next = this.data.sleepOnOff ? 0 : 1;
      store.patch({ sleepOnOff: next });
      ble.send(U.BLE_FILM_TRANS_CH_CTRL_SLEEPONOFF, next).catch(function () {
        store.patch({ sleepOnOff: next ? 0 : 1 });
        toast.show('设置失败', 'error');
      });
    },

    onAutoWakeToggle: function () {
      if (!this._requireConnected()) return;
      const next = this.data.autoWake ? 0 : 1;
      store.patch({ autoWake: next });
      ble.send(U.BLE_FILM_TRANS_CH_CTRL_SLEEPMODE, next).catch(function () {
        store.patch({ autoWake: next ? 0 : 1 });
        toast.show('设置失败', 'error');
      });
    },

    onWakeChange: function (e) {
      if (!this._requireConnected()) return;
      const previous = this.data.wakeMinutes;
      const minutes = Math.max(10, Math.min(2880, Math.round(e.detail.value)));
      store.patch({ wakeMinutes: minutes });
      ble.sendPacket(U.buildSleepTimePacket(minutes)).catch(function () {
        store.patch({ wakeMinutes: previous });
        toast.show('设置失败', 'error');
      });
    },

    _sendSetting: function (tag, value, wide) {
      const bytes = wide
        ? [tag, 2, (value >> 8) & 0xFF, value & 0xFF]
        : [tag, 1, value & 0xFF];
      return ble.send(U.BLE_FILM_TRANS_CH_CTRL_SETTINGS, new Uint8Array(bytes));
    },

    _sendRgbSetting: function (tag, rgb, effect) {
      let bytes = [tag, 3, (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF];
      /* 应用颜色时把当前灯效一起写入，避免设备回包的旧灯效把界面切回去 */
      if (effect !== undefined && effect !== null) {
        bytes = [U.BLE_SETTINGS_TAG_LED_EFFECT, 1, effect & 0xFF].concat(bytes);
      }
      return ble.send(U.BLE_FILM_TRANS_CH_CTRL_SETTINGS, new Uint8Array(bytes));
    },

    onRefreshSettings: function () {
      if (!this._requireConnected()) return;
      ble.send(U.BLE_FILM_TRANS_CH_CTRL_SETTINGS_GET).then(function () {
        toast.show('正在读取设置', 'ok');
      }).catch(function () {
        toast.show('读取失败', 'error');
      });
    },

    onSleepTimeoutChange: function (e) {
      if (!this._requireConnected()) return;
      const seconds = Number(e.detail.value);
      if (!seconds) return;
      const previous = this.data.sleepTimeoutValue;
      this.setData({ sleepTimeoutValue: String(seconds) });
      store.patch({ sleepTimeoutSec: seconds });
      this._sendSetting(U.BLE_SETTINGS_TAG_SLEEP_TIMEOUT, seconds, true).catch(function () {
        this.setData({ sleepTimeoutValue: previous });
        toast.show('设置失败', 'error');
      }.bind(this));
    },

    onLedModeChange: function (e) {
      if (!this._requireConnected()) return;
      const mode = Number(e.detail.value);
      const previous = this.data.ledModeValue;
      this.setData({ ledModeValue: String(mode) });
      store.patch({ ledMode: mode });
      ble.send(U.BLE_FILM_TRANS_CH_CTRL_LED_MODE, mode).catch(function () {
        this.setData({ ledModeValue: previous });
        toast.show('设置失败', 'error');
      }.bind(this));
    },

    onLedEffectChange: function (e) {
      if (!this._requireConnected()) return;
      const effect = Number(e.detail.value);
      const previous = this.data.ledEffectValue;
      this.setData({ ledEffectValue: String(effect) });
      store.patch({ ledEffect: effect });
      this._sendSetting(U.BLE_SETTINGS_TAG_LED_EFFECT, effect, false).catch(function () {
        this.setData({ ledEffectValue: previous });
        toast.show('设置失败', 'error');
      }.bind(this));
    },

    onLedWheelStart: function (e) {
      const touch = e.touches && e.touches[0];
      if (!touch) return;
      const id = e.currentTarget.id;
      const kind = e.currentTarget.dataset.kind;
      const mode = e.currentTarget.dataset.mode;

      this._wheelGesture = {
        id: id, kind: kind, mode: mode,
        lastX: touch.clientX, lastY: touch.clientY
      };
      this._wheelPending = null;
      this._wheelEnded = false;
      this._wheelRects = this._wheelRects || {};
      delete this._wheelRects[id];

      this.createSelectorQuery().select('#' + id).boundingClientRect(function (rect) {
        if (!rect) return;
        this._wheelRects[id] = rect;
        if (this._wheelGesture && this._wheelGesture.id === id) {
          this._applyLedWheel(kind, mode, rect,
            this._wheelGesture.lastX, this._wheelGesture.lastY);
        }
      }.bind(this)).exec();
    },

    onLedWheelTouch: function (e) {
      const touch = e.touches && e.touches[0];
      const gesture = this._wheelGesture;
      if (!touch || !gesture) return;
      gesture.lastX = touch.clientX;
      gesture.lastY = touch.clientY;
      const rect = this._wheelRects && this._wheelRects[gesture.id];
      if (rect) {
        this._applyLedWheel(gesture.kind, gesture.mode, rect,
          touch.clientX, touch.clientY);
      }
    },

    onLedWheelEnd: function () {
      this._wheelEnded = true;
      this._flushLedWheel();
    },

    _flushLedWheel: function () {
      if (!this._wheelEnded || !this._wheelPending) return;

      const pending = this._wheelPending;
      this._wheelPending = null;
      this._wheelEnded = false;
      this._wheelGesture = null;

      const isRainbow = pending.kind === 'rainbow';
      const tag = isRainbow ? U.BLE_SETTINGS_TAG_LED_RAINBOW_COLOR : U.BLE_SETTINGS_TAG_LED_BREATH_COLOR;
      const effect = Number(this.data.ledEffectValue);
      store.patch(isRainbow ? { ledRainbowColor: pending.rgb } : { ledBreathColor: pending.rgb });
      this._sendRgbSetting(tag, pending.rgb, isNaN(effect) ? undefined : effect).catch(function () {
        toast.show('设置失败', 'error');
      });
    },

    _applyLedWheel: function (kind, mode, rect, clientX, clientY) {
      const dx = clientX - (rect.left + rect.width / 2);
      const dy = clientY - (rect.top + rect.height / 2);
      const radius = rect.width / 2;
      const dist = Math.min(Math.sqrt(dx * dx + dy * dy), radius);
      const hue = (Math.atan2(dy, dx) * 180 / Math.PI + 90 + 360) % 360;
      const sat = mode === 'hue' ? 1 : Math.min(1, dist / radius);
      const rgb = hsvToRgb(hue, sat, 1);

      this._wheelPending = { kind: kind, rgb: rgb };
      this._setLedWheelColor(kind, rgb);
      this._flushLedWheel();
    },

    _setLedWheelColor: function (kind, rgb) {
      const hsv = rgbToHsv(rgb);
      let hue = hsv.h;
      let sat = hsv.s;
      let value = (Number(rgb) & 0xFFFFFF) >>> 0;

      if (kind === 'rainbow') {
        hue = hsv.s < 0.05 ? 180 : hsv.h;
        sat = 1;
        value = hsvToRgb(hue, 1, 1);
      }

      const pos = wheelPosFromHsv(hue, sat);
      const css = rgbToCss(value);

      if (kind === 'rainbow') {
        this.setData({
          ledRainbowColorValue: String(value),
          ledRainbowColorCss: css,
          ledRainbowWheelX: pos.x,
          ledRainbowWheelY: pos.y
        });
      } else {
        this.setData({
          ledBreathColorValue: String(value),
          ledBreathColorCss: css,
          ledBreathWheelX: pos.x,
          ledBreathWheelY: pos.y
        });
      }

      if (this._wheelPending) {
        this._wheelPending.rgb = value;
      }
    },

    onLedBrightnessChange: function (e) {
      if (!this._requireConnected()) return;
      const value = Math.max(1, Math.min(100, Math.round(e.detail.value)));
      const previous = this.data.ledBrightness;
      this.setData({ ledBrightness: value });
      store.patch({ ledBrightness: value });
      this._sendSetting(U.BLE_SETTINGS_TAG_LED_BRIGHTNESS, value, false).catch(function () {
        this.setData({ ledBrightness: previous });
        toast.show('设置失败', 'error');
      }.bind(this));
    },

    onLanguageChange: function (e) {
      if (!this._requireConnected()) return;
      const value = Number(e.detail.value);
      this.setData({ languageValue: String(value) });
      this._sendSetting(U.BLE_SETTINGS_TAG_LANGUAGE, value, false).catch(function () {
        toast.show('设置失败', 'error');
      });
    },

    onBootPageChange: function (e) {
      if (!this._requireConnected()) return;
      const value = Number(e.detail.value);
      this.setData({ bootPageValue: String(value) });
      this._sendSetting(U.BLE_SETTINGS_TAG_BOOT_PAGE, value, false).catch(function () {
        toast.show('设置失败', 'error');
      });
    },

    onStartAppChange: function (e) {
      if (!this._requireConnected()) return;
      const value = Number(e.detail.value);
      this.setData({ startAppValue: String(value) });
      this._sendSetting(U.BLE_SETTINGS_TAG_START_APP, value, false).catch(function () {
        toast.show('设置失败', 'error');
      });
    },

    onScreenshotToggle: function () {
      if (!this._requireConnected()) return;
      const next = this.data.screenshot ? 0 : 1;
      this.setData({ screenshot: next });
      this._sendSetting(U.BLE_SETTINGS_TAG_SCREENSHOT, next, false).catch(function () {
        this.setData({ screenshot: next ? 0 : 1 });
        toast.show('设置失败', 'error');
      }.bind(this));
    },

    onNfcToggle: function () {
      if (!this._requireConnected()) return;
      const next = this.data.nfc ? 0 : 1;
      this.setData({ nfc: next });
      this._sendSetting(U.BLE_SETTINGS_TAG_NFC, next, false).catch(function () {
        this.setData({ nfc: next ? 0 : 1 });
        toast.show('设置失败', 'error');
      }.bind(this));
    },

    onBtToggle: function () {
      if (!this._requireConnected()) return;
      const next = this.data.btEnable ? 0 : 1;
      if (!next) {
        wx.showModal({
          title: '关闭蓝牙',
          content: '关闭后会立即断开连接，且无法再从小程序重新开启。确定关闭？',
          confirmText: '关闭',
          confirmColor: '#B3261E',
          success: function (res) {
            if (!res.confirm) return;
            this.setData({ btEnable: 0 });
            this._sendSetting(U.BLE_SETTINGS_TAG_BT, 0, false).catch(function () {});
          }.bind(this)
        });
        return;
      }
      this.setData({ btEnable: 1 });
      this._sendSetting(U.BLE_SETTINGS_TAG_BT, 1, false).catch(function () {
        this.setData({ btEnable: 0 });
        toast.show('设置失败', 'error');
      }.bind(this));
    },

    onNameInput: function (e) {
      const value = e.detail.value || '';
      this.setData({ nameInput: value, nameBytes: utf8Length(value) });
    },

    onSaveDeviceName: function () {
      if (!this._requireConnected()) return;
      const value = String(this.data.nameInput || '').trim();
      const bytes = utf8Length(value);
      if (!value) {
        toast.show('请输入名称后缀', 'warn');
        return;
      }
      if (bytes > this.data.nameSuffixMax) {
        toast.show('后缀最多 ' + this.data.nameSuffixMax + ' 字节', 'warn');
        return;
      }
      this.setData({ nameSaving: true });
      ble.setDeviceName(value).then(function (name) {
        this.setData({
          nameInput: '',
          nameBytes: 0,
          nameSaving: false,
          deviceName: name || this.data.deviceName
        });
        toast.show('名称已保存，重启设备后生效', 'ok');
      }.bind(this)).catch(function (err) {
        this.setData({ nameSaving: false });
        toast.show((err && err.message) || '保存失败', 'error');
      }.bind(this));
    },

    onSdReset: function () {
      if (!this._requireConnected()) return;
      wx.showModal({
        title: '格式化 SD 卡',
        content: '将删除设备存储卡里的全部文件，确定继续？',
        confirmText: '格式化',
        confirmColor: '#B3261E',
        success: function (res) {
          if (!res.confirm) return;
          ble.send(U.BLE_FILM_TRANS_CH_CTRL_SDRESET).then(function () {
            toast.show('已发送格式化命令', 'ok');
          }).catch(function () {
            toast.show('操作失败', 'error');
          });
        }
      });
    },

    onReboot: function () {
      if (!this._requireConnected()) return;
      wx.showModal({
        title: '重启设备',
        content: '确定重启设备？',
        success: function (res) {
          if (!res.confirm) return;
          ble.send(U.BLE_FILM_TRANS_CH_CTRL_REBOOT).catch(function () {});
        }
      });
    },

    onFactoryReset: function () {
      if (!this._requireConnected()) return;
      wx.showModal({
        title: '恢复出厂设置',
        content: '将清除设备配置，确定继续？',
        confirmText: '恢复',
        confirmColor: '#B3261E',
        success: function (res) {
          if (!res.confirm) return;
          ble.send(U.BLE_FILM_TRANS_CH_CTRL_RESET).then(function () {
            toast.show('已发送恢复命令', 'ok');
          }).catch(function () {});
        }
      });
    },

    onChooseFirmware: function () {
      media.chooseFirmware().then(function (file) {
        this._firmware = file;
        this.setData({
          otaName: file.name || 'firmware.bin',
          otaSize: file.size || 0,
          otaProgress: 0,
          otaStatus: '待升级'
        });
      }.bind(this)).catch(function (err) {
        if (err && err.errMsg && err.errMsg.indexOf('cancel') !== -1) return;
        toast.show('选择文件失败', 'error');
      });
    },

    onOtaStart: function () {
      if (this.data.otaRunning) return;
      if (!this._firmware) {
        toast.show('请先选择固件', 'warn');
        return;
      }
      if (!this.data.connected) {
        toast.show('请先连接设备', 'warn');
        return;
      }
      this.setData({ otaRunning: true, otaProgress: 0, otaStatus: '读取固件' });
      media.readFile(this._firmware.path).then(function (buffer) {
        const bytes = new Uint8Array(buffer);
        this.setData({ otaStatus: '正在升级' });
        return ble.uploadOta(bytes, function (progress) {
          this.setData({ otaProgress: progress, otaStatus: '传输中 ' + progress + '%' });
        }.bind(this));
      }.bind(this)).then(function () {
        this.setData({ otaRunning: false, otaProgress: 100, otaStatus: '升级完成，设备将重启' });
        toast.show('升级完成', 'ok');
      }.bind(this)).catch(function (err) {
        this.setData({
          otaRunning: false,
          otaStatus: (err && err.message) || '升级失败'
        });
        toast.show((err && err.message) || '升级失败', 'error');
      }.bind(this));
    },

    onOtaCancel: function () {
      ble.cancelTransfer();
      this.setData({ otaStatus: '正在取消' });
    },

    toggleDebug: function () {
      const open = !this.data.debugOpen;
      this.setData({ debugOpen: open, logs: open ? debugLog.get().slice(-80) : [] });
    },

    clearDebug: function () {
      debugLog.clear();
      this.setData({ logs: [] });
    },

    copyDebug: function () {
      const text = debugLog.get().map(function (item) {
        return item.text;
      }).join('\n');
      if (!text) {
        toast.show('暂无日志', 'warn');
        return;
      }
      wx.setClipboardData({
        data: text,
        success: function () {
          toast.show('日志已复制', 'ok');
        }
      });
    },

    onAlgoChange: function (e) {
      const value = e.detail.value;
      if (!createDefaults.setType(value)) return;
      this.setData({ algoValue: value });
    }
  }
});
