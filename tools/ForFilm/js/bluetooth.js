// 蓝牙功能实现
let device = null;
let server = null;
let service = null;
let characteristic = null;
let deviceBatteryLevel = 0; // 设备电量，0-100
let bluetoothListenerCharacteristic = null;
let lastArkFilmUpload = null;
let arkUploadControlsBound = false;
let legacyFilmTransferActive = false;
let boundGattDevice = null;
let connectionEpoch = 0;
let connectionTimers = [];
const selectedFilmFiles = new Set();
let filmListCapture = null;
let filmDisplayWaiter = null;
let filmDeleting = false;

function clearConnectionTimers() {
    connectionEpoch++;
    connectionTimers.forEach(clearTimeout);
    connectionTimers = [];
    finishFilmDisplayWaiter(new Error('设备连接已变化'));
    filmListCapture = null;
    filmDeleting = false;
    selectedFilmFiles.clear();
    window.fileListBuffer = [];
    window.currentDisplayFileId = undefined;
    updateFileListDisplay([]);
}

function scheduleConnectionTask(ms, callback) {
    const epoch = connectionEpoch;
    const connectedCharacteristic = characteristic;
    const timer = setTimeout(() => {
        if (epoch === connectionEpoch && characteristic === connectedCharacteristic &&
            (!isAppDevice() || (window.ArkDevice && window.ArkDevice.connected()))) callback();
    }, ms);
    connectionTimers.push(timer);
}

async function loadArkNameWhenIdle(epoch, connectedCharacteristic) {
    while (epoch === connectionEpoch && characteristic === connectedCharacteristic &&
           device && device.gatt && device.gatt.connected &&
           window.ArkDevice && window.ArkDevice.busy()) await delay(100);
    if (epoch === connectionEpoch && characteristic === connectedCharacteristic &&
        device && device.gatt && device.gatt.connected) await loadArkDeviceName();
}

function arkBulkWriteSupported() {
    return !!(characteristic && characteristic.properties &&
        characteristic.properties.writeWithoutResponse &&
        typeof characteristic.writeValueWithoutResponse === 'function');
}

function bindArkDevice() {
    if (!window.ArkDevice) return;
    window.ArkDevice.bind({
        connected: () => isAppDevice() && !!device && !!device.gatt && device.gatt.connected && !!characteristic,
        canRun: () => !legacyFilmTransferActive,
        write: bytes => characteristic.writeValue(bytes),
        /* 批量数据（文件 0x02 / OTA 0x11）优先无响应写，失败退回带响应写；
           控制命令仍走 write（带响应），顺序由 ArkDevice 的写队列保证 */
        writeBulk: bytes => arkBulkWriteSupported()
            ? characteristic.writeValueWithoutResponse(bytes).catch(() => characteristic.writeValue(bytes))
            : characteristic.writeValue(bytes),
        canWriteBulk: arkBulkWriteSupported,
        bulkChunk: BLE_CHUNK_SIZE,
        disconnect: () => { if (device && device.gatt && device.gatt.connected) device.gatt.disconnect(); },
        reconnect: reconnectAuthorizedArk
    });
}

function syncPhotoModeAvailability() {
    const modeButton = document.querySelector('#config-page .modes [data-mode="manual"]');
    const modes = modeButton && modeButton.parentElement;
    if (!modes) return;
    const ark = isAppDevice();
    modes.style.display = ark ? 'none' : '';
    if (modes.previousElementSibling) modes.previousElementSibling.style.display = ark ? 'none' : '';
    let hint = document.getElementById('ark-photo-mode-hint');
    if (!hint && modes.parentElement) {
        hint = document.createElement('p');
        hint.id = 'ark-photo-mode-hint';
        hint.className = 'field-hint';
        hint.textContent = '图片轮播请在设备的图片应用设置中调整。';
        modes.insertAdjacentElement('afterend', hint);
    }
    if (hint) hint.style.display = ark ? '' : 'none';
}

async function reconnectAuthorizedArk() {
    if ((!device || !device.gatt) && navigator.bluetooth && navigator.bluetooth.getDevices) {
        const authorized = await navigator.bluetooth.getDevices();
        device = authorized.find(item => isAppDeviceName(item.name)) || null;
    }
    if (!device || !device.gatt || !isAppDeviceName(device.name))
        throw new Error('没有已授权的 Ark / Ink 设备，请先扫描并选择设备');
    if (!device.gatt.connected) await device.gatt.connect();
    server = device.gatt;
    service = await server.getPrimaryService(BLE_SERVICE_UUID);
    characteristic = await service.getCharacteristic(BLE_CHARACTERISTIC_UUID);
    await onDeviceConnected(device.name || '');
}

function debugLog(message, type = 'info') {
    console.log(message);
    const debugEl = document.getElementById('debug-log');
    if (debugEl) {
        const entry = document.createElement('div');
        entry.className = 'log-entry ' + type;
        entry.textContent = new Date().toLocaleTimeString() + ' ' + message;
        debugEl.appendChild(entry);
        debugEl.scrollTop = debugEl.scrollHeight;
    }
}

function toggleDebugLog() {
    const debugEl = document.getElementById('debug-log');
    if (debugEl) {
        debugEl.classList.toggle('show');
    }
}

// ---------- 设备终端（蓝牙实时日志，仅 app 框架设备 Ark / Ink） ----------
let deviceLogEnabled = false;
let deviceLogPendingText = '';
const DEVICE_LOG_MAX_ENTRIES = 800;

function syncDeviceLogAvailability() {
    const section = document.getElementById('device-log-section');
    if (!section) return;
    /* 终端默认显示：串口不依赖蓝牙；蓝牙日志按钮由已连接机型控制 */
    section.style.display = '';
    const connected = !!device && !!characteristic && !!device.gatt && !!device.gatt.connected;
    const supported = (typeof supportsExtendedBle === 'function' && supportsExtendedBle()) && connected;
    const btn = document.getElementById('device-log-toggle');
    if (btn) btn.disabled = !supported;
    if (!supported) applyDeviceLogState(false);
}

function applyDeviceLogState(on) {
    deviceLogEnabled = !!on;
    const btn = document.getElementById('device-log-toggle');
    if (btn) btn.textContent = deviceLogEnabled ? '关闭日志' : '打开日志';
}

async function toggleDeviceLog() {
    if (typeof supportsExtendedBle !== 'function' || !supportsExtendedBle()) {
        showMessage('该设备不支持实时日志', 'error');
        return;
    }
    if (!device || !characteristic) {
        showMessage('请先连接设备', 'error');
        return;
    }
    const target = !deviceLogEnabled;
    const btn = document.getElementById('device-log-toggle');
    if (btn) btn.disabled = true;
    try {
        await sendBleCmd(BLE_FILM_TRANS_CH_LOG_STREAM_CTRL, target ? 1 : 0);
        applyDeviceLogState(target);
        if (target) {
            appendDeviceLog('[终端已打开，等待设备日志...]');
        } else {
            deviceLogPendingText = '';
            appendDeviceLog('[终端已关闭]');
        }
    } catch (error) {
        showMessage('日志开关失败: ' + error.message, 'error');
    } finally {
        if (btn) btn.disabled = false;
    }
}

function clearDeviceLog() {
    deviceLogPendingText = '';
    const view = document.getElementById('device-log-view');
    if (view) view.innerHTML = '';
}

// 汇总当前终端里已上屏的日志（含还没等到换行的半行）
function collectDeviceLogText() {
    const view = document.getElementById('device-log-view');
    const lines = [];
    if (view) {
        for (const entry of view.children) lines.push(entry.textContent);
    }
    if (deviceLogPendingText) lines.push(deviceLogPendingText);
    return lines.join('\n');
}

async function copyDeviceLog() {
    const text = collectDeviceLogText();
    if (!text) {
        showMessage('当前没有日志可复制', 'error');
        return;
    }
    try {
        if (navigator.clipboard && navigator.clipboard.writeText) {
            await navigator.clipboard.writeText(text);
        } else {
            const area = document.createElement('textarea');
            area.value = text;
            area.style.position = 'fixed';
            area.style.opacity = '0';
            document.body.appendChild(area);
            area.select();
            const ok = document.execCommand('copy');
            document.body.removeChild(area);
            if (!ok) throw new Error('浏览器拒绝复制');
        }
        showMessage('日志已复制');
    } catch (error) {
        showMessage('复制失败: ' + error.message, 'error');
    }
}

function exportDeviceLog() {
    const text = collectDeviceLogText();
    if (!text) {
        showMessage('当前没有日志可导出', 'error');
        return;
    }
    const now = new Date();
    const pad = n => String(n).padStart(2, '0');
    const stamp = `${now.getFullYear()}${pad(now.getMonth() + 1)}${pad(now.getDate())}-${pad(now.getHours())}${pad(now.getMinutes())}${pad(now.getSeconds())}`;
    const blob = new Blob([text + '\n'], { type: 'text/plain;charset=utf-8' });
    const url = URL.createObjectURL(blob);
    const link = document.createElement('a');
    link.href = url;
    link.download = `framefilm-device-log-${stamp}.txt`;
    document.body.appendChild(link);
    link.click();
    document.body.removeChild(link);
    setTimeout(() => URL.revokeObjectURL(url), 1000);
    showMessage('日志已导出');
}

function appendDeviceLog(text) {
    const view = document.getElementById('device-log-view');
    if (!view || !text) return;
    const stick = view.scrollTop + view.clientHeight >= view.scrollHeight - 24;
    const lines = String(text).split(/\r?\n/);
    if (lines.length && lines[lines.length - 1] === '') lines.pop();
    for (const line of lines) {
        if (!line) continue;
        const entry = document.createElement('div');
        entry.className = 'log-entry';
        entry.textContent = line;
        view.appendChild(entry);
    }
    while (view.childElementCount > DEVICE_LOG_MAX_ENTRIES) {
        view.removeChild(view.firstElementChild);
    }
    if (stick) view.scrollTop = view.scrollHeight;
}

// 日志流可能把一行拆成多帧：先攒到换行再上屏
function handleDeviceLogFrame(data, cmdLen) {
    if (data.length !== cmdLen + 4) return;
    if (calculateChecksum(data, data.length - 1) !== data[data.length - 1]) return;
    let text;
    try {
        text = new TextDecoder('utf-8').decode(data.slice(3, 3 + cmdLen));
    } catch (e) {
        text = String.fromCharCode.apply(null, data.slice(3, 3 + cmdLen));
    }
    deviceLogPendingText += text;
    const parts = deviceLogPendingText.split('\n');
    deviceLogPendingText = parts.pop();
    if (deviceLogPendingText.length > 8192) {
        appendDeviceLog(deviceLogPendingText);
        deviceLogPendingText = '';
    }
    if (parts.length) appendDeviceLog(parts.join('\n'));
}

const BLE_SERVICE_UUID = '00002000-0000-1000-8000-00805f9b34fb';
const BLE_CHARACTERISTIC_UUID = '00002001-0000-1000-8000-00805f9b34fb';

const BLE_CMD_HEAD = 0x55;

const BLE_FILM_TRANS_CH_FILE_START = 0x03;
const BLE_FILM_TRANS_CH_FILE_NAME = 0x00;
const BLE_FILM_TRANS_CH_FILE_LEN = 0x01;
const BLE_FILM_TRANS_CH_FILE_DATA = 0x02;
const BLE_FILM_TRANS_CH_FILE_STOP = 0x04;
const BLE_FILM_TRANS_CH_FILE_DELETE = 0x05;
const BLE_FILM_TRANS_CH_FILE_LIST = 0x06;
const BLE_FILM_TRANS_CH_FILE_DISPLAY = 0x07;
const BLE_FILM_TRANS_CH_FILE_DISPLAY_GET = 0x08;

/* zlib 压缩 film 传输（经典固件 PoC）：
   能力位 0x59 caps flags bit17；FILE_LEN 第 5 字节 0x5A 标记压缩流。 */
const BLE_FILM_COMPRESSED_FLAG = 0x5A;
const BLE_CAPS_FLAG_ZLIB_FILM = 0x00020000;  // bit17，大端 flags
let gZlibFilmCapsChecked = false;
let gZlibFilmSupported = false;

const BLE_FILM_TRANS_CH_OTA_LEN = 0x10;
const BLE_FILM_TRANS_CH_OTA_DATA = 0x11;
const BLE_FILM_TRANS_CH_OTA_START = 0x12;
const BLE_FILM_TRANS_CH_OTA_STOP = 0x13;

const BLE_FILM_TRANS_CH_CTRL_MODE = 0x20;
const BLE_FILM_TRANS_CH_CTRL_MODE_GET = 0x21;
const BLE_FILM_TRANS_CH_CTRL_RESET = 0x22;
const BLE_FILM_TRANS_CH_CTRL_PWRREAD = 0x23;
const BLE_FILM_TRANS_CH_CTRL_REBOOT = 0x24;
const BLE_FILM_TRANS_CH_CTRL_SLEEPONOFF = 0x25;
const BLE_FILM_TRANS_CH_CTRL_SLEEPONOFF_GET = 0x26;
const BLE_FILM_TRANS_CH_CTRL_SLEEPMODE = 0x27;
const BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_GET = 0x28;
const BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_TIME = 0x29;
const BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_TIME_GET = 0x2A;
const BLE_FILM_TRANS_CH_CTRL_SDRESET = 0x2B;

const BLE_FILM_TRANS_CH_CTRL_WIFI_ENABLE = 0x30;
const BLE_FILM_TRANS_CH_CTRL_WIFI_ENABLE_GET = 0x31;
const BLE_FILM_TRANS_CH_CTRL_WIFI_SSID = 0x32;
const BLE_FILM_TRANS_CH_CTRL_WIFI_SSID_GET = 0x33;
const BLE_FILM_TRANS_CH_CTRL_WIFI_PASSWORD = 0x34;
const BLE_FILM_TRANS_CH_CTRL_WIFI_PASSWORD_GET = 0x35;
const BLE_FILM_TRANS_CH_CTRL_FILM_API_URL = 0x36;
const BLE_FILM_TRANS_CH_CTRL_FILM_API_URL_GET = 0x37;
const BLE_FILM_TRANS_CH_CTRL_WIFI_CONNECT = 0x38;
const BLE_FILM_TRANS_CH_CTRL_WIFI_DISCONNECT = 0x39;
const BLE_FILM_TRANS_CH_CTRL_WIFI_CONNECT_GET = 0x3A;
const BLE_FILM_TRANS_CH_CTRL_WIFI_CLEAR = 0x3B;
const BLE_FILM_TRANS_CH_CTRL_FILM_DOWNLOAD = 0x3C;
const BLE_FILM_TRANS_CH_CTRL_FILM_DOWNLOAD_STATE = 0x3D;
const BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_URL = 0x3E;
const BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_URL_GET = 0x3F;
const BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_INTERVAL = 0x40;
const BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_INTERVAL_GET = 0x41;
const BLE_FILM_TRANS_CH_CTRL_SCREEN_RESOLUTION_GET = 0x42;
const BLE_FILM_TRANS_CH_CTRL_KEYBOARD_KEY_SET = 0x43;
const BLE_FILM_TRANS_CH_CTRL_KEYBOARD_KEY_GET = 0x44;
const BLE_FILM_TRANS_CH_CTRL_TIME_SYNC = 0x4D;
const BLE_FILM_TRANS_CH_CTRL_KEY_INJECT = 0x4E;
const BLE_FILM_TRANS_CH_GAMEPAD_INPUT = 0x75;   // 手柄输入：2B 大端按键位图，设备不回包
const BLE_FILM_TRANS_CH_DEVICE_NAME_GET = 0x54;
const BLE_FILM_TRANS_CH_DEVICE_NAME_SET = 0x55;
const BLE_FILM_TRANS_CH_BUILD_INFO_GET = 0x56;
const BLE_FILM_TRANS_CH_CAPABILITIES_GET = 0x59;
const BLE_FILM_TRANS_CH_HARDWARE_INFO_GET = 0x5D;
const BLE_FILM_TRANS_CH_CTRL_LED_MODE = 0x2C;
const BLE_FILM_TRANS_CH_CTRL_LED_MODE_GET = 0x2D;
const BLE_FILM_TRANS_CH_CTRL_WIFI_SCAN_START = 0x2E;
const BLE_FILM_TRANS_CH_CTRL_WIFI_SCAN_RESULT = 0x2F;
// 系统设置 TLV（经典固件与 Ark 共用）：0x62 写（回快照），0x6F 读快照
const BLE_FILM_TRANS_CH_CTRL_SETTINGS = 0x62;
const BLE_FILM_TRANS_CH_CTRL_SETTINGS_GET = 0x6F;
const BLE_SETTINGS_TAG_SLEEP_TIMEOUT = 0x01;   // u16 秒
const BLE_SETTINGS_TAG_LED_BRIGHTNESS = 0x02;  // u8 1~100
const BLE_SETTINGS_TAG_LED_MODE = 0x03;        // u8 0~2
const BLE_SETTINGS_TAG_LANGUAGE = 0x04;        // u8
const BLE_SETTINGS_TAG_BOOT_PAGE = 0x05;       // u8
const BLE_SETTINGS_TAG_START_APP = 0x06;       // u8
const BLE_SETTINGS_TAG_SCREENSHOT = 0x07;      // u8
const BLE_SETTINGS_TAG_NFC = 0x08;             // u8
const BLE_SETTINGS_TAG_BT = 0x09;              // u8
const BLE_SETTINGS_TAG_WIFI = 0x0A;            // u8
const BLE_SETTINGS_TAG_SLEEP_MODE = 0x0B;      // u8
const BLE_SETTINGS_TAG_AUTO_WAKE = 0x0C;       // u8
const BLE_SETTINGS_TAG_WAKE_INTERVAL = 0x0D;   // u16 分钟
const BLE_SETTINGS_TAG_LED_EFFECT = 0x0E;      // u8 0=呼吸 1=渐变
const BLE_SETTINGS_TAG_LED_BREATH_COLOR = 0x0F; // u8[3] RGB
const BLE_SETTINGS_TAG_LED_RAINBOW_COLOR = 0x10; // u8[3] RGB
const BLE_SETTINGS_TAG_ROTATE_180 = 0x11; // u8 0/1（Still 屏幕旋转180°）

// LED 色盘候选色：与固件 LED_COLOR_* 对齐，按色相顺序排列


// 蓝牙实时日志（经典固件与 Ark）：0x5E 开关/查询（1B：0=关 1=开；空=查询，设备回 1B 状态），
// 0x5F 设备→连接端的日志流（DATA 为原始日志文本，按 192B 分块可能半行）
const BLE_FILM_TRANS_CH_LOG_STREAM_CTRL = 0x5E;
const BLE_FILM_TRANS_CH_LOG_STREAM_DATA = 0x5F;
let arkNamePending = null;
let classicPending = null;

// App 控制通道（通行证版 FRAMEFILMARK / Ink FRAMEFILMINK 实现）：
// 0x4B 切换 app（1 字节 app_id，设备不回包）；0x4C 查询当前 app
const BLE_FILM_TRANS_CH_CTRL_APP_SWITCH = 0x4B;
const BLE_FILM_TRANS_CH_CTRL_APP_CURRENT_GET = 0x4C;

// App 参数通道（TLV 列表，多字节大端；SET 静默不回包）
const BLE_FILM_TRANS_CH_APP_IMAGE_PARAM = 0x45;
const BLE_FILM_TRANS_CH_APP_IMAGE_PARAM_GET = 0x46;
const BLE_FILM_TRANS_CH_APP_TEMPLATE_PARAM = 0x47;
const BLE_FILM_TRANS_CH_APP_TEMPLATE_PARAM_GET = 0x48;
const BLE_FILM_TRANS_CH_APP_ANIM_PARAM = 0x49;
const BLE_FILM_TRANS_CH_APP_ANIM_PARAM_GET = 0x4A;

