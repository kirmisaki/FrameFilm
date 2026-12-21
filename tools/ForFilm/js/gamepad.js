// 全屏游戏手柄（0x75 GAMEPAD_INPUT）
//
// 遥控卡片点「游戏手柄」进入遮挡层：左侧方向键、右侧 A/B、顶部 L/R、底部 SELECT/START/退出游戏。
// 本文件只负责界面与按压状态，封包与发送在 bluetooth.js（sendGamepadState）。
// 位图约定与固件一致：bit0 A / bit1 B / bit2 Select / bit3 Start / bit4 Right /
// bit5 Left / bit6 Up / bit7 Down / bit8 R / bit9 L，1 = 按下。
// bit10 是本项目扩展的「退出游戏」：不是 GB 按键，设备收到边沿就停模拟器回列表页。

var GP_BIT = {
    A: 0x001, B: 0x002, SELECT: 0x004, START: 0x008,
    RIGHT: 0x010, LEFT: 0x020, UP: 0x040, DOWN: 0x080,
    R: 0x100, L: 0x200,
    EXIT: 0x400
};

var GP_KEEPALIVE_MS = 400;    // 按住期间重发整帧：丢包自愈，也向设备证明仍在按
var GP_DPAD_DEADZONE = 0.26;  // 方向键中心死区（按半径比例）

var gpState = {
    open: false,
    mask: 0,
    pointers: {},       // pointerId -> 位图
    dpadPointer: null,  // 正在方向键上滑动的手指
    keepAlive: null,
    orient: 'landscape',
    orientManual: false, // 本次打开里用户手动切过布局后，不再跟随旋转
    rotate: false,       // 整块手柄是否被转了 90°
    rotateDir: null      // 'cw' / 'ccw'
};

function gpHasPointer(id) {
    return Object.prototype.hasOwnProperty.call(gpState.pointers, id);
}

function gpDpadBits(el, event) {
    var rect = el.getBoundingClientRect();
    if (!rect.width || !rect.height) return 0;
    var dx = (event.clientX - (rect.left + rect.width / 2)) / (rect.width / 2);
    var dy = (event.clientY - (rect.top + rect.height / 2)) / (rect.height / 2);
    /* 整块手柄被 CSS 旋转过时，getBoundingClientRect 给的是屏幕方向，
       这里按反向旋转把指针方向换回手柄自己的坐标，否则上下左右会错位 */
    if (gpState.rotate) {
        var sx = dx;
        if (gpState.rotateDir === 'cw') { dx = dy; dy = -sx; }
        else { dx = -dy; dy = sx; }
    }
    var bits = 0;
    if (dx <= -GP_DPAD_DEADZONE) bits |= GP_BIT.LEFT;
    else if (dx >= GP_DPAD_DEADZONE) bits |= GP_BIT.RIGHT;
    if (dy <= -GP_DPAD_DEADZONE) bits |= GP_BIT.UP;
    else if (dy >= GP_DPAD_DEADZONE) bits |= GP_BIT.DOWN;
    return bits;
}

function gpPaint() {
    var nodes = document.querySelectorAll('#gamepad-screen [data-gp-bit]');
    for (var i = 0; i < nodes.length; i++) {
        var bit = parseInt(nodes[i].getAttribute('data-gp-bit'), 10) || 0;
        nodes[i].classList.toggle('is-active', !!(gpState.mask & bit));
    }
}

function gpStopKeepAlive() {
    if (!gpState.keepAlive) return;
    clearInterval(gpState.keepAlive);
    gpState.keepAlive = null;
}

function gpSyncKeepAlive() {
    if (gpState.mask) {
        if (!gpState.keepAlive) {
            gpState.keepAlive = setInterval(function() {
                if (!gpState.open || !gpState.mask) {
                    gpStopKeepAlive();
                    return;
                }
                sendGamepadState(gpState.mask);
            }, GP_KEEPALIVE_MS);
        }
    } else {
        gpStopKeepAlive();
    }
}