// app_id（见 docs/blecmd/blecmd_protocol.md §3.6）
const BLE_APP_ID_IMAGE = 0x00;
const BLE_APP_ID_TEMPLATE = 0x01;
const BLE_APP_ID_CLOCK = 0x02;
const BLE_APP_ID_ANIMATION = 0x03;
const BLE_APP_ID_SETTINGS = 0x04;
const BLE_APP_ID_MENU = 0x05;
const BLE_APP_ID_PASS = 0x06;

// 动画 app 参数 TAG（与固件 app_animation.h 一一对应）
const BLE_ANIM_TAG_PLAY_MODE = 0x01;  // 1B：0=单文件循环 1=列表轮播
const BLE_ANIM_TAG_FRAME_MS = 0x02;   // 2B：100~2000 毫秒
const BLE_ANIM_TAG_LOOP_SEC = 0x03;   // 2B：0~600 秒

// 遥控键值（与固件 service_ble.h 的 BLE_KEY_* 对应）
const BLE_KEY_SHORT = 0x00;   // 确认键单击
const BLE_KEY_LONG = 0x01;    // 确认键长按（= 手动休眠）
const BLE_KEY_UP = 0x02;      // 上
const BLE_KEY_DOWN = 0x03;    // 下
const BLE_KEY_DOUBLE = 0x04;  // 确认键双击（n16r8 起不再代表退回主菜单）
const BLE_KEY_BACK = 0x05;    // 显式返回（n16r8 的 BACK 键）

const BLE_CMD_LEN_MIN = 4;

const BLE_FILM_TRANS_STATE_IDLE = 0;
const BLE_FILM_TRANS_STATE_STARTED = 1;
const BLE_FILM_TRANS_STATE_RECV_NAME = 2;
const BLE_FILM_TRANS_STATE_RECV_LEN = 3;
const BLE_FILM_TRANS_STATE_RECV_DATA = 4;
const BLE_FILM_TRANS_STATE_STOPPED = 5;

const BLE_OTA_TRANS_STATE_IDLE = 0;
const BLE_OTA_TRANS_STATE_STARTED = 1;
const BLE_OTA_TRANS_STATE_RECV_LEN = 2;
const BLE_OTA_TRANS_STATE_RECV_DATA = 3;
const BLE_OTA_TRANS_STATE_STOPPED = 4;

/* 数据包大小按平台适配：Apple(MTU 185) 用 178 避免 Long Write；
   Windows 一般可协商到 247+，用 240 提高单包吞吐。协议 LEN 是 1 字节，上限 251。 */
const BLE_IS_APPLE = /Mac|iPhone|iPad|iPod/.test(
    (typeof navigator !== 'undefined' && (navigator.platform || navigator.userAgent)) || '');
const BLE_CHUNK_SIZE = BLE_IS_APPLE ? 178 : 240;
const BLE_CTRL_DELAY = 50;
/* 带响应写本身已被 GATT 响应限速，不再额外等待（原 2ms × 上千包） */
const BLE_DATA_DELAY = 0;
/* 无响应写每 N 包做一次 0x42 屏障，等待设备把前面的包处理完 */
const BLE_WRITE_NR_BURST = 16;
let bleBarrierPending = null;

let filmTransState = BLE_FILM_TRANS_STATE_IDLE;
let filmTransFileName = '';
let filmTransFileSize = 0;
let filmTransSentBytes = 0;

let otaTransState = BLE_OTA_TRANS_STATE_IDLE;
let otaTransFileSize = 0;
let otaTransSentBytes = 0;

let bleCmdQueue = [];

async function queueBleCmd(fn) {
    bleCmdQueue.push(fn);
    if (bleCmdQueue.length === 1) {
        processQueue();
    }
}

async function processQueue() {
    while (bleCmdQueue.length > 0) {
        while (isAppDevice() && window.ArkDevice && window.ArkDevice.busy()) {
            await delay(50);
        }
        const fn = bleCmdQueue[0];
        try {
            await fn();
        } catch (err) {
            console.error('BLE命令错误:', err);
        }
        bleCmdQueue.shift();
    }
}

// 连接成功后的统一初始化流程（蓝牙 / USB 共用）
// 依赖调用方已把 device/server/characteristic 准备好
async function onDeviceConnected(deviceName) {
    clearConnectionTimers();
    if(window.Ark512) window.Ark512.resetCapabilities();
    window.NfcWallet?.setCapabilities(null);
    window.WoInk?.setCapabilities(null);
    gZlibFilmCapsChecked = false;
    gZlibFilmSupported = false;
    remoteWalletCapable = false;
    const initEpoch = connectionEpoch;
    // 根据设备名称检测设备类型（USB 无名称时，随后会由屏幕参数查询纠正）
    var upperName = (deviceName || '').toUpperCase();
    if (upperName.indexOf('FRAMEFILMC3') === 0) {
        setDeviceType('FRAMEFILMC3');
    } else if (upperName.indexOf('FRAMEFILMBLUINK') === 0) {
        // blu-ink：独立固件，720×480 六色；与 Pro 同屏但引脚/存储不同，必须按名字区分
        setDeviceType('FRAMEFILMBLUINK');
    } else if (upperName.indexOf('FRAMEFILMINK') === 0) {
        // Ink（FRAMEFILMINK）：与通行证版共用 app 框架，屏固定 720×480；靠名字与 Ark 区分
        setDeviceType('FRAMEFILMINK');
    } else if (upperName.indexOf('FRAMEFILMARK') === 0) {
        // 通行证版（FRAMEFILMARK）：单机型，屏固定 720×480；与 PRO 同屏但功能集不同
        setDeviceType('FRAMEFILMARK');
    } else if (upperName.indexOf('FRAMEFILMSTILL') === 0) {
        // Still 相框：与 Max 同屏 1200×1600，额外支持屏幕旋转 180°
        setDeviceType('FRAMEFILMSTILL');
    } else if (upperName.indexOf('MAX') !== -1) {
        setDeviceType('FRAMEFILMMAX');
    } else if (upperName.indexOf('PRO') !== -1) {
        setDeviceType('FRAMEFILMPRO');
    } else if (upperName.indexOf('DOCK') !== -1) {
        setDeviceType('FRAMEFILMDOCK');
    } else {
        setDeviceType('FRAMEFILM');
    }
    var devCfg = getDeviceConfig();

    const status = document.getElementById('connection-status');
    const deviceList = document.getElementById('device-list');

    if (status) {
        status.textContent = '已连接 - ' + devCfg.displayName;
        status.className = 'status connected';
    }

    if (deviceList) {
        deviceList.innerHTML = '<div class="device-item connected-device"><div class="device-info"><strong></strong><p class="device-id"></p></div><button class="disconnect-btn" onclick="disconnectDevice()">断开</button></div>';
        deviceList.querySelector('strong').textContent = deviceName || '已连接设备';
        deviceList.querySelector('.device-id').textContent = devCfg.displayName + ' | ' + devCfg.screenWidth + 'x' + devCfg.screenHeight;
    }

    if (device && device.addEventListener && boundGattDevice !== device) {
        if (boundGattDevice) boundGattDevice.removeEventListener('gattserverdisconnected', onDisconnected);
        boundGattDevice = device;
        device.addEventListener('gattserverdisconnected', onDisconnected);
    }
    console.log('设备已连接:', deviceName);

    await setupBluetoothListener();
    if (initEpoch !== connectionEpoch || (device && device.gatt && !device.gatt.connected))
        throw new Error('设备连接期间已断开');
    bindArkDevice();
    bindArkUploadControls();
    syncPhotoModeAvailability();
    if (typeof syncClassicControlsAvailability === 'function') syncClassicControlsAvailability();
    syncSettingsAvailability();
    window.fileListBuffer = [];
    bleCmdQueue = [];

    scheduleConnectionTask(1000, () => {
        debugLog('开始发送初始化命令...');
        sendBleScreenResolutionGet();
        if (isAppDevice()) {
            sendBleCmd(0x59).catch(error => console.info('设备能力未确认', error.message));
        }
        sendBlePwrRead();
    });

    if (typeof supportsClassicInfo === 'function' && supportsClassicInfo()) {
        scheduleConnectionTask(1300, async () => {
            syncClassicControlsAvailability();
            await loadClassicDeviceInfo();
            if (typeof isClassicFilmDevice === 'function' && isClassicFilmDevice()) {
                await loadClassicLedMode();
            }
        });
    }

    scheduleConnectionTask(2000, () => {
        sendBleFileList().catch(error => console.info('文件列表未读取', error.message));
    });

    scheduleConnectionTask(3500, () => {
        sendBleModeGet();
    });

    scheduleConnectionTask(4000, () => {
        sendBleSleepOnOffGet();
    });

    scheduleConnectionTask(4500, () => {
        sendBleSleepModeGet();
    });

    scheduleConnectionTask(5000, () => {
        sendBleSleepTimeGet();
    });

    scheduleConnectionTask(4200, () => {
        if (document.getElementById('config-page')?.classList.contains('active')) {
            loadDeviceSettings();
        }
    });

    scheduleConnectionTask(5500, () => {
        queryWifiConfig();
    });

    scheduleConnectionTask(5800, () => {
        // 键值查询仅支持机型（底座）需要
        if (getDeviceConfig().hasKeyboard) {
            sendBleKeyboardKeyGet().catch(err => debugLog('查询键值失败: ' + err.message, 'error'));
        }
    });

    if (typeof supportsExtendedBle === 'function' && supportsExtendedBle() && device && device.gatt) {
        const epoch = connectionEpoch;
        const connectedCharacteristic = characteristic;
        scheduleConnectionTask(1200, () => { loadArkNameWhenIdle(epoch, connectedCharacteristic); });
    }

    // 显示网络配置面板（默认折叠，wifi使能后自动展开）
    var netSection = document.getElementById('network-section');
    if (netSection) netSection.style.display = 'block';
    collapseNetworkSection();
}

// 设备回传真实屏幕参数（0x42）后，同步「附近设备」里已连接条目的机型与分辨率。
// 连接瞬间只知道机型名，只能先按机型默认分辨率显示（Pro 默认 792x528），
// 真实面板参数要等设备回包，例如 0x02 面板是 720x480。
function syncConnectedDeviceInfo() {
    const item = document.querySelector('#device-list .connected-device');
    if (!item) return; // 已断开则不处理
    const devCfg = getDeviceConfig();
    const idLine = item.querySelector('.device-id');
    if (idLine) {
        idLine.textContent = devCfg.displayName + ' | ' + devCfg.screenWidth + 'x' + devCfg.screenHeight;
    }
}

function initBluetooth() {
    const scanButton = document.getElementById('scan-button');
    if (!scanButton) return;

    scanButton.addEventListener('click', async function() {
        const deviceList = document.getElementById('device-list');
        const status = document.getElementById('connection-status');

        try {
            if (!navigator.bluetooth) {
                status.textContent = '浏览器不支持蓝牙';
                return;
            }

            status.textContent = '正在扫描...';
            deviceList.innerHTML = '<div class="scanning-indicator"><span class="pulse"></span>扫描中...</div>';

            device = await navigator.bluetooth.requestDevice({
                filters: [{ namePrefix: 'FRAMEFILM' }],
                optionalServices: [BLE_SERVICE_UUID]
            });

            if (device.gatt.connected) {
                device.gatt.disconnect();
            }

            server = await device.gatt.connect();
            service = await server.getPrimaryService(BLE_SERVICE_UUID);
            characteristic = await service.getCharacteristic(BLE_CHARACTERISTIC_UUID);

            await onDeviceConnected(device.name || '');

        } catch (error) {
            console.error('连接错误:', error);
            status.textContent = '连接失败: ' + error.message;
            status.className = 'status';
            deviceList.innerHTML = '<div class="no-devices">连接已取消或失败</div>';
        }
    });
}

function onDisconnected(event) {
    if(window.Ark512) window.Ark512.resetCapabilities();
    window.NfcWallet?.setCapabilities(null);
    window.WoInk?.setCapabilities(null);
    gZlibFilmCapsChecked = false;
    gZlibFilmSupported = false;
    remoteWalletCapable = false;
    clearConnectionTimers();
    stopDownloadPoll();
    stopWifiStatusPoll();
    finishArkNameRequest(new Error('设备已断开'));
    finishClassicRequest(new Error('设备已断开'));
    if (bleBarrierPending) {
        const pending = bleBarrierPending;
        bleBarrierPending = null;
        clearTimeout(pending.timer);
        pending.reject(new Error('设备已断开'));
    }
    if (window.ArkDevice) window.ArkDevice.disconnected();
    filmTransState = BLE_FILM_TRANS_STATE_IDLE;
    legacyFilmTransferActive = false;
    deviceLogPendingText = '';
    setDeviceType('FRAMEFILM');
    syncPhotoModeAvailability();
    var status = document.getElementById('connection-status');
    if (status) {
        status.textContent = '设备已断开';
        status.className = 'status';
    }
    var deviceList = document.getElementById('device-list');
    if (deviceList) {
        deviceList.innerHTML = '<div class="no-devices">设备已断开连接</div>';
    }
    var netSection = document.getElementById('network-section');
    if (netSection) netSection.style.display = 'none';
    const nameCurrent = document.getElementById('ark-device-name-current');
    if (nameCurrent) nameCurrent.textContent = '未连接';
    const nameStatus = document.getElementById('ark-device-name-status');
    if (nameStatus) nameStatus.textContent = '设备已断开';
}

async function disconnectDevice() {
    filmTransState = BLE_FILM_TRANS_STATE_IDLE;
    if (device && device.gatt && device.gatt.connected) {
        device.gatt.disconnect();
        const status = document.getElementById('connection-status');
        if (status) {
            status.textContent = '未连接';
            status.className = 'status';
        }
        const deviceList = document.getElementById('device-list');
        if (deviceList) {
            deviceList.innerHTML = '<div class="no-devices">已断开连接</div>';
        }
        var netSection = document.getElementById('network-section');
        if (netSection) netSection.style.display = 'none';
    }
}

async function sendDataViaBluetooth(data) {
    if (!device || !server || !characteristic) {
        throw new Error('请先连接设备');
    }
    if (!characteristic.properties.write) {
        throw new Error('特征值不支持写入操作');
    }
    const chunkSize = 512;
    for (let i = 0; i < data.length; i += chunkSize) {
        await characteristic.writeValue(data.slice(i, i + chunkSize));
    }
    return true;
}

function uploadToDevice() {
    if (!device || !server || !characteristic) {
        showMessage('请先连接设备', 'error');
        return;
    }

    if (!originalImage && !(typeof ark512Imported !== "undefined" && ark512Imported)) {
        showMessage('请先上传图片', 'error');
        return;
    }

    // 统一走 Film 页的打包逻辑（55 色走 8bpp ColorFast，其余走 v1 4bpp）
    var fileData;
    try {
        fileData = buildCurrentFilmFile();
    } catch (error) {
        showMessage('转换失败: ' + error.message, 'error');
        return;
    }

    var fileName = normalizeFilmFileName(document.getElementById('fileName').value, 'output.film');

    uploadFilmFileViaBle(fileName, fileData);
}

function assertFilmTransferIdle() {
    if (filmTransState === BLE_FILM_TRANS_STATE_STARTED || legacyFilmTransferActive)
        throw new Error('已有文件传输进行中，请等待完成或断开重连');
    if (isAppDevice() && window.ArkDevice && window.ArkDevice.busy())
        throw new Error('设备正在执行其他操作，请稍候');
}

async function uploadFilmFileViaBle(fileName, fileData) {
    try { if(window.Ark512) window.Ark512.assertUpload(fileData); }
    catch(error) { showMessage(error.message,'error'); return; }
    var expectedSize = getFilmFileExpectedSize(fileData);

    if (fileData.length !== expectedSize) {
        showMessage(`文件大小不符合要求(应为${expectedSize}字节)`, 'error');
        return;
    }

    assertFilmTransferIdle();
    if(window.Ark512 && window.Ark512.isExperimental(fileData)) ark512ExperimentalFiles.add(fileName);

    if (isAppDevice() && window.ArkDevice) {
        lastArkFilmUpload = { fileName, fileData: fileData.slice() };
        const transferContainer = document.getElementById('transfer-container');
        const cancel = document.getElementById('ark-upload-cancel');
        const retry = document.getElementById('ark-upload-retry');
        if (transferContainer) transferContainer.style.display = 'block';
        if (cancel) { cancel.hidden = false; cancel.disabled = false; }
        if (retry) retry.hidden = true;
        try {
            updateTransferStatus('准备传输...', 0);
            await transferFilmFile(fileName, fileData, (sent, total) => {
                updateTransferStatus(`已发送 ${sent}/${total} 字节`, Math.round(sent * 100 / total));
            }, 'BLE 图片上传');
            updateTransferStatus('已发送，待设备确认保存', 100);
            showMessage('已发送，待设备确认保存', 'info');
        } catch (error) {
            updateTransferStatus(error.message === '操作已取消' ? '已取消，设备连接已断开' : '传输失败', 0);
            showMessage('传输未完成: ' + error.message + '；重连后从头重试同一文件', 'error');
        } finally {
            if (cancel) cancel.hidden = true;
            if (retry) { retry.hidden = false; retry.disabled = false; }
        }
        return;
    }

    const transferContainer = document.getElementById('transfer-container');
    if (transferContainer) {
        transferContainer.style.display = 'block';
    }

    try {
        updateTransferStatus('准备传输...', 0);

        filmTransState = BLE_FILM_TRANS_STATE_STARTED;
        filmTransFileName = fileName;
        filmTransFileSize = fileData.length;
        filmTransSentBytes = 0;

        await transferFilmFile(fileName, fileData, (sent, total) => {
            filmTransSentBytes = sent;
            updateTransferStatus(`传输中: ${sent}/${total} 字节`, Math.round(sent * 100 / total));
        });

        updateTransferStatus('传输完成', 100);
        showMessage('文件传输成功!', 'success');

    } catch (error) {
        console.error('传输失败:', error);
        filmTransState = BLE_FILM_TRANS_STATE_IDLE;
        legacyFilmTransferActive = false;
        updateTransferStatus('传输失败', 0);
        showMessage('传输失败: ' + error.message, 'error');
    }
}

/**
 * 用浏览器原生 CompressionStream('deflate') 压缩 film（输出标准 zlib 流，78 9c 头）。
 * 固件端 inflateInit() 可直接解压。不支持时回退 pako（esptool-js.js 内联了 pako 2.1.0）。
 * @returns {Promise<Uint8Array>} 压缩后的字节
 */
async function compressFilmDeflate(fileData) {
    if (typeof CompressionStream === 'function') {
        try {
            const stream = new Blob([fileData]).stream().pipeThrough(new CompressionStream('deflate'));
            return new Uint8Array(await new Response(stream).arrayBuffer());
        } catch (e) {
            console.warn('CompressionStream 压缩失败，回退 pako:', e);
        }
    }
    if (typeof pako === 'object' && typeof pako.deflate === 'function') {
        return pako.deflate(fileData);
    }
    throw new Error('当前环境不支持 zlib 压缩');
}

/**
 * 查询经典固件是否支持 zlib 压缩 film（0x59 能力位 bit17）。
 * 结果按连接缓存；查询失败按不支持处理（走原始传输，保持兼容）。
 */
async function supportsZlibFilm() {
    if (gZlibFilmCapsChecked) return gZlibFilmSupported;
    try {
        const caps = await requestClassic(BLE_FILM_TRANS_CH_CAPABILITIES_GET, null, 2500);
        if (!caps || caps.length !== 5 || caps[0] !== 1) {
            gZlibFilmSupported = false;
        } else {
            const flags = (((caps[1] << 24) | (caps[2] << 16) | (caps[3] << 8) | caps[4]) >>> 0);
            gZlibFilmSupported = (flags & BLE_CAPS_FLAG_ZLIB_FILM) !== 0;
        }
    } catch (e) {
        gZlibFilmSupported = false;
    }
    gZlibFilmCapsChecked = true;
    return gZlibFilmSupported;
}

/*
 * 通用上传前压缩：任何文件类型（film/动图/GB ROM/资源）都适用。
 * 设备宣告 0x59 bit17 才尝试；仅当压缩后严格变小才替换，否则原样返回。
 */
async function prepareCompressedUpload(fileData) {
    try {
        if (await supportsZlibFilm()) {
            const compressed = await compressFilmDeflate(fileData);
            if (compressed.length >= 32 && compressed.length < fileData.length) {
                console.log(`zlib 压缩: ${fileData.length} -> ${compressed.length} 字节 ` +
                            `(${Math.round(compressed.length * 100 / fileData.length)}%)`);
                return { data: compressed, compressed: true };
            }
        }
    } catch (e) {
        console.warn('上传压缩失败，改用原始传输:', e);
    }
    return { data: fileData, compressed: false };
}

/*
 * 传输一份已构建好的 film，所有上传入口共用，保证速度一致：
 *  - Ark：走 ArkDevice 的批量写队列（无响应写 + 每 16 包一次 0x42 屏障）
 *  - 经典固件：同样的窗口化写（能无响应写就不逐包等 GATT 回执）
 * onProgress(sentBytes, totalBytes) 可选，用于页面进度显示。
 */
async function transferFilmFile(fileName, fileData, onProgress, runLabel) {
    const report = typeof onProgress === 'function' ? onProgress : function() {};

    if (isAppDevice() && window.ArkDevice) {
        await window.ArkDevice.run(runLabel || 'BLE 图片上传', async ctx => {
            await ctx.uploadFile(fileName, fileData, report);
        });
        filmTransState = BLE_FILM_TRANS_STATE_STOPPED;
        return;
    }

    // 经典固件：若支持 zlib 压缩，先压缩再传输（压缩流由固件 STOP 时 inflate 还原）
    const prepared = await prepareCompressedUpload(fileData);
    const wireData = prepared.data;
    const wireCompressed = prepared.compressed;

    await sendBleFileStart();
    await sendBleFileName(fileName);
    await sendBleFileLen(wireData.length, wireCompressed);

    const chunkSize = BLE_CHUNK_SIZE;
    const useNr = !!(characteristic && characteristic.properties &&
        characteristic.properties.writeWithoutResponse &&
        typeof characteristic.writeValueWithoutResponse === 'function');
    let sinceBarrier = 0;
    for (let i = 0; i < wireData.length; i += chunkSize) {
        const chunk = wireData.slice(i, i + chunkSize);
        await sendBleFileData(chunk, useNr);
        report(Math.min(i + chunk.length, wireData.length), wireData.length);
        if (useNr && ++sinceBarrier >= BLE_WRITE_NR_BURST) {
            sinceBarrier = 0;
            await requestTransferBarrier();
        }
    }
    if (useNr && sinceBarrier > 0) await requestTransferBarrier();

    await sendBleFileStop();
    filmTransState = BLE_FILM_TRANS_STATE_STOPPED;
}

function bindArkUploadControls() {
    if (arkUploadControlsBound) return;
    const cancel = document.getElementById('ark-upload-cancel');
    const retry = document.getElementById('ark-upload-retry');
    if (!cancel || !retry) return;
    arkUploadControlsBound = true;
    cancel.addEventListener('click', () => { if (window.ArkDevice) window.ArkDevice.cancel(); });
    retry.addEventListener('click', async () => {
        if (!lastArkFilmUpload) { showMessage('尚无可重试的 Ark 文件', 'error'); return; }
        if (window.ArkDevice && window.ArkDevice.busy()) { showMessage('请等待当前操作结束', 'error'); return; }
        if (window.ArkDevice && !window.ArkDevice.connected()) {
            try { await window.ArkDevice.reconnect(); }
            catch (error) { showMessage('重连失败: ' + error.message, 'error'); return; }
        }
        uploadFilmFileViaBle(lastArkFilmUpload.fileName, lastArkFilmUpload.fileData);
    });
}

function calculateChecksum(data, len) {
    let sum = 0;
    for (let i = 0; i < len; i++) {
        sum += data[i];
    }
    return sum & 0xFF;
}

async function sendBleFileStart() {
    if (isAppDevice() && window.ArkDevice && window.ArkDevice.busy())
        throw new Error('设备正在执行其他操作');
    legacyFilmTransferActive = true;
    const packet = new Uint8Array(4);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_FILE_START;
    packet[2] = 0;
    packet[3] = calculateChecksum(packet, 3);

    await characteristic.writeValue(packet);
    console.log('发送 FILE_START');
    await delay(BLE_CTRL_DELAY);
}

async function sendBleFileName(fileName) {
    const nameBytes = new TextEncoder().encode(fileName);
    const packet = new Uint8Array(4 + nameBytes.length);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_FILE_NAME;
    packet[2] = nameBytes.length;
    packet.set(nameBytes, 3);
    packet[packet.length - 1] = calculateChecksum(packet, packet.length - 1);

    await characteristic.writeValue(packet);
    console.log('发送 FILE_NAME:', fileName);
    await delay(BLE_CTRL_DELAY);
}

async function sendBleFileLen(fileSize, compressed) {
    // len=4：原始 film（兼容老固件）；len=5 且第5字节=0x5A：zlib 压缩流
    const isCompressed = !!compressed;
    const packet = new Uint8Array(isCompressed ? 9 : 8);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_FILE_LEN;
    packet[2] = isCompressed ? 5 : 4;
    packet[3] = (fileSize >> 24) & 0xFF;
    packet[4] = (fileSize >> 16) & 0xFF;
    packet[5] = (fileSize >> 8) & 0xFF;
    packet[6] = fileSize & 0xFF;
    if (isCompressed) {
        packet[7] = 0x5A;  // FILM_COMPRESSED_FLAG
    }
    packet[packet.length - 1] = calculateChecksum(packet, packet.length - 1);

    await characteristic.writeValue(packet);
    console.log('发送 FILE_LEN:', fileSize, isCompressed ? '(zlib 压缩)' : '');
    await delay(BLE_CTRL_DELAY);
}

async function sendBleFileData(data, withoutResponse) {
    const packet = new Uint8Array(4 + data.length);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_FILE_DATA;
    packet[2] = data.length;
    packet.set(data, 3);
    packet[packet.length - 1] = calculateChecksum(packet, packet.length - 1);

    if (withoutResponse && characteristic &&
        typeof characteristic.writeValueWithoutResponse === 'function') {
        try {
            await characteristic.writeValueWithoutResponse(packet);
            return;
        } catch (error) {
            /* 某些适配器/系统不支持无响应长包，退回带响应 */
        }
    }
    await characteristic.writeValue(packet);
    await delay(BLE_DATA_DELAY);
}

/* 无响应写没有逐包回执，用 0x42 查询当“处理到这里的屏障” */
function requestTransferBarrier(timeoutMs) {
    if (!characteristic) return Promise.reject(new Error('设备未连接'));
    if (bleBarrierPending) return Promise.reject(new Error('上一屏障尚未完成'));
    const packet = new Uint8Array(4);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_CTRL_SCREEN_RESOLUTION_GET;
    packet[2] = 0;
    packet[3] = calculateChecksum(packet, 3);
    return new Promise((resolve, reject) => {
        const timer = setTimeout(() => {
            if (bleBarrierPending && bleBarrierPending.timer === timer) {
                bleBarrierPending = null;
                reject(new Error('设备处理超时'));
            }
        }, timeoutMs || 10000);
        bleBarrierPending = { resolve: resolve, reject: reject, timer: timer };
        characteristic.writeValue(packet).catch(function (error) {
            if (bleBarrierPending && bleBarrierPending.timer === timer) {
                clearTimeout(timer);
                bleBarrierPending = null;
                reject(error);
            }
        });
    });
}

function resolveTransferBarrier() {
    if (!bleBarrierPending) return;
    const pending = bleBarrierPending;
    bleBarrierPending = null;
    clearTimeout(pending.timer);
    pending.resolve();
}

async function sendBleFileStop(silent) {
    // silent=true 时带静默 flag（55 04 01 01 SUM），设备保存后不自动加载显示
    const len = silent ? 1 : 0;
    const packet = new Uint8Array(4 + len);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_FILE_STOP;
    packet[2] = len;
    if (silent) packet[3] = 0x01;
    packet[packet.length - 1] = calculateChecksum(packet, packet.length - 1);

    await characteristic.writeValue(packet);
    legacyFilmTransferActive = false;
    console.log('发送 FILE_STOP');
    await delay(BLE_CTRL_DELAY);
}

function updateTransferStatus(message, progress) {
    const statusEl = document.getElementById('transfer-status');
    const progressEl = document.getElementById('transfer-progress');
    const progressBarEl = document.getElementById('transfer-progress-bar');

    if (statusEl) {
        statusEl.textContent = message;
    }

    if (progressBarEl) {
        progressBarEl.style.width = progress + '%';
    }

    if (progressEl) {
        progressEl.textContent = progress + '%';
    }
}

function delay(ms) {
    if (!(ms > 0)) return Promise.resolve();
    return new Promise(resolve => setTimeout(resolve, ms));
}

function checkBluetoothStatus() {
    const status = document.getElementById('connection-status');
    if (status && device && device.gatt && device.gatt.connected) {
        status.textContent = '已连接';
        status.className = 'status connected';
    }
}

setInterval(checkBluetoothStatus, 5000);

async function sendBleOtaStart() {
    const packet = new Uint8Array(4);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_OTA_START;
    packet[2] = 0;
    packet[3] = calculateChecksum(packet, 3);

    await characteristic.writeValue(packet);
    console.log('发送 OTA_START');
    await delay(BLE_CTRL_DELAY);
}

async function sendBleOtaLen(fileSize) {
    if (isAppDevice() && window.ArkDevice && window.ArkDevice.busy())
        throw new Error('设备正在执行其他操作');
    const packet = new Uint8Array(8);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_OTA_LEN;
    packet[2] = 4;
    packet[3] = (fileSize >> 24) & 0xFF;
    packet[4] = (fileSize >> 16) & 0xFF;
    packet[5] = (fileSize >> 8) & 0xFF;
    packet[6] = fileSize & 0xFF;
    packet[7] = calculateChecksum(packet, 7);

    await characteristic.writeValue(packet);
    console.log('发送 OTA_LEN:', fileSize);
    await delay(BLE_CTRL_DELAY);
}

async function sendBleOtaData(data, withoutResponse) {
    const packet = new Uint8Array(4 + data.length);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_OTA_DATA;
    packet[2] = data.length;
    packet.set(data, 3);
    packet[packet.length - 1] = calculateChecksum(packet, packet.length - 1);

    if (withoutResponse && characteristic &&
        typeof characteristic.writeValueWithoutResponse === 'function') {
        try {
            await characteristic.writeValueWithoutResponse(packet);
            return;
        } catch (error) {
        }
    }
    await characteristic.writeValue(packet);
    await delay(BLE_DATA_DELAY);
}

async function sendBleOtaStop() {
    const packet = new Uint8Array(4);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_OTA_STOP;
    packet[2] = 0;
    packet[3] = calculateChecksum(packet, 3);

    await characteristic.writeValue(packet);
    console.log('发送 OTA_STOP');
    await delay(BLE_CTRL_DELAY);
}

function updateOtaTransferStatus(message, progress) {
    const statusEl = document.getElementById('ota-transfer-status');
    const progressEl = document.getElementById('ota-transfer-progress');
    const progressBarEl = document.getElementById('ota-transfer-progress-bar');

    if (statusEl) {
        statusEl.textContent = message;
    }

    if (progressBarEl) {
        progressBarEl.style.width = progress + '%';
    }

    if (progressEl) {
        progressEl.textContent = progress + '%';
    }
}

async function uploadOtaFileViaBle(fileData) {
    if (!device || !server || !characteristic) {
        showMessage('请先连接设备', 'error');
        return;
    }

    if (isAppDevice()) {
        if (!window.ArkOta || !window.ArkDevice || (fileData && fileData.length < 352)) {
            showMessage('请选择带硬件标识的 ' + deviceFamilyLabel() + ' OTA 应用镜像', 'error');
            return;
        }
        const transferContainer = document.getElementById('ota-transfer-container');
        if (transferContainer) transferContainer.style.display = 'block';
        let started = false, stopIssued = false;
        try {
            await window.ArkDevice.run(deviceFamilyLabel() + ' OTA', async ctx => {
                updateOtaTransferStatus('正在核对设备和固件…', 0);
                const { bytes, image } = await window.ArkOta.prepare(ctx, fileData);
                started = true;
                updateOtaTransferStatus('初始化固件分区...', 0);
                await ctx.send(BLE_FILM_TRANS_CH_OTA_LEN, arkU32(bytes.length));
                // OTA_LEN 会同步擦除整分区。只有 BLE 任务处理完之后才能开始传数据。
                const ready = await ctx.request(BLE_FILM_TRANS_CH_CTRL_SCREEN_RESOLUTION_GET, new Uint8Array(), 15000);
                if (ready.length !== 5) throw new Error('OTA 初始化后未收到有效的设备响应');
                let chunks = 0;
                const bulk = arkBulkWriteSupported();
                const burst = bulk ? 16 : 32;
                for (let offset = 0; offset < bytes.length; offset += BLE_CHUNK_SIZE) {
                    await ctx.send(BLE_FILM_TRANS_CH_OTA_DATA, bytes.slice(offset, offset + BLE_CHUNK_SIZE));
                    if (!bulk) await delay(4);
                    chunks++;
                    if (chunks % burst === 0) {
                        const processed = await ctx.request(BLE_FILM_TRANS_CH_CTRL_SCREEN_RESOLUTION_GET, new Uint8Array(), 15000);
                        if (processed.length !== 5) throw new Error('OTA 数据处理屏障响应无效');
                    }
                    const sent = Math.min(offset + BLE_CHUNK_SIZE, bytes.length);
                    updateOtaTransferStatus(`已发送 ${sent}/${bytes.length} 字节`, Math.round(sent * 100 / bytes.length));
                }
                if (chunks % burst !== 0) {
                    const processed = await ctx.request(BLE_FILM_TRANS_CH_CTRL_SCREEN_RESOLUTION_GET, new Uint8Array(), 15000);
                    if (processed.length !== 5) throw new Error('OTA 末尾处理屏障响应无效');
                }
                window.ArkOta.expectBoot(image);
                stopIssued = true;
                await ctx.send(BLE_FILM_TRANS_CH_OTA_STOP, new Uint8Array());
            });
            updateOtaTransferStatus('已发送，重连后检查构建指纹', 100);
            showMessage('设备重启后请重连并点击「检查更新」，核对构建指纹。', 'info');
        } catch (error) {
            if (!started) {
                updateOtaTransferStatus(error.message, 0);
                showMessage(error.message, 'warning');
            } else if (stopIssued && (!device || !device.gatt || !device.gatt.connected)) {
                updateOtaTransferStatus('结束阶段已断开，重连后检查构建指纹', 100);
                showMessage('设备可能正在重启。请重连并点击「检查更新」，核对构建指纹。', 'info');
            } else {
                updateOtaTransferStatus('OTA 已停止，需人工检查设备状态', 0);
                showMessage('OTA 中断: ' + error.message + '。请人工检查设备状态后恢复；不会自动续发或重试。', 'error');
            }
        }
        return;
    }

    const transferContainer = document.getElementById('ota-transfer-container');
    if (transferContainer) {
        transferContainer.style.display = 'block';
    }

    try {
        updateOtaTransferStatus('准备传输...', 0);

        otaTransState = BLE_OTA_TRANS_STATE_STARTED;
        otaTransFileSize = fileData.length;
        otaTransSentBytes = 0;

        await sendBleOtaLen(fileData.length);

        await delay(50);

        const chunkSize = BLE_CHUNK_SIZE;
        const useNr = !!(characteristic && characteristic.properties &&
            characteristic.properties.writeWithoutResponse &&
            typeof characteristic.writeValueWithoutResponse === 'function');
        let sinceBarrier = 0;
        let sentBytes = 0;
        for (let i = 0; i < fileData.length; i += chunkSize) {
            const chunk = fileData.slice(i, i + chunkSize);
            await sendBleOtaData(chunk, useNr);
            sentBytes += chunk.length;
            otaTransSentBytes = sentBytes;

            const progress = Math.round((sentBytes / fileData.length) * 100);
            updateOtaTransferStatus(`传输中: ${sentBytes}/${fileData.length} 字节`, progress);

            if (useNr && ++sinceBarrier >= BLE_WRITE_NR_BURST) {
                sinceBarrier = 0;
                await requestTransferBarrier();
            }
        }
        if (useNr && sinceBarrier > 0) await requestTransferBarrier();

        await sendBleOtaStop();

        otaTransState = BLE_OTA_TRANS_STATE_STOPPED;
        updateOtaTransferStatus('传输完成', 100);
        showMessage('OTA升级文件传输成功!', 'success');

    } catch (error) {
        console.error('OTA传输失败:', error);
        otaTransState = BLE_OTA_TRANS_STATE_IDLE;
        updateOtaTransferStatus('传输失败', 0);
        showMessage('OTA传输失败: ' + error.message, 'error');
    }
}

function arkU32(value) {
    return new Uint8Array([(value >>> 24) & 255, (value >>> 16) & 255, (value >>> 8) & 255, value & 255]);
}

function selectOtaFile() {
    if (isAppDevice() && window.ArkOta) {
        window.ArkOta.choose(false);
        return;
    }
    const fileInput = document.getElementById('ota-file-input');
    if (fileInput) {
        fileInput.click();
    }
}

function handleOtaFileSelect(event) {
    const file = event.target.files[0];
    if (!file) return;
    if (isAppDevice() && window.ArkOta) {
        event.target.value = '';
        void window.ArkOta.importFile(file);
        return;
    }

    const reader = new FileReader();
    reader.onload = function(e) {
        const arrayBuffer = e.target.result;
        const uint8Array = new Uint8Array(arrayBuffer);

        const sizeInfo = document.getElementById('ota-file-size');
        if (sizeInfo) {
            sizeInfo.textContent = `文件大小: ${uint8Array.length} 字节`;
        }

        window.selectedOtaData = uint8Array;

        event.target.value = '';
    };
    reader.readAsArrayBuffer(file);
}

function startOtaUpgrade() {
    if (!device || !server || !characteristic) {
        showMessage('请先连接设备', 'error');
        return;
    }

    if (isAppDevice() && window.ArkOta) {
        return uploadOtaFileViaBle();
    }
    if (!window.selectedOtaData) {
        showMessage('请先选择OTA升级文件', 'error');
        return;
    }

    return uploadOtaFileViaBle(window.selectedOtaData);
}

async function sendBleCmd(cmdType, data = null) {
    if (!device || !server || !characteristic) {
        throw new Error('请先连接设备');
    }

    debugLog('sendBleCmd: cmd=' + cmdType.toString(16) + ', data=' + data);

    return queueBleCmd(async () => {
        let packet;
        if (data === null) {
            packet = new Uint8Array(4);
            packet[0] = BLE_CMD_HEAD;
            packet[1] = cmdType;
            packet[2] = 0;
            packet[3] = calculateChecksum(packet, 3);
        } else {
            packet = new Uint8Array(5);
            packet[0] = BLE_CMD_HEAD;
            packet[1] = cmdType;
            packet[2] = 1;
            packet[3] = data;
            packet[4] = calculateChecksum(packet, 4);
        }

        debugLog('发送数据包: ' + Array.from(packet).map(b => b.toString(16).padStart(2, '0')).join(' '));

        try {
            await characteristic.writeValue(packet);
            debugLog('BLE写入成功', 'success');
        } catch (err) {
            debugLog('BLE写入失败: ' + err.message, 'error');
            throw err;
        }

        console.log('发送命令:', cmdType.toString(16), data !== null ? '数据:' + data : '');
        await delay(BLE_CTRL_DELAY);
    });
}