// 汇总所有手指的位图后下发；同一包内可同时按下多个键（例如方向斜按 + A）
function gpApply() {
    var mask = 0;
    for (var id in gpState.pointers) {
        if (gpHasPointer(id)) mask |= gpState.pointers[id];
    }
    gpState.mask = mask & 0x7FF;
    gpPaint();
    gpSyncKeepAlive();
    sendGamepadState(gpState.mask);
}

// 页面被切走 / 失焦时松开全部，避免设备端按键卡在按下状态
function gpReleaseAll() {
    if (!gpState.open || !gpState.mask) return;
    gpState.pointers = {};
    gpState.dpadPointer = null;
    gpApply();
}

function gpBindKey(el) {
    var bit = parseInt(el.getAttribute('data-gp-bit'), 10) || 0;
    if (!bit) return;

    el.addEventListener('pointerdown', function(e) {
        e.preventDefault();
        try { el.setPointerCapture(e.pointerId); } catch (err) { /* 老浏览器无捕获也能靠 pointerup 收尾 */ }
        gpState.pointers[e.pointerId] = bit;
        gpApply();
    });

    function release(e) {
        if (!gpHasPointer(e.pointerId)) return;
        delete gpState.pointers[e.pointerId];
        gpApply();
    }
    el.addEventListener('pointerup', release);
    el.addEventListener('pointercancel', release);
    el.addEventListener('lostpointercapture', release);
}

// 方向键整体接管指针：按坐标算方向，手指滑动可连续换向，斜按同时上报两个方向
function gpBindDpad(el) {
    el.addEventListener('pointerdown', function(e) {
        e.preventDefault();
        try { el.setPointerCapture(e.pointerId); } catch (err) { /* 同上 */ }
        gpState.dpadPointer = e.pointerId;
        gpDpadMove(el, e);
    });

    el.addEventListener('pointermove', function(e) {
        if (gpState.dpadPointer !== e.pointerId) return;
        e.preventDefault();
        gpDpadMove(el, e);
    });

    function release(e) {
        if (gpState.dpadPointer !== e.pointerId) return;
        gpState.dpadPointer = null;
        delete gpState.pointers[e.pointerId];
        gpApply();
    }
    el.addEventListener('pointerup', release);
    el.addEventListener('pointercancel', release);
    el.addEventListener('lostpointercapture', release);
}

function gpDpadMove(el, event) {
    var bits = gpDpadBits(el, event);
    if (bits) gpState.pointers[event.pointerId] = bits;
    else delete gpState.pointers[event.pointerId];
    gpApply();
}

// ==================== 横竖屏布局 ====================
// 布局与手机真实方向解耦：默认按视口长宽比选，点顶栏按钮可强制切换；
// 本次打开里手动切过之后，旋转手机不再覆盖用户选择。
// 所选布局与屏幕方向不一致时整块手柄用 CSS 转 90°，
// 竖持手机也能看到/操作横屏手柄（把手机转过来后旋转自动消失）。

function gpViewportOrient() {
    return (window.innerHeight > window.innerWidth) ? 'portrait' : 'landscape';
}

// 旋转后 vw/vh 仍按真实视口取值，尺寸只能按“内容框”换算后以 px 下发
function gpApplySizes(screen) {
    var vw = window.innerWidth;
    var vh = window.innerHeight;
    var w = gpState.rotate ? vh : vw;
    var h = gpState.rotate ? vw : vh;
    var dpad, face;
    if (gpState.orient === 'portrait') {
        dpad = Math.min(w * 0.44, h * 0.30, 260);
        face = Math.min(w * 0.38, h * 0.26, 200);
    } else {
        dpad = Math.min(w * 0.40, h * 0.52, 240);
        face = Math.min(w * 0.32, h * 0.44, 190);
    }
    /* 内容高度吃紧时先收起底部提示行，把空间让给方向键 */
    screen.classList.toggle('gp-compact', h < 430);
    screen.style.setProperty('--gp-dpad', Math.round(dpad) + 'px');
    screen.style.setProperty('--gp-face', Math.round(face) + 'px');

    /* 方向键与 A/B 所在行是弹性高度，矮横屏下按视口比例算出来的尺寸会顶出这一行、
       压到上面的 L/R。这里再用舞台的实际可用高度收紧一次（只在手柄展开时可量）。 */
    var stage = screen.querySelector('.gp-stage');
    if (!stage || !gpState.open) return;
    var avail = stage.clientHeight;
    if (avail < 80) return;   // 视口矮到放不下时不再硬压，保持可点尺寸
    var fit = Math.max(0, avail - 2);
    if (dpad > fit) screen.style.setProperty('--gp-dpad', Math.round(fit) + 'px');
    if (face > fit) screen.style.setProperty('--gp-face', Math.round(fit) + 'px');
}