async function sendBleReboot() {
    if (!device || !server || !characteristic) {
        showMessage('请先连接设备', 'error');
        return;
    }
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_REBOOT);
    showMessage('重启命令已发送', 'success');
}

async function sendBleReset() {
    if (!device || !server || !characteristic) {
        showMessage('请先连接设备', 'error');
        return;
    }
    if (!confirm('确定要重置设备吗？设备将恢复出厂设置并重启。')) {
        return;
    }
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_RESET);
    showMessage('重置命令已发送，设备将重启', 'success');
}

async function sendBleSdReset() {
    if (!device || !server || !characteristic) {
        showMessage('请先连接设备', 'error');
        return;
    }
    if (!confirm('确定要格式化SD卡吗？此操作将清除SD卡上所有数据。')) {
        return;
    }
    if (!confirm('再次确认：格式化后SD卡所有数据将永久丢失，确定继续吗？')) {
        return;
    }
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_SDRESET);
    showMessage('格式化命令已发送，设备将重启', 'success');
}

async function sendBlePwrRead() {
    if (!device || !server || !characteristic) {
        showMessage('请先连接设备', 'error');
        debugLog('电量读取失败: 未连接设备', 'error');
        return null;
    }
    try {
        debugLog('发送电量读取命令...');
        await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_PWRREAD);
        debugLog('电量读取命令已发送', 'success');
        return true;
    } catch (error) {
        showMessage('发送电量读取命令失败', 'error');
        debugLog('电量读取失败: ' + error.message, 'error');
        return null;
    }
}

async function sendBleScreenResolutionGet() {
    if (!device || !server || !characteristic) {
        return;
    }
    try {
        await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_SCREEN_RESOLUTION_GET);
    } catch (error) {
        debugLog('查询屏幕参数失败: ' + error.message, 'error');
    }
}

// 设置设备按键（单击/双击/长按）的 HID 键值
// 数据：事件(1) + 修饰键(1) + 键数(1) + 键码(n)
async function sendBleKeyboardKeySet(event, modifier, keycodes) {
    if (!device || !server || !characteristic) {
        throw new Error('请先连接设备');
    }

    const keys = keycodes || [];
    const packet = new Uint8Array(7 + keys.length);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_CTRL_KEYBOARD_KEY_SET;
    packet[2] = 3 + keys.length;
    packet[3] = event & 0xFF;
    packet[4] = modifier & 0xFF;
    packet[5] = keys.length;
    for (let i = 0; i < keys.length; i++) {
        packet[6 + i] = keys[i] & 0xFF;
    }
    packet[packet.length - 1] = calculateChecksum(packet, packet.length - 1);

    debugLog('设置键值: event=' + event + ' modifier=0x' + (modifier & 0xFF).toString(16) + ' keys=' + keys.length);
    await characteristic.writeValue(packet);
    await delay(BLE_CTRL_DELAY);
}

// 查询设备按键键值（不带参数返回单击/双击/长按三组）
async function sendBleKeyboardKeyGet() {
    if (!device || !server || !characteristic) {
        throw new Error('请先连接设备');
    }

    const packet = new Uint8Array(4);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_CTRL_KEYBOARD_KEY_GET;
    packet[2] = 0;
    packet[3] = calculateChecksum(packet, 3);

    await characteristic.writeValue(packet);
    await delay(BLE_CTRL_DELAY);
}

// 时间同步（0x4D）：把浏览器当前时间 + 本机时区发给设备
// 载荷：4B 大端 Unix 秒（UTC） + 2B 大端 int16 时区（距 UTC 分钟数，东为正）
// 设备应用后原样回显这 6 字节用于确认；不合法（时间戳不在 2020~2100 / 时区超 ±14 小时）则不回包，只能靠超时判定
const TIME_SYNC_TIMEOUT_MS = 2000;
let timeSyncPending = null; // { resolve, timer }：等待设备回显期间的回调

// 时区分钟数 → “+08:00” / “-05:00”
function formatTimeZoneText(tzMin) {
    var sign = tzMin < 0 ? '-' : '+';
    var abs = Math.abs(tzMin);
    var p2 = function(n) { return (n < 10 ? '0' : '') + n; };
    return sign + p2(Math.floor(abs / 60)) + ':' + p2(abs % 60);
}

// 设备回显的秒 + 时区 → “2026-09-20 14:32 (+08:00)”
function formatTimeSyncResult(sec, tzMin) {
    var d = new Date(sec * 1000);
    var p2 = function(n) { return (n < 10 ? '0' : '') + n; };
    return d.getFullYear() + '-' + p2(d.getMonth() + 1) + '-' + p2(d.getDate()) + ' ' +
        p2(d.getHours()) + ':' + p2(d.getMinutes()) + ' (' + formatTimeZoneText(tzMin) + ')';
}

// 发送时间同步并等待设备回显，超时或未回显时 reject
async function sendBleTimeSync() {
    if (!device || !server || !characteristic) {
        throw new Error('请先连接设备');
    }
    if (timeSyncPending) {
        throw new Error('上一次同步还在等待设备回显');
    }

    var sec = Math.floor(Date.now() / 1000);
    // getTimezoneOffset() 返回的是“本地比 UTC 早多少分钟”，与设备要求的符号相反，需取负
    var tzMin = -new Date().getTimezoneOffset();

    const packet = new Uint8Array(10);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_CTRL_TIME_SYNC;
    packet[2] = 6;
    packet[3] = (sec >>> 24) & 0xFF;
    packet[4] = (sec >>> 16) & 0xFF;
    packet[5] = (sec >>> 8) & 0xFF;
    packet[6] = sec & 0xFF;
    packet[7] = (tzMin >> 8) & 0xFF;
    packet[8] = tzMin & 0xFF;
    packet[9] = calculateChecksum(packet, 9);

    // 先挂上回显等待再发包，避免设备回包早于等待建立
    const echoed = new Promise((resolve, reject) => {
        timeSyncPending = {
            resolve: resolve,
            timer: setTimeout(function() {
                timeSyncPending = null;
                reject(new Error('2 秒内未收到设备回显，时间可能未生效'));
            }, TIME_SYNC_TIMEOUT_MS)
        };
    });

    try {
        await characteristic.writeValue(packet);
    } catch (err) {
        clearTimeout(timeSyncPending.timer);
        timeSyncPending = null;
        debugLog('时间同步发送失败: ' + err.message, 'error');
        throw err;
    }
    debugLog('发送时间同步: ' + sec + 's, tz=' + tzMin + 'min (' + formatTimeZoneText(tzMin) + ')');

    return await echoed;
}

async function onTimeSync() {
    if (!device || !server || !characteristic) {
        showMessage('请先连接设备', 'error');
        return;
    }
    try {
        const echo = await sendBleTimeSync();
        const text = formatTimeSyncResult(echo.sec, echo.tzMin);
        showMessage('设备时间已同步：' + text, 'success');
        debugLog('时间同步已确认: ' + text, 'success');
    } catch (error) {
        showMessage('设备时间未确认，可能未生效: ' + error.message, 'warning');
        debugLog('时间同步未确认: ' + error.message, 'error');
    }
}

// 时间同步（0x4D）只有 app 框架设备（FRAMEFILMARK / FRAMEFILMINK）实现；
// 三机型固件与 Dock 底座的命令表都没有该命令 → 默认隐藏，仅 Ark / Ink 连上后显示
function syncTimeSyncAvailability() {
    const section = document.getElementById('time-sync-section');
    if (section) {
        section.style.display = isAppDevice() ? '' : 'none';
    }
}

function syncArkDeviceNameAvailability() {
    const section = document.getElementById('ark-device-name-section');
    const connected = !!device && !!characteristic && !!device.gatt && !!device.gatt.connected;
    const supported = connected && typeof supportsExtendedBle === 'function' && supportsExtendedBle();
    if (section) section.style.display = supported ? '' : 'none';
    const hint = document.getElementById('ark-device-name-hint');
    if (hint && supported) {
        hint.textContent = '固定前缀 ' + deviceNamePrefix() +
            '；后缀限 1–' + deviceNameSuffixMax() + ' 个 UTF-8 字节。保存后重启设备生效。';
    }
    const count = document.getElementById('ark-name-byte-count');
    if (count && supported) {
        count.textContent = '0 / ' + deviceNameSuffixMax() + ' 字节';
    }
}

function finishArkNameRequest(error, name) {
    const pending = arkNamePending;
    if (!pending) return;
    arkNamePending = null;
    clearTimeout(pending.timer);
    if (error) pending.reject(error); else pending.resolve(name);
}

function parseArkNameResponse(payload) {
    if (!payload.length) throw new Error('设备名称回包为空');
    if (payload[0] === 1) throw new Error('名称参数无效');
    if (payload[0] === 2) throw new Error('设备保存失败，请重试');
    if (payload[0] !== 0) throw new Error('设备返回未知状态 ' + payload[0]);
    const nameBytes = payload.slice(1);
    if (!nameBytes.length || nameBytes[nameBytes.length - 1] !== 0) throw new Error('设备名称回包缺少结束符');
    const name = new TextDecoder('utf-8', { fatal: true }).decode(nameBytes.slice(0, -1));
    if (name.indexOf(deviceNamePrefix()) !== 0) throw new Error('设备返回的名称前缀无效');
    return name;
}

function requestArkDeviceName(channel, suffix) {
    if (!device || !server || !characteristic || !device.gatt || !device.gatt.connected)
        return Promise.reject(new Error('请先通过蓝牙连接设备'));
    if (arkNamePending) return Promise.reject(new Error('上一条名称命令尚未完成'));
    if (window.ArkDevice && window.ArkDevice.busy()) return Promise.reject(new Error('请等待当前 Ark 操作结束'));
    if (filmTransState !== BLE_FILM_TRANS_STATE_IDLE && filmTransState !== BLE_FILM_TRANS_STATE_STOPPED ||
        otaTransState !== BLE_OTA_TRANS_STATE_IDLE && otaTransState !== BLE_OTA_TRANS_STATE_STOPPED)
        return Promise.reject(new Error('文件传输期间不能修改设备名称'));
    const encoded = channel === BLE_FILM_TRANS_CH_DEVICE_NAME_SET ? new TextEncoder().encode(suffix) : new Uint8Array();
    const payload = channel === BLE_FILM_TRANS_CH_DEVICE_NAME_SET ? new Uint8Array(encoded.length + 1) : encoded;
    if (channel === BLE_FILM_TRANS_CH_DEVICE_NAME_SET) payload.set(encoded);
    const packet = new Uint8Array(payload.length + 4);
    packet[0] = BLE_CMD_HEAD; packet[1] = channel; packet[2] = payload.length;
    packet.set(payload, 3);
    packet[packet.length - 1] = calculateChecksum(packet, packet.length - 1);
    const nameCharacteristic = characteristic;
    return new Promise((resolve, reject) => {
        const pending = { channel, resolve, reject, timer: null };
        arkNamePending = pending;
        queueBleCmd(async () => {
            if (arkNamePending !== pending) return;
            if (!device || !device.gatt || !device.gatt.connected || characteristic !== nameCharacteristic) {
                finishArkNameRequest(new Error('设备已断开'));
                return;
            }
            if (filmTransState !== BLE_FILM_TRANS_STATE_IDLE && filmTransState !== BLE_FILM_TRANS_STATE_STOPPED ||
                otaTransState !== BLE_OTA_TRANS_STATE_IDLE && otaTransState !== BLE_OTA_TRANS_STATE_STOPPED) {
                finishArkNameRequest(new Error('文件传输期间不能修改设备名称'));
                return;
            }
            try {
                await nameCharacteristic.writeValue(packet);
                if (arkNamePending === pending) {
                    pending.timer = setTimeout(() => finishArkNameRequest(new Error('设备未响应；请确认固件已支持设备名称命令')), 5000);
                }
                await delay(BLE_CTRL_DELAY);
            } catch (error) {
                if (arkNamePending === pending) finishArkNameRequest(error);
            }
        });
    });
}

async function loadArkDeviceName() {
    const status = document.getElementById('ark-device-name-status');
    if (typeof supportsExtendedBle !== 'function' || !supportsExtendedBle() || !status) return;
    const epoch = connectionEpoch;
    const connectedCharacteristic = characteristic;
    status.textContent = '等待设备空闲后读取名称…';
    try {
        while (epoch === connectionEpoch && characteristic === connectedCharacteristic &&
               device && device.gatt && device.gatt.connected &&
               ((window.ArkDevice && window.ArkDevice.busy()) || arkNamePending)) await delay(100);
        if (epoch !== connectionEpoch || characteristic !== connectedCharacteristic ||
            !device || !device.gatt || !device.gatt.connected) return;
        status.textContent = '正在读取设备名称…';
        const name = await requestArkDeviceName(BLE_FILM_TRANS_CH_DEVICE_NAME_GET);
        if (epoch !== connectionEpoch || characteristic !== connectedCharacteristic) return;
        document.getElementById('ark-device-name-current').textContent = name;
        const suffix = name.slice(deviceNamePrefix().length);
        document.getElementById('ark-device-name-suffix').value = suffix;
        const count = document.getElementById('ark-name-byte-count');
        if (count) {
            count.textContent = new TextEncoder().encode(suffix).length + ' / ' +
                deviceNameSuffixMax() + ' 字节';
        }
        status.textContent = '已读取设备当前配置。';
    } catch (error) {
        if (epoch === connectionEpoch && characteristic === connectedCharacteristic)
            status.textContent = '读取失败：' + error.message;
    }
}

async function saveArkDeviceName() {
    const status = document.getElementById('ark-device-name-status');
    const button = document.getElementById('ark-device-name-save');
    const suffix = document.getElementById('ark-device-name-suffix').value;
    const byteLength = new TextEncoder().encode(suffix).length;
    if (byteLength < 1 || byteLength > deviceNameSuffixMax() || !suffix.trim() ||
        /[\x00-\x1f\x7f-\x9f]/.test(suffix)) {
        status.textContent = '后缀须为 1–' + deviceNameSuffixMax() +
            ' 个 UTF-8 字节，不能全为空白或包含控制字符。';
        return;
    }
    button.disabled = true; status.textContent = '正在保存名称…';
    try {
        const name = await requestArkDeviceName(BLE_FILM_TRANS_CH_DEVICE_NAME_SET, suffix);
        document.getElementById('ark-device-name-current').textContent = name;
        status.textContent = '已保存 ' + name + '。重启设备后广播名称生效。';
    } catch (error) { status.textContent = '保存失败：' + error.message; }
    finally { button.disabled = false; }
}

// ==================== 经典固件扩展：LED / 能力 / 硬件信息 ====================
// 0x2C/0x2D LED 模式；0x59 能力协商；0x5D 硬件识别。请求串行化，同一时刻只挂一条。

function finishClassicRequest(error, payload) {
    var pending = classicPending;
    if (!pending) return;
    classicPending = null;
    clearTimeout(pending.timer);
    if (error) pending.reject(error); else pending.resolve(payload);
}

function requestClassic(channel, payload, timeoutMs) {
    if (!device || !characteristic || !characteristic.writeValue)
        return Promise.reject(new Error('请先连接设备'));
    if (classicPending) return Promise.reject(new Error('上一条设备命令尚未完成'));

    var bytes = payload || new Uint8Array(0);
    var packet = new Uint8Array(bytes.length + 4);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = channel;
    packet[2] = bytes.length;
    packet.set(bytes, 3);
    packet[packet.length - 1] = calculateChecksum(packet, packet.length - 1);

    return new Promise(function (resolve, reject) {
        var pending = { channel: channel, resolve: resolve, reject: reject, timer: null };
        classicPending = pending;
        queueBleCmd(async function () {
            if (classicPending !== pending) return;
            if (!device || !device.gatt || !device.gatt.connected || !characteristic) {
                finishClassicRequest(new Error('设备已断开'));
                return;
            }
            try {
                await characteristic.writeValue(packet);
                if (classicPending === pending) {
                    pending.timer = setTimeout(function () {
                        finishClassicRequest(new Error('设备未响应'));
                    }, timeoutMs || 3000);
                }
            } catch (error) {
                if (classicPending === pending) finishClassicRequest(error);
            }
        });
    });
}

function readU32BE(bytes, offset) {
    return (((bytes[offset] << 24) | (bytes[offset + 1] << 16) |
             (bytes[offset + 2] << 8) | bytes[offset + 3]) >>> 0);
}

function formatBytesMB(value) {
    if (!value) return '未知';
    var mb = value / (1024 * 1024);
    return (mb % 1 === 0 ? mb.toFixed(0) : mb.toFixed(1)) + ' MB';
}

function describeCapabilities(caps) {
    if (!caps || caps.length !== 5 || caps[0] !== 1) return '未知';
    var flags = ((caps[1] << 24) | (caps[2] << 16) | (caps[3] << 8) | caps[4]) >>> 0;
    var names = [];
    if (flags & (1 << 1)) names.push('WiFi 传图');
    if (flags & (1 << 6)) names.push('硬件识别');
    if (flags & (1 << 13)) names.push('确认上传');
    if (flags & (1 << 16)) names.push('灯效设置');
    if (flags & (1 << 17)) names.push('zlib 压缩传图');
    return names.length ? names.join(' / ') : '基础';
}

function htmlEscape(value) {
    return String(value).replace(/[&<>"']/g, function (c) {
        return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c];
    });
}

function devMetaChip(label, value) {
    return '<div class="dev-chip"><span>' + htmlEscape(label) + '</span><b>' +
        htmlEscape(value) + '</b></div>';
}

async function loadClassicDeviceInfo() {
    var view = document.getElementById('classic-device-info');
    if (!view || typeof supportsClassicInfo !== 'function' || !supportsClassicInfo()) return;
    view.innerHTML = '<span class="dev-meta__placeholder">正在读取…</span>';
    try {
        var caps = await requestClassic(BLE_FILM_TRANS_CH_CAPABILITIES_GET, null, 2500)
            .catch(function () { return null; });
        var hw = await requestClassic(BLE_FILM_TRANS_CH_HARDWARE_INFO_GET, null, 2500);
        if (!hw || hw.length < 15 || hw[0] !== 1) throw new Error('硬件信息格式无效');
        var target = '';
        for (var i = 14; i < hw.length && hw[i] !== 0; i++) target += String.fromCharCode(hw[i]);
        var bus = hw[13] === 2 ? 'Octal' : (hw[13] === 1 ? 'Quad' : '未知');
        view.innerHTML =
            devMetaChip('目标', target || '未知') +
            devMetaChip('芯片', ((hw[1] << 8) | hw[2]) + ' · rev ' + ((hw[3] << 8) | hw[4])) +
            devMetaChip('Flash', formatBytesMB(readU32BE(hw, 5))) +
            devMetaChip('PSRAM', formatBytesMB(readU32BE(hw, 9)) + ' · ' + bus) +
            devMetaChip('能力', describeCapabilities(caps));
    } catch (error) {
        view.innerHTML = '<span class="dev-meta__placeholder">读取失败：' +
            htmlEscape(error.message) + '</span>';
    }
}

// 有 RGB 指示灯、且支持 0x2C/0x2D 的机型：经典三机型 + 通行证版（blu-ink 无 LED）
function supportsLedControls() {
    return (typeof isClassicFilmDevice === 'function' && isClassicFilmDevice()) ||
           isAppDevice();
}

// 支持系统设置 TLV（0x62/0x6F）的机型：经典三机型、blu-ink 与通行证版 / Ink
function supportsDeviceSettings() {
    return isAppDevice() ||
           currentDeviceType === 'FRAMEFILMBLUINK' ||
           (typeof isClassicFilmDevice === 'function' && isClassicFilmDevice());
}

async function loadClassicLedMode() {
    var select = document.getElementById('classic-led-mode');
    var status = document.getElementById('classic-led-status');
    if (!select || !supportsLedControls()) return;
    if (status) status.textContent = '正在读取…';
    try {
        var reply = await requestClassic(BLE_FILM_TRANS_CH_CTRL_LED_MODE_GET, null, 2500);
        if (!reply || reply.length < 1) throw new Error('回包无效');
        select.value = String(reply[0]);
        syncLedVisibility();
        if (status) status.textContent = '当前模式：' + select.options[select.selectedIndex].text;
    } catch (error) {
        if (status) status.textContent = '读取失败：' + error.message;
    }
}

async function saveClassicLedMode() {
    var select = document.getElementById('classic-led-mode');
    var status = document.getElementById('classic-led-status');
    if (!select || !supportsLedControls()) return;
    var value = parseInt(select.value, 10);
    if (isNaN(value) || value < 0 || value > 2) value = 0;
    if (status) status.textContent = '正在保存…';
    try {
        var reply = await requestClassic(BLE_FILM_TRANS_CH_CTRL_LED_MODE, new Uint8Array([value]), 3000);
        if (reply && reply.length >= 1) select.value = String(reply[0]);
        syncLedVisibility();
        if (status) status.textContent = '已保存：' + select.options[select.selectedIndex].text;
    } catch (error) {
        if (status) status.textContent = '保存失败：' + error.message;
    }
}

// ==================== 系统设置 TLV（0x62 / 0x6F） ====================
function settingsTlvU8(tag, value) {
    return [tag, 1, value & 0xFF];
}

function settingsTlvU16(tag, value) {
    return [tag, 2, (value >> 8) & 0xFF, value & 0xFF];
}

function settingsTlvRgb(tag, rgb) {
    return [tag, 3, (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF];
}

function parseSettingsTlv(bytes) {
    var out = {};
    var i = 0;
    while (i + 2 <= bytes.length) {
        var tag = bytes[i];
        var len = bytes[i + 1];
        if (i + 2 + len > bytes.length) break;
        if (len === 1) out[tag] = bytes[i + 2];
        else if (len === 2) out[tag] = (bytes[i + 2] << 8) | bytes[i + 3];
        else if (len === 3) out[tag] = (bytes[i + 2] << 16) | (bytes[i + 3] << 8) | bytes[i + 4];
        i += 2 + len;
    }
    return out;
}

function formatSleepTimeout(seconds) {
    return seconds < 60 ? seconds + '秒' : Math.round(seconds / 60) + '分钟';
}

function updateSleepTimeoutDisplay(seconds) {
    var select = document.getElementById('sleep-timeout-select');
    var value = document.getElementById('sleep-timeout-value');
    if (select) select.value = String(seconds);
    if (value) value.textContent = formatSleepTimeout(seconds);
    debugLog('自动休眠时长: ' + formatSleepTimeout(seconds));
}

function updateLedBrightnessDisplay(percent) {
    var slider = document.getElementById('led-brightness');
    var value = document.getElementById('led-brightness-value');
    if (slider) slider.value = String(percent);
    if (value) value.textContent = percent + '%';
}

function hsvToRgb(h, s, v) {
    h = ((h % 360) + 360) % 360;
    s = Math.max(0, Math.min(1, s));
    v = Math.max(0, Math.min(1, v));
    var c = v * s;
    var hp = h / 60;
    var x = c * (1 - Math.abs((hp % 2) - 1));
    var r = 0, g = 0, b = 0;
    if (hp < 1) { r = c; g = x; }
    else if (hp < 2) { r = x; g = c; }
    else if (hp < 3) { g = c; b = x; }
    else if (hp < 4) { g = x; b = c; }
    else if (hp < 5) { r = x; b = c; }
    else { r = c; b = x; }
    var m = v - c;
    return ((Math.round((r + m) * 255) << 16) |
            (Math.round((g + m) * 255) << 8) |
            Math.round((b + m) * 255)) >>> 0;
}

function rgbToHsv(rgb) {
    var value = (Number(rgb) & 0xFFFFFF) >>> 0;
    var r = ((value >> 16) & 0xFF) / 255;
    var g = ((value >> 8) & 0xFF) / 255;
    var b = (value & 0xFF) / 255;
    var max = Math.max(r, g, b);
    var min = Math.min(r, g, b);
    var delta = max - min;
    var h = 0;

    if (delta !== 0) {
        if (max === r) h = ((g - b) / delta) % 6;
        else if (max === g) h = (b - r) / delta + 2;
        else h = (r - g) / delta + 4;
        h *= 60;
        if (h < 0) h += 360;
    }
    return { h: h, s: max === 0 ? 0 : delta / max, v: max };
}

// 无极色盘：角度选色相，半径选饱和度；渐变模式只取色相环
function ledWheelInit(wheelId, defaultRgb) {
    var wheel = document.getElementById(wheelId);
    if (!wheel || wheel.dataset.ready) return;
    wheel.dataset.ready = '1';

    function applyFromPointer(event) {
        var rect = wheel.getBoundingClientRect();
        var cx = rect.left + rect.width / 2;
        var cy = rect.top + rect.height / 2;
        var dx = event.clientX - cx;
        var dy = event.clientY - cy;
        var radius = rect.width / 2;
        var dist = Math.min(Math.sqrt(dx * dx + dy * dy), radius);
        var hue = (Math.atan2(dy, dx) * 180 / Math.PI + 90 + 360) % 360;
        var sat = wheel.dataset.mode === 'hue' ? 1 : Math.min(1, dist / radius);
        ledWheelSetColor(wheelId, hsvToRgb(hue, sat, 1));
    }

    function onMove(event) {
        if (!wheel.dataset.dragging) return;
        event.preventDefault();
        applyFromPointer(event);
    }

    function onUp() {
        wheel.dataset.dragging = '';
        window.removeEventListener('pointermove', onMove);
        window.removeEventListener('pointerup', onUp);
        window.removeEventListener('pointercancel', onUp);
    }

    wheel.addEventListener('pointerdown', function (event) {
        event.preventDefault();
        wheel.dataset.dragging = '1';
        applyFromPointer(event);
        window.addEventListener('pointermove', onMove);
        window.addEventListener('pointerup', onUp);
        window.addEventListener('pointercancel', onUp);
    });

    ledWheelSetColor(wheelId, defaultRgb);
}

// 设置色盘颜色并同步光标、预览色块和十六进制值
function ledWheelSetColor(wheelId, rgb) {
    var wheel = document.getElementById(wheelId);
    if (!wheel || rgb === undefined || rgb === null || isNaN(Number(rgb))) return null;

    var value = (Number(rgb) & 0xFFFFFF) >>> 0;
    var hsv = rgbToHsv(value);
    var hue = hsv.h;
    var sat = hsv.s;

    if (wheel.dataset.mode === 'hue') {
        hue = hsv.s < 0.05 ? 180 : hsv.h;
        sat = 1;
        value = hsvToRgb(hue, 1, 1);
    }

    /* 色盘固定 150px，光标留 10px 边距，用百分比定位，隐藏时也能算对 */
    var innerPct = 43.3;
    var angle = (hue - 90) * Math.PI / 180;
    var x = 50 + Math.cos(angle) * sat * innerPct;
    var y = 50 + Math.sin(angle) * sat * innerPct;

    var cursor = document.getElementById(wheelId + '-cursor');
    if (cursor) {
        cursor.style.left = x + '%';
        cursor.style.top = y + '%';
    }

    wheel.dataset.value = String(value);

    var hex = '#' + ('000000' + value.toString(16)).slice(-6).toUpperCase();
    var valueEl = document.getElementById(wheelId.replace('-wheel', '-color-value'));
    if (valueEl) valueEl.textContent = hex;
    var preview = document.getElementById(wheelId.replace('-wheel', '-color-preview'));
    if (preview) preview.style.backgroundColor = hex;

    return value;
}

function ledWheelGetColor(wheelId) {
    var wheel = document.getElementById(wheelId);
    if (!wheel || wheel.dataset.value === undefined) return null;
    return parseInt(wheel.dataset.value, 10);
}

function applyDeviceSettings(settings) {
    if (!settings || Object.keys(settings).length === 0) return;
    var fields = document.getElementById('ark-settings-fields');
    if (fields) fields.hidden = false;
    if (settings[BLE_SETTINGS_TAG_SLEEP_TIMEOUT] !== undefined) {
        updateSleepTimeoutDisplay(settings[BLE_SETTINGS_TAG_SLEEP_TIMEOUT]);
    }
    if (settings[BLE_SETTINGS_TAG_LED_BRIGHTNESS] !== undefined) {
        updateLedBrightnessDisplay(settings[BLE_SETTINGS_TAG_LED_BRIGHTNESS]);
    }
    if (settings[BLE_SETTINGS_TAG_LED_MODE] !== undefined) {
        var led = document.getElementById('classic-led-mode');
        if (led) led.value = String(settings[BLE_SETTINGS_TAG_LED_MODE]);
        syncLedVisibility();
    }
    var ledExt = document.getElementById('led-extended');
    if (settings[BLE_SETTINGS_TAG_LED_EFFECT] !== undefined) {
        if (ledExt) ledExt.style.display = '';
        var effect = document.getElementById('led-effect');
        if (effect) effect.value = String(settings[BLE_SETTINGS_TAG_LED_EFFECT]);
        syncLedColorBlocks();
        ledWheelInit('led-breath-wheel', 0xFFFFFF);
        ledWheelInit('led-rainbow-wheel', 0x00FFFF);
        if (settings[BLE_SETTINGS_TAG_LED_BREATH_COLOR] !== undefined) {
            ledWheelSetColor('led-breath-wheel', settings[BLE_SETTINGS_TAG_LED_BREATH_COLOR]);
        }
        if (settings[BLE_SETTINGS_TAG_LED_RAINBOW_COLOR] !== undefined) {
            ledWheelSetColor('led-rainbow-wheel', settings[BLE_SETTINGS_TAG_LED_RAINBOW_COLOR]);
        }
    } else if (ledExt) {
        ledExt.style.display = 'none';
    }
    if (settings[BLE_SETTINGS_TAG_LANGUAGE] !== undefined) {
        var lang = document.getElementById('ark-language-select');
        if (lang) lang.value = String(settings[BLE_SETTINGS_TAG_LANGUAGE]);
    }
    if (settings[BLE_SETTINGS_TAG_BOOT_PAGE] !== undefined) {
        var boot = document.getElementById('ark-boot-page-select');
        if (boot) boot.value = String(settings[BLE_SETTINGS_TAG_BOOT_PAGE]);
    }
    if (settings[BLE_SETTINGS_TAG_START_APP] !== undefined) {
        var start = document.getElementById('ark-start-app-select');
        if (start) start.value = String(settings[BLE_SETTINGS_TAG_START_APP]);
    }
    var shotRow = document.getElementById('ark-screenshot-row');
    if (settings[BLE_SETTINGS_TAG_SCREENSHOT] !== undefined) {
        var shot = document.getElementById('ark-screenshot-switch');
        if (shot) shot.checked = settings[BLE_SETTINGS_TAG_SCREENSHOT] === 1;
        if (shotRow) shotRow.style.display = '';
    } else if (shotRow) {
        shotRow.style.display = 'none';
    }
    var nfcRow = document.getElementById('ark-nfc-row');
    if (settings[BLE_SETTINGS_TAG_NFC] !== undefined) {
        var nfc = document.getElementById('ark-nfc-switch');
        if (nfc) nfc.checked = settings[BLE_SETTINGS_TAG_NFC] === 1;
        if (nfcRow) nfcRow.style.display = '';
    } else if (nfcRow) {
        nfcRow.style.display = 'none';
    }
    if (settings[BLE_SETTINGS_TAG_BT] !== undefined) {
        var bt = document.getElementById('ark-bt-switch');
        if (bt) bt.checked = settings[BLE_SETTINGS_TAG_BT] === 1;
    }
    if (settings[BLE_SETTINGS_TAG_WIFI] !== undefined) {
        var wifi = document.getElementById('wifi-enable-switch');
        if (wifi) wifi.checked = settings[BLE_SETTINGS_TAG_WIFI] === 1;
    }
    if (settings[BLE_SETTINGS_TAG_SLEEP_MODE] !== undefined) {
        updateSleepSwitchDisplay(settings[BLE_SETTINGS_TAG_SLEEP_MODE]);
    }
    if (settings[BLE_SETTINGS_TAG_AUTO_WAKE] !== undefined) {
        updateAutoWakeSwitchDisplay(settings[BLE_SETTINGS_TAG_AUTO_WAKE]);
    }
    if (settings[BLE_SETTINGS_TAG_WAKE_INTERVAL] !== undefined) {
        updateWakeDurationDisplay(settings[BLE_SETTINGS_TAG_WAKE_INTERVAL]);
    }
    if (settings[BLE_SETTINGS_TAG_ROTATE_180] !== undefined) {
        var rotate = document.getElementById('still-rotate-switch');
        if (rotate) rotate.checked = settings[BLE_SETTINGS_TAG_ROTATE_180] === 1;
    }
}

async function loadDeviceSettings() {
    if (!supportsDeviceSettings()) return;
    var status = document.getElementById('ark-settings-status');
    try {
        var reply = await requestClassic(BLE_FILM_TRANS_CH_CTRL_SETTINGS_GET, null, 2000);
        if (!reply || reply.length < 3) throw new Error('设备未返回设置');
        applyDeviceSettings(parseSettingsTlv(reply));
        if (status) status.textContent = '设置已读取。';
    } catch (error) {
        var fields = document.getElementById('ark-settings-fields');
        if (fields) fields.hidden = true;
        if (status) status.textContent = '设备未返回设置（可能需更新固件）：' + error.message;
        debugLog('读取系统设置失败: ' + error.message, 'error');
    }
}

let settingsWriteChain = Promise.resolve(null);

function sendDeviceSetting(tag, value, wide) {
    if (!device || !characteristic) {
        showMessage('请先连接设备', 'error');
        return Promise.resolve(null);
    }
    var payload = wide ? settingsTlvU16(tag, value) : settingsTlvU8(tag, value);
    var task = async function () {
        try {
            var reply = await requestClassic(BLE_FILM_TRANS_CH_CTRL_SETTINGS, new Uint8Array(payload), 3000);
            if (reply && reply.length >= 3) {
                applyDeviceSettings(parseSettingsTlv(reply));
                return reply;
            }
            showMessage('设备未确认设置（可能正忙或固件不支持）', 'error');
            return null;   // 设备忙时可能只回 1 字节状态
        } catch (error) {
            showMessage('设置失败：' + error.message, 'error');
            debugLog('系统设置写入失败: ' + error.message, 'error');
            return null;
        }
    };
    // 串行化：快速连续修改多项时不要撞上 requestClassic 的“上一条命令未完成”
    settingsWriteChain = settingsWriteChain.then(task, task);
    return settingsWriteChain;
}

function sendDeviceSettingRgb(tag, rgb, effect) {
    if (!device || !characteristic) {
        showMessage('请先连接设备', 'error');
        return Promise.resolve(null);
    }
    var payload = settingsTlvRgb(tag, rgb);
    /* 应用颜色时把当前灯效一起写入：否则设备回包里的旧灯效会把下拉框切回去 */
    if (effect !== undefined && effect !== null) {
        payload = settingsTlvU8(BLE_SETTINGS_TAG_LED_EFFECT, effect).concat(payload);
    }
    var task = async function () {
        try {
            var reply = await requestClassic(BLE_FILM_TRANS_CH_CTRL_SETTINGS, new Uint8Array(payload), 3000);
            if (reply && reply.length >= 3) {
                applyDeviceSettings(parseSettingsTlv(reply));
                return reply;
            }
            showMessage('设备未确认设置（可能正忙或固件不支持）', 'error');
            return null;
        } catch (error) {
            showMessage('设置失败：' + error.message, 'error');
            debugLog('系统设置写入失败: ' + error.message, 'error');
            return null;
        }
    };
    settingsWriteChain = settingsWriteChain.then(task, task);
    return settingsWriteChain;
}

function updateLedBrightnessLabel() {
    var slider = document.getElementById('led-brightness');
    var value = document.getElementById('led-brightness-value');
    if (slider && value) value.textContent = slider.value + '%';
}

async function applySleepTimeout() {
    var select = document.getElementById('sleep-timeout-select');
    if (!select) return;
    var seconds = parseInt(select.value, 10);
    var value = document.getElementById('sleep-timeout-value');
    if (value) value.textContent = formatSleepTimeout(seconds);
    var reply = await sendDeviceSetting(BLE_SETTINGS_TAG_SLEEP_TIMEOUT, seconds, true);
    if (reply) showMessage('自动休眠时长已设为 ' + formatSleepTimeout(seconds), 'success');
}

// 常灭时灯效和颜色都无关，整块折叠
function ledModeIsOff() {
    var mode = document.getElementById('classic-led-mode');
    return !!mode && mode.value === '1';
}

function syncLedVisibility() {
    var off = ledModeIsOff();
    var effectRow = document.getElementById('led-effect-row');
    if (effectRow) effectRow.style.display = off ? 'none' : '';

    if (off) {
        var breath = document.getElementById('led-breath-color-block');
        var rainbow = document.getElementById('led-rainbow-color-block');
        if (breath) breath.style.display = 'none';
        if (rainbow) rainbow.style.display = 'none';
    } else {
        syncLedColorBlocks();
    }
}

// 只展开当前灯效对应的颜色设置：呼吸 -> 呼吸色，渐变 -> 渐变主色
function syncLedColorBlocks() {
    if (ledModeIsOff()) {
        var breathOff = document.getElementById('led-breath-color-block');
        var rainbowOff = document.getElementById('led-rainbow-color-block');
        if (breathOff) breathOff.style.display = 'none';
        if (rainbowOff) rainbowOff.style.display = 'none';
        return;
    }

    var effect = document.getElementById('led-effect');
    var value = effect ? effect.value : '0';
    var breath = document.getElementById('led-breath-color-block');
    var rainbow = document.getElementById('led-rainbow-color-block');
    if (breath) breath.style.display = (value === '0') ? '' : 'none';
    if (rainbow) rainbow.style.display = (value === '1') ? '' : 'none';
}

function applyLedEffect() {
    var el = document.getElementById('led-effect');
    if (!el) return;
    syncLedColorBlocks();
    sendDeviceSetting(BLE_SETTINGS_TAG_LED_EFFECT, parseInt(el.value, 10), false);
}

function applyLedBreathColor() {
    var rgb = ledWheelGetColor('led-breath-wheel');
    if (rgb === null) return;
    var effect = document.getElementById('led-effect');
    sendDeviceSettingRgb(BLE_SETTINGS_TAG_LED_BREATH_COLOR, rgb,
        effect ? parseInt(effect.value, 10) : 0);
}

function applyLedRainbowColor() {
    var rgb = ledWheelGetColor('led-rainbow-wheel');
    if (rgb === null) return;
    var effect = document.getElementById('led-effect');
    sendDeviceSettingRgb(BLE_SETTINGS_TAG_LED_RAINBOW_COLOR, rgb,
        effect ? parseInt(effect.value, 10) : 1);
}

async function applyLedBrightness() {
    var slider = document.getElementById('led-brightness');
    if (!slider) return;
    var percent = parseInt(slider.value, 10);
    updateLedBrightnessDisplay(percent);
    var reply = await sendDeviceSetting(BLE_SETTINGS_TAG_LED_BRIGHTNESS, percent, false);
    if (reply) showMessage('LED 亮度已设为 ' + percent + '%', 'success');
}

function applyStillRotate() {
    var el = document.getElementById('still-rotate-switch');
    if (!el) return;
    sendDeviceSetting(BLE_SETTINGS_TAG_ROTATE_180, el.checked ? 1 : 0, false);
}

function applyArkLanguage() {
    var el = document.getElementById('ark-language-select');
    if (el) sendDeviceSetting(BLE_SETTINGS_TAG_LANGUAGE, parseInt(el.value, 10), false);
}

function applyArkBootPage() {
    var el = document.getElementById('ark-boot-page-select');
    if (el) sendDeviceSetting(BLE_SETTINGS_TAG_BOOT_PAGE, parseInt(el.value, 10), false);
}

function applyArkStartApp() {
    var el = document.getElementById('ark-start-app-select');
    if (el) sendDeviceSetting(BLE_SETTINGS_TAG_START_APP, parseInt(el.value, 10), false);
}

function applyArkScreenshot() {
    var el = document.getElementById('ark-screenshot-switch');
    if (el) sendDeviceSetting(BLE_SETTINGS_TAG_SCREENSHOT, el.checked ? 1 : 0, false);
}

function applyArkNfc() {
    var el = document.getElementById('ark-nfc-switch');
    if (el) sendDeviceSetting(BLE_SETTINGS_TAG_NFC, el.checked ? 1 : 0, false);
}

function applyArkBt() {
    var el = document.getElementById('ark-bt-switch');
    if (!el) return;
    if (!el.checked && !confirm('关闭蓝牙会立即断开与设备的连接，且无法再从网页重新开启。确定关闭？')) {
        loadDeviceSettings();
        return;
    }
    sendDeviceSetting(BLE_SETTINGS_TAG_BT, el.checked ? 1 : 0, false);
}

function syncSettingsAvailability() {
    var connected = !!device && !!characteristic && !!device.gatt && !!device.gatt.connected;
    var sleep = document.getElementById('sleep-timeout-select');
    if (sleep) sleep.disabled = !(connected && supportsDeviceSettings());
    var led = document.getElementById('classic-led-section');
    if (led) led.style.display = (connected && supportsLedControls()) ? '' : 'none';
    var rotateCard = document.getElementById('still-rotate-card');
    if (rotateCard) rotateCard.style.display = (connected && currentDeviceType === 'FRAMEFILMSTILL') ? '' : 'none';
    if (connected && supportsLedControls()) {
        /* 未读到设备设置前先给默认色盘，避免面板展开是空的 */
        ledWheelInit('led-breath-wheel', 0xFFFFFF);
        ledWheelInit('led-rainbow-wheel', 0x00FFFF);
        if (ledWheelGetColor('led-breath-wheel') === null) {
            ledWheelSetColor('led-breath-wheel', 0xFFFFFF);
        }
        if (ledWheelGetColor('led-rainbow-wheel') === null) {
            ledWheelSetColor('led-rainbow-wheel', 0x00FFFF);
        }
        syncLedVisibility();
    }
}

function syncClassicControlsAvailability() {
    var connected = !!device && !!characteristic && !!device.gatt && !!device.gatt.connected;
    var hasInfo = connected && typeof supportsClassicInfo === 'function' && supportsClassicInfo();
    var info = document.getElementById('classic-device-info-section');
    if (info) info.style.display = hasInfo ? '' : 'none';
    syncSettingsAvailability();
}

// ==================== App 控制 / 动画参数（仅通行证版） ====================
// 0x4B 切换 app：设备收到后由 app 调度器消费，不回包。
// 动画上传靠它把设备切到「动画」页（数据目录随之切到 /sdcard/animation）。
async function sendBleAppSwitch(appId) {
    if (!device || !server || !characteristic) {
        throw new Error('请先连接设备');
    }
    const packet = new Uint8Array(5);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_CTRL_APP_SWITCH;
    packet[2] = 1;
    packet[3] = appId & 0xFF;
    packet[4] = calculateChecksum(packet, 4);

    await characteristic.writeValue(packet);
    debugLog('切换 app → 0x' + (appId & 0xFF).toString(16));
    await delay(BLE_CTRL_DELAY);
}

// 0x49 动画参数设置（TLV，多字节大端，SET 静默不回包）
// 单包 DATA 建议 ≤15 字节，三个字段合计 11 字节，一包发完。
async function sendBleAnimParams(playMode, frameMs, loopSeconds) {
    if (!device || !server || !characteristic) {
        throw new Error('请先连接设备');
    }
    var data = [];
    if (typeof playMode === 'number') {
        data.push(BLE_ANIM_TAG_PLAY_MODE, 1, playMode & 0xFF);
    }
    if (typeof frameMs === 'number') {
        var ms = clamp(Math.round(frameMs), 100, 2000);
        data.push(BLE_ANIM_TAG_FRAME_MS, 2, (ms >> 8) & 0xFF, ms & 0xFF);
    }
    if (typeof loopSeconds === 'number') {
        var ls = clamp(Math.round(loopSeconds), 0, 600);
        data.push(BLE_ANIM_TAG_LOOP_SEC, 2, (ls >> 8) & 0xFF, ls & 0xFF);
    }

    const packet = new Uint8Array(4 + data.length);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_APP_ANIM_PARAM;
    packet[2] = data.length;
    packet.set(data, 3);
    packet[packet.length - 1] = calculateChecksum(packet, packet.length - 1);

    await characteristic.writeValue(packet);
    debugLog('下发动画参数: mode=' + playMode + ' frame=' + frameMs + 'ms loop=' + loopSeconds + 's');
    await delay(BLE_CTRL_DELAY);
}

// ==================== 蓝牙遥控（0x4E 远程按键注入） ====================
// 与设备本机按键同构：上/下 = 菜单导航，确认 = 进入，返回 = 退回主菜单（BACK；
// 旧固件退回双击），休眠 = 长按（画休眠卡后进低功耗）。设备应用后按来源链路回显 1 字节键值。
const KEY_INJECT_TIMEOUT_MS = 2000;
let keyInjectPending = null; // { resolve, timer }：等待设备回显期间的回调
let remoteWalletCapable = false; // 设备宣告 NFC 卡包能力（0x59 bit7）才显示「读卡」

var KEY_INJECT_NAMES = { 0: '确认', 1: '休眠', 2: '上', 3: '下', 4: '双击', 5: '返回' };

function keyInjectName(key) {
    return KEY_INJECT_NAMES[key] || ('未知(' + key + ')');
}

// 发送遥控按键并等待设备回显，超时或未回显时 reject
async function sendBleKeyInject(key, timeoutMs) {
    if (!device || !server || !characteristic) {
        throw new Error('请先连接设备');
    }
    if (keyInjectPending) {
        throw new Error('上一条遥控指令还在等待设备回显');
    }

    const packet = new Uint8Array(5);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_CTRL_KEY_INJECT;
    packet[2] = 1;
    packet[3] = key;
    packet[4] = calculateChecksum(packet, 4);

    // 先挂上回显等待再发包，避免设备回包早于等待建立
    const echoed = new Promise((resolve, reject) => {
        keyInjectPending = {
            resolve: resolve,
            timer: setTimeout(function() {
                keyInjectPending = null;
                reject(new Error('设备未回显'));
            }, timeoutMs || KEY_INJECT_TIMEOUT_MS)
        };
    });

    try {
        await characteristic.writeValue(packet);
    } catch (err) {
        clearTimeout(keyInjectPending.timer);
        keyInjectPending = null;
        debugLog('遥控指令发送失败: ' + err.message, 'error');
        throw err;
    }
    debugLog('发送遥控按键(协议值): ' + keyInjectName(key));

    return await echoed;
}

async function onRemoteKeyPress(key) {
    if (!device || !server || !characteristic) {
        showMessage('请先连接设备', 'error');
        return;
    }

    /* 上下对调后再发：固件侧 INPUT_PRESS_UP 对应的其实是硬件"下"键
       （HAL 的 UP/DOWN 引脚命名与实体按键相反），所以设备实体键方向是对的，
       遥控照协议值发就会反向 —— 反着发才和实体键一致。 */
    var name = keyInjectName(key);
    if (key === BLE_KEY_UP) {
        key = BLE_KEY_DOWN;
    } else if (key === BLE_KEY_DOWN) {
        key = BLE_KEY_UP;
    }

    try {
        if (key === BLE_KEY_BACK) {
            /* 「返回」优先发 BACK（0x05）：n16r8 起确认键双击不再退回主菜单
               （只用于卡包读卡），返回统一走返回键。2026-11-05 之前的固件没有
               0x05、不会回显（那批都是没有返回键的 n4r2），此时退回双击。 */
            try {
                await sendBleKeyInject(BLE_KEY_BACK, 1000);
            } catch (err) {
                if (!err || err.message !== '设备未回显') throw err;
                await sendBleKeyInject(BLE_KEY_DOUBLE);
            }
        } else {
            await sendBleKeyInject(key);
        }
        debugLog('遥控已注入: ' + name, 'success');
    } catch (error) {
        showMessage('遥控指令未确认: ' + error.message, 'warning');
        debugLog('遥控未确认: ' + error.message, 'error');
    }
}

// 遥控（0x4E 按键注入）只有 app 框架设备（FRAMEFILMARK / FRAMEFILMINK）可用：
// Dock 的按键是 PC 键盘（USB HID）、三机型固件没有该命令 → 默认隐藏，仅 Ark / Ink 连上后显示
function syncRemoteAvailability() {
    const section = document.getElementById('remote-section');
    if (section) {
        section.style.display = isAppDevice() ? '' : 'none';
    }
    /* 「读卡」= 卡包内双击确认键；只有 NFC 机型（n16r8）的固件才宣告 bit7，
       n4r2 的双击仍是"退回主菜单"，不显示该按钮避免误解 */
    const doubleBtn = document.getElementById('remote-double-btn');
    if (doubleBtn) {
        doubleBtn.style.display = (isAppDevice() && remoteWalletCapable) ? '' : 'none';
    }
    /* 手柄（0x75）同样是 app 框架设备专属：设备断连或换机型时退出遮挡层，
       避免对着已断开的设备继续按 */
    if (!isAppDevice() && typeof closeGamepad === 'function') closeGamepad();
}

// ==================== 游戏手柄输入（0x75） ====================
// 与 0x4E 遥控不同：手柄是「按住 / 松开」语义，DATA 为 2 字节大端按键位图（1 = 按下），
// 设备不回包。连接端只维护当前状态，写队列忙时用最新值覆盖（高频输入允许丢掉中间帧）。
// 位序与固件约定一致：bit0 A / bit1 B / bit2 Select / bit3 Start / bit4 Right /
// bit5 Left / bit6 Up / bit7 Down / bit8 R / bit9 L。
let gamepadWriteBusy = false;
let gamepadQueuedMask = null;

function sendGamepadState(mask) {
    if (!device || !server || !characteristic) return;
    gamepadQueuedMask = (mask | 0) & 0x7FF;   // bit0..bit9 = GB 键，bit10 = 退出游戏
    if (gamepadWriteBusy) return;
    flushGamepadState();
}

async function flushGamepadState() {
    if (gamepadQueuedMask === null) return;
    if (!device || !server || !characteristic || !device.gatt || !device.gatt.connected) {
        gamepadQueuedMask = null;
        return;
    }
    const mask = gamepadQueuedMask;
    gamepadQueuedMask = null;

    const packet = new Uint8Array(6);
    packet[0] = BLE_CMD_HEAD;
    packet[1] = BLE_FILM_TRANS_CH_GAMEPAD_INPUT;
    packet[2] = 2;
    packet[3] = (mask >> 8) & 0xFF;
    packet[4] = mask & 0xFF;
    packet[5] = calculateChecksum(packet, 5);

    gamepadWriteBusy = true;
    try {
        /* 手柄要的是低延迟：特征支持无响应写就走它，省掉逐包等确认 */
        if (arkBulkWriteSupported()) {
            await characteristic.writeValueWithoutResponse(packet);
        } else {
            await characteristic.writeValue(packet);
        }
    } catch (error) {
        debugLog('手柄输入发送失败: ' + error.message, 'error');
    } finally {
        gamepadWriteBusy = false;
        if (gamepadQueuedMask !== null) flushGamepadState();
    }
}

async function sendBleSleepSet(onoff) {
    if (!device || !server || !characteristic) {
        showMessage('请先连接设备', 'error');
        return;
    }
    try {
        await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_SLEEPONOFF, onoff ? 1 : 0);
        showMessage(onoff ? '休眠模式已开启' : '休眠模式已关闭', 'success');
    } catch (error) {
        showMessage('发送休眠设置命令失败', 'error');
    }
}