function gpApplyOrient(mode) {
    var screen = document.getElementById('gamepad-screen');
    if (!screen || !mode) return;
    gpState.orient = mode;

    var portrait = mode === 'portrait';
    var viewportPortrait = gpViewportOrient() === 'portrait';
    var rotate = portrait !== viewportPortrait;
    gpState.rotate = rotate;
    gpState.rotateDir = rotate ? (viewportPortrait ? 'cw' : 'ccw') : null;

    screen.classList.toggle('gp-portrait', portrait);
    screen.classList.toggle('gp-landscape', !portrait);
    screen.classList.toggle('gp-rotate', gpState.rotateDir === 'cw');
    screen.classList.toggle('gp-rotate-rev', gpState.rotateDir === 'ccw');

    gpApplySizes(screen);

    var btn = document.getElementById('gamepad-orient');
    if (btn) btn.textContent = portrait ? '竖屏' : '横屏';
}

function toggleGamepadOrientation() {
    gpState.orientManual = true;
    gpApplyOrient(gpState.orient === 'portrait' ? 'landscape' : 'portrait');
}

function openGamepad() {
    if (typeof currentDeviceType !== 'undefined' && currentDeviceType !== 'FRAMEFILMARK' && currentDeviceType !== 'FRAMEFILMINK') {
        showMessage('全屏手柄仅通行证版（Ark / Ink）支持', 'warning');
        return;
    }
    if (!device || !device.gatt || !device.gatt.connected || !characteristic) {
        showMessage('请先连接设备', 'error');
        return;
    }
    var screen = document.getElementById('gamepad-screen');
    if (!screen) return;

    gpState.open = true;
    gpState.pointers = {};
    gpState.dpadPointer = null;
    gpState.orientManual = false;
    screen.classList.add('show');
    document.body.classList.add('gp-locked');
    /* 先显示再算布局：gpApplySizes 要读舞台的实际可用高度 */
    gpApplyOrient(gpViewportOrient());
    gpApply();   // 顺带发一帧 0x0000，清掉设备侧可能残留的按下状态
}

function closeGamepad() {
    var screen = document.getElementById('gamepad-screen');
    if (!screen || !gpState.open) return;
    gpState.open = false;
    gpState.pointers = {};
    gpState.dpadPointer = null;
    gpStopKeepAlive();
    screen.classList.remove('show');
    document.body.classList.remove('gp-locked');
    gpState.mask = 0;
    gpPaint();
    sendGamepadState(0);
}

function initGamepad() {
    var screen = document.getElementById('gamepad-screen');
    if (!screen) return;

    /* 手柄按钮长按会触发系统菜单 / 选中文字，统一禁掉 */
    screen.addEventListener('contextmenu', function(e) { e.preventDefault(); });

    var keys = screen.querySelectorAll('[data-gp-bit].gp-key');
    for (var i = 0; i < keys.length; i++) gpBindKey(keys[i]);

    var dpad = document.getElementById('gamepad-dpad');
    if (dpad) gpBindDpad(dpad);

    window.addEventListener('blur', gpReleaseAll);
    /* 旋转手机：重算布局与尺寸。用户手动选过布局就保持该选择（只更新旋转与尺寸），
       否则跟随视口方向 */
    window.addEventListener('resize', function() {
        if (!gpState.open) return;
        gpApplyOrient(gpState.orientManual ? gpState.orient : gpViewportOrient());
    });
    document.addEventListener('visibilitychange', function() {
        if (document.hidden) gpReleaseAll();
    });
    document.addEventListener('keydown', function(e) {
        if (e.key === 'Escape' && gpState.open) closeGamepad();
    });

    gpPaint();
}