async function sendBleSleepModeSet(mode) {
    if (!device || !server || !characteristic) {
        showMessage('请先连接设备', 'error');
        return;
    }
    try {
        await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_SLEEPMODE, mode ? 1 : 0);
        showMessage(mode ? '自动唤醒已开启' : '自动唤醒已关闭', 'success');
    } catch (error) {
        showMessage('发送自动唤醒设置命令失败', 'error');
    }
}

async function sendBleSleepTimeSet(timeMinutes) {
    if (!device || !server || !characteristic) {
        showMessage('请先连接设备', 'error');
        return;
    }
    try {
        const packet = new Uint8Array(6);
        packet[0] = BLE_CMD_HEAD;
        packet[1] = BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_TIME;
        packet[2] = 2;
        packet[3] = (timeMinutes >> 8) & 0xFF;
        packet[4] = timeMinutes & 0xFF;
        packet[5] = calculateChecksum(packet, 5);

        await characteristic.writeValue(packet);
        debugLog('发送唤醒时间设置: ' + timeMinutes + ' min', 'success');
        showMessage('唤醒时间已设置: ' + formatDuration(timeMinutes), 'success');
    } catch (error) {
        debugLog('发送唤醒时间设置命令失败: ' + error.message, 'error');
        showMessage('发送唤醒时间设置命令失败', 'error');
    }
}

async function sendBleSleepOnOffGet() {
    if (!device || !server || !characteristic) {
        return;
    }
    try {
        await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_SLEEPONOFF_GET);
    } catch (error) {
        debugLog('查询休眠开关失败: ' + error.message, 'error');
    }
}

async function sendBleSleepModeGet() {
    if (!device || !server || !characteristic) {
        return;
    }
    try {
        await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_GET);
    } catch (error) {
        debugLog('查询自动唤醒开关失败: ' + error.message, 'error');
    }
}

async function sendBleSleepTimeGet() {
    if (!device || !server || !characteristic) {
        return;
    }
    try {
        await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_TIME_GET);
    } catch (error) {
        debugLog('查询唤醒时间失败: ' + error.message, 'error');
    }
}

async function sendBleModeSet(mode) {
    if (isAppDevice()) {
        showMessage('图片轮播请在设备的图片应用设置中调整', 'info');
        return;
    }
    if (!device || !server || !characteristic) {
        showMessage('请先连接设备', 'error');
        return;
    }
    try {
        await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_MODE, mode);
        const names = {0: '关闭', 1: '本地轮播', 2: 'WiFi轮播'};
        showMessage('已切换到' + (names[mode] || '未知') + '模式', 'success');
    } catch (error) {
        showMessage('发送模式设置命令失败', 'error');
    }
}

async function sendBleModeGet() {
    if (isAppDevice()) return;
    if (!device || !server || !characteristic) {
        return;
    }
    try {
        await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_MODE_GET);
    } catch (error) {
        console.error('查询模式失败:', error);
    }
}

function updatePhotoModeDisplay(mode) {
    document.querySelectorAll('.mode-button').forEach(btn => {
        btn.classList.remove('active');
    });
    var modeMap = {0: 'manual', 1: 'auto', 2: 'wifi'};
    var modeStr = modeMap[mode] || 'manual';
    var activeBtn = document.querySelector('.mode-button[data-mode="' + modeStr + '"]');
    if (activeBtn) {
        activeBtn.classList.add('active');
    }
}

async function setupBluetoothListener() {
    if (!characteristic) return;
    if (bluetoothListenerCharacteristic === characteristic) return;
    bluetoothListenerCharacteristic = characteristic;
    const sourceCharacteristic = characteristic;

    characteristic.addEventListener('characteristicvaluechanged', function(event) {
        if (sourceCharacteristic !== characteristic) return;
        const value = event.target.value;
        if (!value || value.byteLength < 4) return;

        const data = new Uint8Array(value.buffer, value.byteOffset, value.byteLength);
        console.log('收到蓝牙数据:', Array.from(data).map(b => b.toString(16)).join(' '));

        if (event.target === characteristic && data[0] === BLE_CMD_HEAD && data[1] === 0x59 &&
            data.length === data[2] + 4 && calculateChecksum(data, data.length - 1) === data[data.length - 1]) {
            const caps = data.slice(3, -1);
            window.Ark512?.setCapabilities(caps);
            window.NfcWallet?.setCapabilities(caps);
            window.ArkFiles?.setCapabilities(caps);
            window.WoInk?.setCapabilities(caps);
            remoteWalletCapable = caps.length === 5 && caps[0] === 1 && (caps[4] & 0x80) !== 0;
            syncRemoteAvailability();
        }
        if (window.ArkDevice && window.ArkDevice.notification(data)) return;

        const cmdType = data[1];
        const cmdLen = data[2];

        // 经典固件扩展命令（0x2C/0x2D/0x59/0x5D）的同步回包
        if (classicPending && data[0] === BLE_CMD_HEAD && cmdType === classicPending.channel &&
            data.length === cmdLen + 4 &&
            calculateChecksum(data, data.length - 1) === data[data.length - 1]) {
            finishClassicRequest(null, data.slice(3, -1));
            return;
        }

        // 设备终端（0x5F 日志流 / 0x5E 开关回包）
        if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_LOG_STREAM_DATA) {
            handleDeviceLogFrame(data, cmdLen);
            return;
        }
        if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_LOG_STREAM_CTRL && cmdLen === 1) {
            applyDeviceLogState(data[3] === 1);
            return;
        }

        if (arkNamePending && cmdType === arkNamePending.channel) {
            if (data.length !== cmdLen + 4 || data[0] !== BLE_CMD_HEAD ||
                calculateChecksum(data, data.length - 1) !== data[data.length - 1]) {
                finishArkNameRequest(new Error('设备名称回包格式或校验和无效'));
            } else {
                try { finishArkNameRequest(null, parseArkNameResponse(data.slice(3, -1))); }
                catch (error) { finishArkNameRequest(error); }
            }
            return;
        }

        if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_PWRREAD && cmdLen === 1) {
            const batteryLevel = data[3];
            updateBatteryDisplay(batteryLevel);
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_MODE_GET && cmdLen === 1) {
            const mode = data[3];
            updatePhotoModeDisplay(mode);
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_FILE_LIST && cmdLen >= 2) {
            const fileId = data[3];
            const nameLen = data[4];
            if (!validFilmReply(data) || nameLen < 2 || nameLen !== cmdLen - 2 ||
                data[4 + nameLen] !== 0) return;
            const filename = new TextDecoder().decode(data.subarray(5, 4 + nameLen));
            if (filmListCapture?.epoch === connectionEpoch) {
                filmListCapture.duplicateIds ||= filmListCapture.rows.has(fileId);
                filmListCapture.rows.set(fileId, { id: fileId, filename });
            }
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_FILE_DISPLAY_GET && cmdLen === 1 && validFilmDisplayReply(data)) {
            const currentId = data[3];
            updateCurrentDisplayId(currentId);
            finishFilmDisplayWaiter(null, currentId);
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_SLEEPONOFF_GET && cmdLen === 1) {
            const onoff = data[3];
            updateSleepSwitchDisplay(onoff);
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_GET && cmdLen === 1) {
            const mode = data[3];
            updateAutoWakeSwitchDisplay(mode);
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_TIME_GET && cmdLen === 2) {
            const timeMinutes = (data[3] << 8) | data[4];
            updateWakeDurationDisplay(timeMinutes);
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_SCREEN_RESOLUTION_GET && cmdLen === 5) {
            const panelId = data[3];
            const width = (data[4] << 8) | data[5];
            const height = (data[6] << 8) | data[7];
            if (bleBarrierPending) {
                /* 传输中的 0x42 只当作“前面的包已处理”的屏障，避免反复重排 UI */
                resolveTransferBarrier();
            } else {
                applyScreenParams(panelId, width, height);
                syncConnectedDeviceInfo();
            }
            debugLog('屏幕参数: panel_id=0x' + panelId.toString(16) + ', ' + width + 'x' + height);
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_KEYBOARD_KEY_GET && cmdLen >= 8) {
            // 每组：修饰键(1) + 键数(1) + 键码(6)，共 8 字节
            var keyGroups = [];
            for (var kp = 3; kp + 8 <= 3 + cmdLen; kp += 8) {
                var keyNum = data[kp + 1];
                keyGroups.push({
                    modifier: data[kp],
                    keycodes: Array.prototype.slice.call(data, kp + 2, kp + 2 + keyNum)
                });
            }
            debugLog('键值: ' + keyGroups.length + ' 组');
            if (typeof onKeyboardKeyReceived === 'function') {
                onKeyboardKeyReceived(keyGroups);
            }
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_TIME_SYNC && cmdLen === 6) {
            // 设备应用时间同步后原样回显 6 字节：4B 秒 + 2B 时区
            const echoSec = (((data[3] << 24) | (data[4] << 16) | (data[5] << 8) | data[6]) >>> 0);
            const echoTzMin = (((data[7] << 8) | data[8]) << 16) >> 16;
            if (timeSyncPending) {
                clearTimeout(timeSyncPending.timer);
                const onEcho = timeSyncPending.resolve;
                timeSyncPending = null;
                onEcho({ sec: echoSec, tzMin: echoTzMin });
            }
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_KEY_INJECT && cmdLen === 1) {
            // 设备注入按键后回显 1 字节键值（不保证被消费：开机卡/休眠卡占屏期间会丢弃）
            if (keyInjectPending) {
                clearTimeout(keyInjectPending.timer);
                const onEcho = keyInjectPending.resolve;
                keyInjectPending = null;
                onEcho({ key: data[3] });
            }
        }
        // WiFi 通知处理
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_WIFI_ENABLE_GET && cmdLen === 1) {
            const enable = data[3];
            const sw = document.getElementById('wifi-enable-switch');
            if (sw) sw.checked = (enable === 1);
            updateWifiModeButton(enable === 1);
            if (enable === 0) collapseNetworkSection();
            else expandNetworkSection(); // 使能时展开
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_WIFI_SSID_GET) {
            const ssid = String.fromCharCode.apply(null, data.slice(3, 3 + cmdLen)).replace(/\0.*$/, '');
            const el = document.getElementById('wifi-ssid-input');
            if (el) el.value = ssid;
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_WIFI_PASSWORD_GET) {
            const pwd = String.fromCharCode.apply(null, data.slice(3, 3 + cmdLen)).replace(/\0.*$/, '');
            const el = document.getElementById('wifi-password-input');
            if (el) el.value = pwd;
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_WIFI_SCAN_START && cmdLen === 1) {
            const status = data[3];
            if (status === 2 && wifiScanStartRetry < 3) {
                wifiScanStartRetry++;
                stopWifiScanPoll();
                updateWifiScanHint('WiFi 初始化中，稍后重试...');
                setTimeout(startWifiScan, 1000);
            } else if (status === 2) {
                stopWifiScanPoll();
                updateWifiScanHint('WiFi 未启用或初始化失败');
            } else if (status === 3) {
                stopWifiScanPoll();
                updateWifiScanHint('扫描启动失败，请重试');
            }
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_WIFI_SCAN_RESULT) {
            handleWifiScanResult(data, cmdLen);
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_FILM_API_URL_GET) {
            const url = String.fromCharCode.apply(null, data.slice(3, 3 + cmdLen)).replace(/\0.*$/, '');
            const el = document.getElementById('film-api-url-input');
            if (el) el.value = url;
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_INTERVAL_GET && cmdLen === 1) {
            const el = document.getElementById('film-heartbeat-interval-input');
            if (el) el.value = String(data[3]);
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_WIFI_CONNECT_GET && cmdLen === 1) {
            const status = data[3];
            updateWifiConnectStatus(status === 1);
            updateWifiStatusText(status === 1 ? '已连接' : '未连接');
            if (status === 1) stopWifiStatusPoll();
        }
        else if (data[0] === BLE_CMD_HEAD && cmdType === BLE_FILM_TRANS_CH_CTRL_FILM_DOWNLOAD_STATE && cmdLen === 2) {
            const state = data[3];
            const progress = data[4];
            console.log(`下载状态: state=${state}, progress=${progress}%`);
            updateDownloadStatus(state, progress);
        }
    });

    await characteristic.startNotifications().then(() => {
        console.log('蓝牙通知已开启');
    }).catch(err => {
        console.error('开启蓝牙通知失败:', err);
        bluetoothListenerCharacteristic = null;
        if (isAppDevice()) throw err;
    });
}

function updateBatteryDisplay(level) {
    const batteryIconText = document.getElementById('battery-icon-text');
    const batteryFillIcon = document.getElementById('battery-fill-icon');

    // 更新全局电量变量
    deviceBatteryLevel = level;

    if (batteryIconText) {
        batteryIconText.textContent = level + '%';
    }
    if (batteryFillIcon) {
        const maxWidth = 21;
        const fillWidth = Math.round((level / 100) * maxWidth);
        batteryFillIcon.setAttribute('width', fillWidth);
    }
}

function updateSleepSwitchDisplay(onoff) {
    const switchEl = document.getElementById('sleep-switch');
    if (switchEl) {
        switchEl.checked = onoff === 1;
    }
    debugLog('休眠模式: ' + (onoff ? '开启' : '关闭'));
}

function updateAutoWakeSwitchDisplay(mode) {
    const switchEl = document.getElementById('auto-wake-switch');
    if (switchEl) {
        switchEl.checked = mode === 1;
    }
    debugLog('自动唤醒: ' + (mode ? '开启' : '关闭'));
}

function updateWakeDurationDisplay(minutes) {
    const slider = document.getElementById('wake-duration');
    const valueDisplay = document.getElementById('wake-duration-value');
    if (slider) {
        slider.value = minutes;
    }
    if (valueDisplay) {
        valueDisplay.textContent = formatDuration(minutes);
    }
    debugLog('唤醒时间: ' + formatDuration(minutes));
}

function toggleSleepSwitch() {
    const switchEl = document.getElementById('sleep-switch');
    if (switchEl) {
        sendBleSleepSet(switchEl.checked);
    }
}

function toggleAutoWakeSwitch() {
    const switchEl = document.getElementById('auto-wake-switch');
    if (switchEl) {
        sendBleSleepModeSet(switchEl.checked);
    }
}

function formatDuration(minutes) {
    if (minutes < 60) {
        return minutes + '分钟';
    } else if (minutes === 60) {
        return '1小时';
    } else {
        const hours = Math.floor(minutes / 60);
        const mins = minutes % 60;
        if (mins === 0) {
            return hours + '小时';
        }
        return hours + '小时' + mins + '分钟';
    }
}

function updateWakeDurationSlider() {
    const slider = document.getElementById('wake-duration');
    const valueDisplay = document.getElementById('wake-duration-value');
    if (slider && valueDisplay) {
        const minutes = parseInt(slider.value);
        valueDisplay.textContent = formatDuration(minutes);
    }
}

function getWakeDurationInMinutes() {
    const slider = document.getElementById('wake-duration');
    return slider ? parseInt(slider.value) : 60;
}

function applyWakeDuration() {
    const minutes = getWakeDurationInMinutes();
    sendBleSleepTimeSet(minutes);
}

function setPhotoMode(mode) {
    var modeMap = { manual: 0, auto: 1, wifi: 2 };
    var modeValue = modeMap[mode] || 0;
    if (modeValue === 2 && !document.getElementById('wifi-enable-switch').checked) {
        showMessage('请先启用WiFi', 'error');
        return;
    }
    sendBleModeSet(modeValue);

    document.querySelectorAll('.mode-button').forEach(btn => {
        btn.classList.remove('active');
    });
    var activeButton = document.querySelector(`.mode-button[data-mode="${mode}"]`);
    if (activeButton) activeButton.classList.add('active');
}

function queueFilmFileTask(task) {
    if (!server?.connected || !characteristic) return Promise.reject(new Error('请先连接设备'));
    const epoch = connectionEpoch, link = characteristic;
    return new Promise((resolve, reject) => {
        queueBleCmd(async () => {
            const check = () => {
                if (epoch !== connectionEpoch || link !== characteristic || !server?.connected) {
                    throw new Error('设备连接已变化');
                }
            };
            const write = async (channel, payload = []) => {
                check();
                const packet = new Uint8Array([BLE_CMD_HEAD, channel, payload.length, ...payload, 0]);
                packet[packet.length - 1] = calculateChecksum(packet, packet.length - 1);
                await link.writeValue(packet);
                check();
            };
            try { check(); resolve(await task(write)); }
            catch (error) { reject(error); }
        });
    });
}

function validFilmReply(data) {
    return data.length === data[2] + 4 && calculateChecksum(data, data.length - 1) === data[data.length - 1];
}

// 0x08 是列表读取的结束标记（0x06 没有结束帧）。部分经典固件把回包缓冲区多声明 1 字节，
// 整块下发时会带一个无效尾字节；校验和仍在 LEN+3 处，所以按帧头声明长度校验以兼容这类固件。
function validFilmDisplayReply(data) {
    const frameLength = data[2] + 4;
    return data.length >= frameLength &&
        calculateChecksum(data, frameLength - 1) === data[frameLength - 1];
}

function finishFilmDisplayWaiter(error, id) {
    if (!filmDisplayWaiter) return;
    const waiter = filmDisplayWaiter;
    filmDisplayWaiter = null;
    clearTimeout(waiter.timer);
    if (error) waiter.reject(error);
    else waiter.resolve(id);
}

async function readFilmDisplayId(write) {
    const reply = new Promise((resolve, reject) => {
        filmDisplayWaiter = { resolve, reject, timer: setTimeout(() =>
            finishFilmDisplayWaiter(new Error('设备未返回完整文件列表，请刷新重试')), 20000) };
    });
    reply.catch(() => {});
    const waiter = filmDisplayWaiter;
    try {
        await write(BLE_FILM_TRANS_CH_FILE_DISPLAY_GET);
        return await reply;
    } catch (error) {
        if (filmDisplayWaiter === waiter) finishFilmDisplayWaiter(error);
        throw error;
    }
}

async function readFilmListSnapshot(write) {
    const capture = { epoch: connectionEpoch, rows: new Map(), duplicateIds: false };
    filmListCapture = capture;
    try {
        await write(BLE_FILM_TRANS_CH_FILE_LIST);
        // 0x06 没有结束帧；设备按顺序处理命令，后发的 0x08 回包用于确认列表已收完。
        await readFilmDisplayId(write);
        if (capture.epoch !== connectionEpoch) throw new Error('设备连接已变化');
        if (capture.duplicateIds) throw new Error('设备返回了重复文件编号，请分批整理 SD 卡后重试');
        return Array.from(capture.rows.values());
    } finally {
        if (filmListCapture === capture) filmListCapture = null;
    }
}

function sendBleFileList() {
    return queueFilmFileTask(async write => {
        window.fileListBuffer = await readFilmListSnapshot(write);
        updateFileListDisplay(window.fileListBuffer);
    });
}

var ark512ExperimentalFiles = new Set();
function sendBleFileDisplay(fileId) {
    var known = (window.fileListBuffer || []).find(function(file){return file.id === fileId;});
    if(known && ark512ExperimentalFiles.has(known.filename) && window.Ark512 && !window.Ark512.supported()) {
        var reason='设备未宣告 ABC9 实验播放能力（0x59 bit5），无法播放此实验 film';
        showMessage(reason,'error'); return Promise.reject(new Error(reason));
    }
    return new Promise((resolve, reject) => {
        if (!device || !server || !characteristic) {
            showMessage('请先连接设备', 'error');
            reject(new Error('未连接设备'));
            return;
        }
        queueBleCmd(async () => {
            let packet = new Uint8Array(5);
            packet[0] = BLE_CMD_HEAD;
            packet[1] = BLE_FILM_TRANS_CH_FILE_DISPLAY;
            packet[2] = 1;
            packet[3] = fileId & 0xFF;
            packet[4] = calculateChecksum(packet, 4);

            try {
                await characteristic.writeValue(packet);
                debugLog('显示文件命令已发送', 'success');
            } catch (err) {
                debugLog('显示文件命令失败: ' + err.message, 'error');
                reject(err);
                return;
            }
            await delay(BLE_CTRL_DELAY);
            resolve();
        });
    });
}

function sendBleFileDisplayGet() {
    return queueFilmFileTask(readFilmDisplayId);
}

async function sendBleCmdWithData(cmdType, value, dataLen = 4) {
    if (!device || !server || !characteristic) {
        throw new Error('请先连接设备');
    }

    return queueBleCmd(async () => {
        const packet = new Uint8Array(4 + dataLen);
        packet[0] = BLE_CMD_HEAD;
        packet[1] = cmdType;
        packet[2] = dataLen;

        if (dataLen === 1) {
            packet[3] = value & 0xFF;
        } else {
            packet[3] = (value >> 24) & 0xFF;
            packet[4] = (value >> 16) & 0xFF;
            packet[5] = (value >> 8) & 0xFF;
            packet[6] = value & 0xFF;
        }

        packet[packet.length - 1] = calculateChecksum(packet, packet.length - 1);

        debugLog('sendBleCmdWithData: ' + Array.from(packet).map(b => b.toString(16).padStart(2, '0')).join(' '));

        try {
            await characteristic.writeValue(packet);
            debugLog('BLE写入成功', 'success');
        } catch (err) {
            debugLog('BLE写入失败: ' + err.message, 'error');
            throw err;
        }

        console.log('发送命令:', cmdType.toString(16), '数据:' + value);
        await delay(BLE_CTRL_DELAY);
    });
}

// ==================== WiFi 配网功能 ====================

async function sendBleCmdString(cmdType, str, maxLen) {
    if (!device || !server || !characteristic) {
        throw new Error('请先连接设备');
    }
    return queueBleCmd(async () => {
        const enc = new TextEncoder();
        let bytes = enc.encode(str);
        const limit = Math.max(0, maxLen - 1);
        if (bytes.length > limit) {
            let end = limit;
            while (end > 0 && (bytes[end] & 0xC0) === 0x80) end--;
            bytes = bytes.slice(0, end);
        }
        const dataLen = bytes.length;
        const packet = new Uint8Array(4 + dataLen);
        packet[0] = BLE_CMD_HEAD;
        packet[1] = cmdType;
        packet[2] = dataLen;
        packet.set(bytes.slice(0, dataLen), 3);
        packet[packet.length - 1] = calculateChecksum(packet, packet.length - 1);
        debugLog('sendBleCmdString: cmd=' + cmdType.toString(16) + ' str=' + str);
        try {
            await characteristic.writeValue(packet);
            debugLog('BLE写入成功', 'success');
        } catch (err) {
            debugLog('BLE写入失败: ' + err.message, 'error');
            throw err;
        }
        await delay(BLE_CTRL_DELAY);
    });
}

async function sendBleWifiEnable(enable) {
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_WIFI_ENABLE, enable ? 1 : 0);
}

async function sendBleWifiEnableGet() {
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_WIFI_ENABLE_GET);
}

async function sendBleWifiSsidSet(ssid) {
    await sendBleCmdString(BLE_FILM_TRANS_CH_CTRL_WIFI_SSID, ssid, 64);
}

async function sendBleWifiSsidGet() {
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_WIFI_SSID_GET);
}

async function sendBleWifiPasswordSet(password) {
    await sendBleCmdString(BLE_FILM_TRANS_CH_CTRL_WIFI_PASSWORD, password, 64);
}

async function sendBleWifiPasswordGet() {
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_WIFI_PASSWORD_GET);
}

async function sendBleFilmApiUrlSet(url) {
    await sendBleCmdString(BLE_FILM_TRANS_CH_CTRL_FILM_API_URL, url, 128);
}

async function sendBleFilmApiUrlGet() {
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_FILM_API_URL_GET);
}

async function sendBleHeartbeatIntervalSet(sec) {
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_INTERVAL, sec);
}

async function sendBleHeartbeatIntervalGet() {
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_INTERVAL_GET);
}

async function sendBleFilmDownload() {
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_FILM_DOWNLOAD);
}

async function sendBleFilmDownloadStateGet() {
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_FILM_DOWNLOAD_STATE);
}

async function sendBleWifiConnect() {
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_WIFI_CONNECT);
}

async function sendBleWifiDisconnect() {
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_WIFI_DISCONNECT);
}

async function sendBleWifiConnectGet() {
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_WIFI_CONNECT_GET);
}

async function sendBleWifiClear() {
    await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_WIFI_CLEAR);
}

// WiFi UI 事件处理
function toggleWifiSwitch() {
    const sw = document.getElementById('wifi-enable-switch');
    if (!sw) return;
    const enable = sw.checked;
    sendBleWifiEnable(enable).catch(err => console.error(err));
    if (enable) {
        updateWifiStatusText('初始化中...');
        updateWifiModeButton(true);
    } else {
        updateWifiStatusText('已关闭');
        updateWifiConnectStatus(false);
        updateWifiModeButton(false);
        // WiFi禁用时，如果当前是WiFi轮播模式，改成本地轮播
        var activeBtn = document.querySelector('.mode-button.active');
        if (activeBtn && activeBtn.dataset.mode === 'wifi') {
            setPhotoMode('auto');
        }
    }
}

function updateWifiModeButton(wifiEnabled) {
    var btn = document.getElementById('mode-wifi-btn');
    if (btn) {
        btn.style.display = wifiEnabled ? '' : 'none';
    }
}

function applyWifiSsid() {
    const el = document.getElementById('wifi-ssid-input');
    if (!el || !el.value.trim()) return;
    sendBleWifiSsidSet(el.value.trim()).catch(err => console.error(err));
}

function applyWifiPassword() {
    const el = document.getElementById('wifi-password-input');
    if (!el) return;
    sendBleWifiPasswordSet(el.value).catch(err => console.error(err));
}

function applyFilmApiUrl() {
    const el = document.getElementById('film-api-url-input');
    if (!el || !el.value.trim()) return;
    sendBleFilmApiUrlSet(el.value.trim()).catch(err => console.error(err));
}

function applyHeartbeatInterval() {
    const el = document.getElementById('film-heartbeat-interval-input');
    if (!el || !el.value.trim()) return;
    const sec = parseInt(el.value.trim(), 10);
    if (!(sec >= 5 && sec <= 180)) { showMessage('心跳间隔需在 5–180 秒之间', 'error'); return; }
    sendBleHeartbeatIntervalSet(sec)
        .then(() => {
            showMessage('已发送，回读确认中…', 'success');
            // 设置后回读一次：输入框值不变说明固件不支持该命令（需烧录新固件）
            setTimeout(() => sendBleHeartbeatIntervalGet().catch(err => console.error(err)), 600);
        })
        .catch(err => console.error(err));
}

let downloadPollTimer = null;

function onFilmDownload() {
    if (!device || !server || !characteristic) return;
    sendBleFilmDownload().catch(err => console.error(err));
    // 开始轮询下载状态
    if (downloadPollTimer) clearInterval(downloadPollTimer);
    updateDownloadStatusText('下载中... 0%');
    downloadPollTimer = setInterval(() => {
        sendBleFilmDownloadStateGet().catch(err => console.error(err));
    }, 1000);
}

function stopDownloadPoll() {
    if (downloadPollTimer) {
        clearInterval(downloadPollTimer);
        downloadPollTimer = null;
    }
}

function updateDownloadStatus(state, progress) {
    switch (state) {
    case 0: // IDLE
        updateDownloadStatusText('就绪');
        stopDownloadPoll();
        break;
    case 1: // DOWNLOADING
        updateDownloadStatusText(`下载中... ${progress}%`);
        break;
    case 2: // DONE
        updateDownloadStatusText('下载完成');
        stopDownloadPoll();
        break;
    case 3: // ERROR
        updateDownloadStatusText('下载失败');
        stopDownloadPoll();
        break;
    }
}

function updateDownloadStatusText(text) {
    const el = document.getElementById('download-status-text');
    if (el) el.textContent = text;
}

// ==================== WiFi 扫描（配网用） ====================
var wifiScanPollTimer = null;
var wifiScanPollCount = 0;
var wifiScanPending = false;
var wifiScanStartRetry = 0;
const WIFI_SCAN_POLL_MAX = 20; // 20 * 500ms = 10s

function updateWifiScanHint(text) {
    const el = document.getElementById('wifi-scan-hint');
    if (el) el.textContent = text || '';
}

function stopWifiScanPoll() {
    if (wifiScanPollTimer) {
        clearTimeout(wifiScanPollTimer);
        wifiScanPollTimer = null;
    }
    wifiScanPending = false;
}

function onWifiScan() {
    if (!device || !characteristic) {
        showMessage('请先连接设备', 'error');
        return;
    }
    wifiScanStartRetry = 0;
    const sw = document.getElementById('wifi-enable-switch');
    if (sw && !sw.checked) {
        sw.checked = true;
        sendBleWifiEnable(true).catch(function(err) { console.error(err); });
        updateWifiStatusText('初始化中...');
        updateWifiScanHint('正在开启 WiFi...');
        setTimeout(startWifiScan, 1200);
        return;
    }
    startWifiScan();
}

async function startWifiScan() {
    stopWifiScanPoll();
    wifiScanPending = true;
    wifiScanPollCount = 0;

    const select = document.getElementById('wifi-scan-select');
    if (select) {
        select.style.display = 'none';
        select.innerHTML = '<option value="">选择扫描到的 WiFi</option>';
    }
    updateWifiScanHint('正在扫描附近 WiFi...');

    try {
        await sendBleCmd(BLE_FILM_TRANS_CH_CTRL_WIFI_SCAN_START);
        pollWifiScan();
    } catch (err) {
        stopWifiScanPoll();
        updateWifiScanHint('扫描失败：' + err.message);
    }
}

function pollWifiScan() {
    if (!wifiScanPending) return;
    if (wifiScanPollCount++ >= WIFI_SCAN_POLL_MAX) {
        stopWifiScanPoll();
        updateWifiScanHint('扫描超时，请重试');
        return;
    }
    sendBleCmd(BLE_FILM_TRANS_CH_CTRL_WIFI_SCAN_RESULT).catch(function(err) {
        console.error(err);
    });
    wifiScanPollTimer = setTimeout(pollWifiScan, 500);
}

function handleWifiScanResult(data, cmdLen) {
    if (cmdLen < 2) return;

    const state = data[3];
    const count = data[4];
    if (state === 1) {
        updateWifiScanHint('正在扫描附近 WiFi...');
        return;
    }
    if (state === 3) {
        stopWifiScanPoll();
        updateWifiScanHint('扫描失败，请重试');
        return;
    }
    if (state !== 2) return;

    stopWifiScanPoll();

    const select = document.getElementById('wifi-scan-select');
    if (!select) return;
    select.innerHTML = '<option value="">选择扫描到的 WiFi</option>';

    const end = 3 + cmdLen;
    let offset = 5;
    const decoder = (typeof TextDecoder !== 'undefined') ? new TextDecoder('utf-8') : null;

    for (let i = 0; i < count && offset + 3 <= end; i++) {
        const rssi = data[offset] > 127 ? data[offset] - 256 : data[offset];
        const auth = data[offset + 1];
        const len = data[offset + 2];
        if (offset + 3 + len > end) break;

        const bytes = data.slice(offset + 3, offset + 3 + len);
        let ssid = '';
        if (decoder) {
            ssid = decoder.decode(new Uint8Array(bytes));
        } else {
            ssid = String.fromCharCode.apply(null, bytes);
        }
        offset += 3 + len;
        if (!ssid) continue;

        const option = document.createElement('option');
        option.value = ssid;
        option.dataset.auth = String(auth);
        option.textContent = ssid + ' (' + rssi + ' dBm' + (auth ? '' : ' · 开放') + ')';
        select.appendChild(option);
    }

    if (select.options.length <= 1) {
        select.style.display = 'none';
        updateWifiScanHint('未扫描到 WiFi，请靠近路由器后重试');
    } else {
        select.style.display = '';
        updateWifiScanHint('选择 WiFi 后自动填入 SSID');
    }
}

function onWifiScanSelect() {
    const select = document.getElementById('wifi-scan-select');
    const input = document.getElementById('wifi-ssid-input');
    if (!select || !input) return;

    const ssid = select.value;
    if (!ssid) return;

    input.value = ssid;
    applyWifiSsid();

    const auth = select.selectedOptions && select.selectedOptions[0]
        ? select.selectedOptions[0].dataset.auth
        : '0';
    const password = document.getElementById('wifi-password-input');
    if (auth === '0' && password) {
        password.value = '';
    }
    updateWifiScanHint(auth === '0' ? '已填入开放 WiFi，可直接连接' : '已填入 SSID，请输入密码后连接');
}

function onWifiConnect() {
    sendBleWifiConnect().catch(err => console.error(err));
    updateWifiStatusText('连接中...');
    startWifiStatusPoll();
}

function onWifiDisconnect() {
    stopWifiStatusPoll();
    sendBleWifiDisconnect().catch(err => console.error(err));
    updateWifiStatusText('已断开');
    updateWifiConnectStatus(false);
}

function onWifiClear() {
    stopWifiStatusPoll();
    if (!confirm('确定要清除所有网络配置吗？')) return;
    sendBleWifiClear().catch(err => console.error(err));
    document.getElementById('wifi-ssid-input').value = '';
    document.getElementById('wifi-password-input').value = '';
    document.getElementById('film-api-url-input').value = '';
    document.getElementById('wifi-enable-switch').checked = false;
    updateWifiStatusText('已清除');
    updateWifiConnectStatus(false);
    updateWifiModeButton(false);
    // 如果当前是WiFi轮播模式，改成本地轮播
    var activeBtn = document.querySelector('.mode-button.active');
    if (activeBtn && activeBtn.dataset.mode === 'wifi') {
        setPhotoMode('auto');
    }
}

var wifiStatusPollTimer = null;
var wifiStatusPollCount = 0;
const WIFI_STATUS_POLL_MAX = 60; // 60 * 500ms = 30s 超时

function startWifiStatusPoll() {
    stopWifiStatusPoll();
    wifiStatusPollCount = 0;
    wifiStatusPollTimer = setInterval(function() {
        wifiStatusPollCount++;
        if (wifiStatusPollCount > WIFI_STATUS_POLL_MAX) {
            stopWifiStatusPoll();
            updateWifiStatusText('连接超时');
            updateWifiConnectStatus(false);
            return;
        }
        sendBleWifiConnectGet().catch(function(err) { console.error(err); });
    }, 500);
}

function stopWifiStatusPoll() {
    if (wifiStatusPollTimer) {
        clearInterval(wifiStatusPollTimer);
        wifiStatusPollTimer = null;
    }
}

function updateWifiStatusText(text) {
    const el = document.getElementById('wifi-status-text');
    if (el) el.textContent = text;
}

function updateWifiConnectStatus(connected) {
    const dot = document.getElementById('wifi-status-dot');
    if (dot) {
        dot.className = connected ? 'wifi-status-dot connected' : 'wifi-status-dot';
    }
}

function toggleNetworkSection() {
    const content = document.getElementById('network-content');
    const arrow = document.querySelector('.network-arrow');
    if (content && arrow) {
        const hidden = content.style.display === 'none';
        content.style.display = hidden ? 'block' : 'none';
        arrow.style.transform = hidden ? '' : 'rotate(-90deg)';
    }
}

function expandNetworkSection() {
    const content = document.getElementById('network-content');
    const arrow = document.querySelector('.network-arrow');
    if (content && arrow) {
        content.style.display = 'block';
        arrow.style.transform = '';
    }
}

function collapseNetworkSection() {
    const content = document.getElementById('network-content');
    const arrow = document.querySelector('.network-arrow');
    if (content && arrow) {
        content.style.display = 'none';
        arrow.style.transform = 'rotate(-90deg)';
    }
}

// 连接后初始化查询 WiFi 配置
function queryWifiConfig() {
    sendBleWifiEnableGet().catch(err => console.error(err));
    sendBleWifiSsidGet().catch(err => console.error(err));
    sendBleWifiConnectGet().catch(err => console.error(err));
    sendBleFilmApiUrlGet().catch(err => console.error(err));
    sendBleHeartbeatIntervalGet().catch(err => console.error(err));
}

function escapeFileText(value) {
    return String(value).replace(/[&<>"']/g, function (ch) {
        return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[ch];
    });
}

function updateFileListDisplay(fileList) {
    const fileListEl = document.getElementById('film-file-list');
    if (!fileListEl) return;

    const available = new Set(fileList.map(file => file.filename));
    for (const name of selectedFilmFiles) if (!available.has(name)) selectedFilmFiles.delete(name);

    if (fileList.length === 0) {
        fileListEl.innerHTML = '<div class="empty-state">暂无文件</div>';
        syncFilmFileControls();
        return;
    }

    let html = '';
    fileList.forEach(file => {
        const name = escapeFileText(file.filename);
        html += `<label class="file-item" data-id="${Number(file.id)}">
            <input type="checkbox" class="file-checkbox" data-filename="${name}" aria-label="${name}">
            <span class="file-id">${Number(file.id)}</span>
            <span class="file-name" title="${name}">${name}</span>
        </label>`;
    });
    fileListEl.innerHTML = html;

    fileListEl.querySelectorAll('.file-checkbox').forEach(cb => {
        cb.addEventListener('change', () => {
            if (cb.checked) selectedFilmFiles.add(cb.dataset.filename);
            else selectedFilmFiles.delete(cb.dataset.filename);
            syncFilmFileControls();
        });
    });
    syncFilmFileControls();

    if (window.currentDisplayFileId !== undefined) {
        updateCurrentDisplayId(window.currentDisplayFileId);
    }
}

function syncFilmFileControls(message) {
    const list = window.fileListBuffer || [];
    const connected = !!server?.connected && !!characteristic;
    document.querySelectorAll('#film-file-list .file-checkbox').forEach(cb => {
        cb.checked = selectedFilmFiles.has(cb.dataset.filename);
        cb.disabled = !connected || filmDeleting;
    });
    const all = document.getElementById('film-select-all');
    const remove = document.getElementById('film-delete-files');
    const display = document.getElementById('film-display-file');
    const status = document.getElementById('film-selection-status');
    const count = selectedFilmFiles.size;
    if (all) {
        all.disabled = !connected || filmDeleting || !list.length;
        all.textContent = count && count === list.length ? '取消全选' : '全选';
    }
    if (remove) remove.disabled = !connected || filmDeleting || count === 0;
    if (display) display.disabled = !connected || filmDeleting || count !== 1;
    if (status && (message || !filmDeleting)) {
        status.textContent = message || (count ? '已选 ' + count + ' 张' : '可勾选多张图片批量删除');
    }
}

function toggleAllFilmFiles() {
    if (filmDeleting) return;
    const list = window.fileListBuffer || [];
    if (selectedFilmFiles.size === list.length) selectedFilmFiles.clear();
    else list.forEach(file => selectedFilmFiles.add(file.filename));
    syncFilmFileControls();
}

function updateCurrentDisplayId(id) {
    window.currentDisplayFileId = id;
    document.querySelectorAll('.file-item').forEach(item => {
        const itemId = parseInt(item.dataset.id);
        if (itemId === id) {
            item.classList.add('displaying');
        } else {
            item.classList.remove('displaying');
        }
    });
}

function refreshFileList() {
    if (filmDeleting) return;
    syncFilmFileControls('正在读取文件列表…');
    return sendBleFileList().catch(error => {
        syncFilmFileControls('刷新失败：' + error.message);
        showMessage(error.message, 'error');
    });
}

async function deleteSelectedFiles() {
    if (filmDeleting || !selectedFilmFiles.size) return;
    const epoch = connectionEpoch, names = [...selectedFilmFiles];
    if (!confirm('确定从设备 SD 卡删除选中的 ' + names.length + ' 张图片吗？')) return;
    filmDeleting = true;
    let deleted = 0;
    syncFilmFileControls('正在核对所选图片…');
    const deleteFromList = async (write, checkImagePage) => {
        await checkImagePage();
        let files = await readFilmListSnapshot(write);
        if (!names.every(name => files.some(file => file.filename === name))) {
            window.fileListBuffer = files;
            updateFileListDisplay(files);
            throw new Error('文件列表已变化，请重新选择');
        }
        for (const name of names) {
            const target = files.find(file => file.filename === name);
            if (!target) throw new Error('文件列表已变化，请刷新后重试');
            await checkImagePage();
            await write(BLE_FILM_TRANS_CH_FILE_DELETE, [target.id]);
            await delay(400);
            await checkImagePage();
            files = await readFilmListSnapshot(write);
            if (files.some(file => file.filename === name)) {
                await delay(300);
                await checkImagePage();
                files = await readFilmListSnapshot(write);
            }
            window.fileListBuffer = files;
            updateFileListDisplay(files);
            if (files.some(file => file.filename === name)) {
                throw new Error('未确认删除 ' + name + '，请检查 SD 卡后重试');
            }
            deleted++;
            syncFilmFileControls('已删除 ' + deleted + ' / ' + names.length + ' 张');
        }
    };
    let failure = null;
    try {
        await queueFilmFileTask(async write => {
            if (!isAppDevice() || !window.ArkDevice) {
                return deleteFromList(write, () => {});
            }
            return window.ArkDevice.run('批量删除图片', ctx => deleteFromList(
                (channel, payload = []) => ctx.send(channel, Uint8Array.from(payload)),
                async () => {
                    const page = await ctx.request(0x4C, new Uint8Array());
                    if (page.length !== 1 || page[0] !== 0) {
                        throw new Error('请在设备上打开图片应用后再删除，网页不会自动切换画面');
                    }
                }
            ));
        });
    } catch (error) {
        failure = error;
    } finally {
        if (epoch === connectionEpoch) {
            filmDeleting = false;
            const message = failure
                ? '已确认删除 ' + deleted + ' / ' + names.length + ' 张；' + failure.message
                : '已删除 ' + deleted + ' 张图片';
            syncFilmFileControls(message);
            showMessage(message, failure ? 'error' : 'success');
        } else if (!server?.connected) {
            showMessage('设备已断开，已确认删除 ' + deleted + ' / ' + names.length + ' 张；请重连后刷新', 'error');
        }
    }
}

function selectDisplayFile() {
    if (filmDeleting || selectedFilmFiles.size !== 1) {
        showMessage('请选择一张要显示的图片', 'error');
        return;
    }
    const selected = (window.fileListBuffer || []).find(item => selectedFilmFiles.has(item.filename));
    if (!selected) { showMessage('文件列表已变化，请刷新后重选', 'error'); return; }
    var atomic = false;
    var work;
    if (isAppDevice() && window.ArkDevice) {
        work = window.ArkDevice.run('确认文件显示应用', async function (ctx) {
            var page = await ctx.request(0x4C, new Uint8Array());
            if (page.length !== 1) throw new Error('当前应用响应无效');
            return page[0];
        }).then(function (appId) {
            if (appId === 3) return sendBleFileDisplay(selected.id);
            atomic = true;
            return window.ArkDevice.openImage(selected.filename);
        });
    } else {
        work = sendBleFileDisplay(selected.id);
    }
    return work.then(function () {
        showMessage(atomic ? '目标图片已提交，等待电子纸刷新完成' : '显示命令已发送', 'info');
        setTimeout(() => sendBleFileDisplayGet().catch(error => console.info('显示状态未读取', error.message)), 500);
    }).catch(function (error) { showMessage(error.message, 'error'); });
}

/* ===== GB 游戏 ROM 上传（写入设备 /sdcard/gb，通行证版 Ark，n4r2 / n16r8 均支持）=====
 * 复用通用文件传输（0x03/0x00/0x01/0x02/0x04）；文件名带路径 "gb/xxx.gb"，
 * 固件侧 service_file_save_start_to 会逐级建目录并以显式路径落盘，
 * 不参与图片/动图列表刷新。界面在上层 game-manager.js。 */

/* 按 UTF-8 字节数截断且不切断多字节字符 */
function gbTruncateUtf8(str, maxBytes) {
    if (maxBytes <= 0) return '';
    var bytes = new TextEncoder().encode(str);
    if (bytes.length <= maxBytes) return str;
    var end = maxBytes;
    while (end > 0 && (bytes[end] & 0xC0) === 0x80) end--;
    return new TextDecoder('utf-8').decode(bytes.slice(0, end));
}

function gbSanitizeName(name) {
    var base = String(name || '').replace(/^.*[\\\/]/, '');
    /* 只替换 FAT 文件名非法字符与控制字符，中文等非 ASCII 原样保留
       （固件 FATFS 以 UTF-8 存长文件名，设备列表直接显示中文） */
    base = base.replace(/[\\\/:*?"<>|\x00-\x1f\x7f]/g, '_').trim().replace(/[. ]+$/g, '');
    if (!base) return 'game.gb';
    var m = base.match(/\.(gb|gbc)$/i);
    var ext = m ? m[0] : '.gb';
    var stem = m ? base.slice(0, -ext.length) : base;
    if (!stem) stem = 'game';
    /* 显式路径 "gb/<文件名>" 在 ArkDevice 侧限 63 UTF-8 字节，留给文件名 60 */
    stem = gbTruncateUtf8(stem, 60 - new TextEncoder().encode(ext).length);
    return (stem || 'game') + ext;
}

/* 上传单个 ROM：写入 /sdcard/gb/<文件名>。
 * onProgress 可选：({ name, index, count, sent, total, pct })；不传时退回全局提示。 */
async function gbUploadOne(file, index, total, onProgress) {
    var base = gbSanitizeName(file.name);
    var buf = await file.arrayBuffer();
    var data = new Uint8Array(buf);
    if (data.length === 0) throw new Error(base + ' 是空文件');
    if (data.length > 4 * 1024 * 1024) throw new Error(base + ' 超过 4MB 上限（n4r2 仅支持 1.5MB 以内）');
    var target = 'gb/' + base;
    var tag = total > 1 ? ('(' + (index + 1) + '/' + total + ') ') : '';
    var report = function (sent, all) {
        var pct = all ? Math.round(sent * 100 / all) : 0;
        if (typeof onProgress === 'function')
            onProgress({ name: base, index: index, count: total, sent: sent, total: all, pct: pct });
        else
            showMessage(tag + '上传 ' + base + ' ' + pct + '%', 'info');
    };
    report(0, data.length);
    await transferFilmFile(target, data, report, 'GB 游戏上传');
    return base;
}

/* 批量上传（ForFilm 游戏管理调用），顺序执行，返回实际写入的文件名列表 */
async function gbUploadFiles(files, onProgress) {
    var list = Array.prototype.slice.call(files || []);
    var uploaded = [];
    for (var i = 0; i < list.length; i++) {
        uploaded.push(await gbUploadOne(list[i], i, list.length, onProgress));
    }
    return uploaded;
}
