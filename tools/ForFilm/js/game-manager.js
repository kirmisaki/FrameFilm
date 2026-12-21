// 全屏游戏管理（设备 /sdcard/gb 下的 .gb / .gbc）
//
// 遥控卡片点「游戏管理」进入遮挡层：顶部状态与刷新/退出，中间上传入口与进度，
// 下方列出设备里的游戏并可逐个删除。上传复用 bluetooth.js 的 gbUploadFiles
// （写入 gb/<文件名>），列表/删除复用 ArkFiles 的 0x5B dir=4 与 0x60。
// 独立界面与游戏手柄同风格，适配 Ark 主题与手机竖屏。

var gmState = {
    open: false,
    games: [],
    op: null,          // null | 'list' | 'upload' | 'delete'
    loaded: false,
    connected: false
};

function gmEscape(s) {
    return String(s == null ? '' : s).replace(/[&<>"]/g, function (c) {
        return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c];
    });
}

function gmConnected() {
    return !!(typeof device !== 'undefined' && device && device.gatt && device.gatt.connected && characteristic);
}

function gmSetStatus(text, error) {
    var el = document.getElementById('gm-status');
    if (!el) return;
    el.textContent = text;
    el.classList.toggle('is-error', !!error);
}

function gmSetProgress(pct) {
    var wrap = document.getElementById('gm-progress');
    var bar = document.getElementById('gm-progress-bar');
    if (!wrap || !bar) return;
    if (pct == null) {
        wrap.hidden = true;
        bar.style.width = '0%';
        return;
    }
    wrap.hidden = false;
    bar.style.width = Math.max(0, Math.min(100, pct)) + '%';
}

function gmRender() {
    var list = document.getElementById('gm-list');
    if (!list) return;
    var busy = !!gmState.op;
    var blocked = busy || !gmState.connected;
    var uploadBtn = document.getElementById('gm-upload-btn');
    var refreshBtn = document.getElementById('gm-refresh');
    if (uploadBtn) uploadBtn.disabled = blocked;
    if (refreshBtn) refreshBtn.disabled = blocked;

    if (gmState.op === 'list') {
        list.innerHTML = '<p class="gm-empty">正在读取游戏列表…</p>';
        return;
    }
    if (!gmState.games.length) {
        var title = gmState.loaded ? '设备里还没有游戏' : '尚未读取游戏列表';
        var hint = gmState.loaded
            ? '点击上方「上传游戏」选择 .gb / .gbc 文件，上传后会在设备「游戏」里出现。'
            : (gmState.connected ? '点击右上角「刷新」重新读取。' : '请先连接设备。');
        list.innerHTML = '<div class="gm-empty">' +
            '<p class="gm-empty__title">' + title + '</p>' +
            '<p class="gm-empty__hint">' + hint + '</p>' +
            '</div>';
        return;
    }

    var html = '<div class="gm-rows">';
    for (var i = 0; i < gmState.games.length; i++) {
        var name = gmState.games[i];
        var m = String(name).match(/\.(gb|gbc)$/i);
        var tag = m ? m[1].toUpperCase() : 'GB';
        html += '<div class="gm-row">' +
            '<div class="gm-row__body">' +
            '<div class="gm-row__name">' + gmEscape(name) + '</div>' +
            '<div class="gm-row__meta">/sdcard/gb · ' + tag + '</div>' +
            '</div>' +
            '<button type="button" class="gm-row__del" data-gm-delete="' + i + '"' +
            (busy ? ' disabled' : '') + '>删除</button>' +
            '</div>';
    }
    html += '</div>';
    list.innerHTML = html;
}

async function gmFetchList() {
    return await ArkFiles.run('读取游戏列表', function (ctx) {
        return ArkFiles.list(ctx, ArkFiles.DIR_GB);
    });
}

function gmLimitMessage(message) {
    if (/参数错误/.test(message)) return '当前固件不支持游戏管理，请升级 Ark 固件';
    return message;
}

async function gmRefresh() {
    if (gmState.op) return;
    if (!gmConnected()) {
        gmState.connected = false;
        gmSetStatus('设备已断开，请重新连接', true);
        gmRender();
        return;
    }
    gmState.op = 'list';
    gmSetStatus('正在读取游戏列表…');
    gmRender();
    try {
        var names = await gmFetchList();
        gmState.games = names || [];
        gmState.loaded = true;
        gmState.op = null;
        gmRender();
        gmSetStatus('共 ' + gmState.games.length + ' 个游戏 · /sdcard/gb');
    } catch (e) {
        var message = e && e.message ? e.message : String(e);
        gmState.op = null;
        gmRender();
        gmSetStatus('读取失败：' + gmLimitMessage(message), true);
    }
}

function refreshGameManager() {
    if (gmState.op) return;
    gmRefresh();
}

async function gmDelete(index) {
    var name = gmState.games[index];
    if (!name || gmState.op) return;
    if (!gmConnected()) {
        gmState.connected = false;
        gmSetStatus('设备已断开，请重新连接', true);
        gmRender();
        return;
    }
    if (!window.confirm('从设备删除游戏 ' + name + '？\n删除后设备「游戏」里将不再显示该游戏。')) return;

    gmState.op = 'delete';
    gmSetStatus('正在删除 ' + name + '…');
    gmRender();
    try {
        await ArkFiles.run('删除游戏', function (ctx) {
            return ArkFiles.remove(ctx, ArkFiles.DIR_GB, name);
        });
        gmState.games.splice(index, 1);
        gmState.op = null;
        gmRender();
        gmSetStatus('已删除 ' + name + ' · 剩余 ' + gmState.games.length + ' 个');
    } catch (e) {
        var message = e && e.message ? e.message : String(e);
        gmState.op = null;
        gmRender();
        gmSetStatus('删除失败：' + gmLimitMessage(message), true);
    }
}

function triggerGameUpload() {
    if (gmState.op) return;
    if (!gmConnected()) {
        gmState.connected = false;
        gmSetStatus('设备已断开，请重新连接', true);
        gmRender();
        return;
    }
    var input = document.getElementById('gbRomFileInput');
    if (!input) return;
    if (typeof gbUploadFiles !== 'function') {
        gmSetStatus('上传模块未加载', true);
        return;
    }
    input.click();
}

async function gmHandleFiles(files) {
    if (!files || !files.length || gmState.op) return;
    if (!gmConnected()) {
        gmState.connected = false;
        gmSetStatus('设备已断开，请重新连接', true);
        gmRender();
        return;
    }
    var list = Array.prototype.slice.call(files);
    gmState.op = 'upload';
    gmRender();
    gmSetProgress(0);
    gmSetStatus('准备上传 ' + list.length + ' 个游戏…');
    try {
        var uploaded = await gbUploadFiles(list, function (p) {
            var tag = p.count > 1 ? ('(' + (p.index + 1) + '/' + p.count + ') ') : '';
            gmSetStatus('正在上传 ' + tag + p.name + ' ' + p.pct + '%');
            gmSetProgress(p.pct);
        });
        gmState.op = null;
        gmSetProgress(null);
        showMessage('已上传 ' + uploaded.length + ' 个游戏', 'success');
        await gmRefresh();
    } catch (e) {
        var message = e && e.message ? e.message : String(e);
        gmState.op = null;
        gmSetProgress(null);
        gmRender();
        /* 批量上传中途失败时前面的文件可能已经落盘：静默重读一次列表，但仍保留错误提示 */
        if (gmConnected() && !(window.ArkDevice && window.ArkDevice.busy())) {
            try {
                gmState.games = await gmFetchList();
                gmState.loaded = true;
                gmRender();
            } catch (ignore) { /* 列表重读失败不覆盖上传错误 */ }
        }
        gmSetStatus('上传失败：' + message, true);
    } finally {
        var input = document.getElementById('gbRomFileInput');
        if (input) input.value = '';
    }
}

function openGameManager() {
    if (typeof currentDeviceType !== 'undefined' && currentDeviceType !== 'FRAMEFILMARK' && currentDeviceType !== 'FRAMEFILMINK') {
        showMessage('游戏管理仅通行证版（Ark / Ink）支持', 'warning');
        return;
    }
    if (!gmConnected()) {
        showMessage('请先连接设备', 'error');
        return;
    }
    var screen = document.getElementById('game-manager-screen');
    if (!screen) return;

    gmState.open = true;
    gmState.connected = true;
    gmState.games = [];
    gmState.loaded = false;
    gmState.op = null;
    screen.classList.add('show');
    document.body.classList.add('gm-locked');
    gmSetProgress(null);
    gmRender();
    gmRefresh();
}

function closeGameManager() {
    var screen = document.getElementById('game-manager-screen');
    if (!screen || !gmState.open) return;
    if (gmState.op) {
        showMessage('正在处理游戏操作，请等待完成', 'warning');
        return;
    }
    gmState.open = false;
    screen.classList.remove('show');
    document.body.classList.remove('gm-locked');
    gmSetProgress(null);
}

function gmSyncConnection() {
    var now = gmConnected();
    if (now === gmState.connected) return;
    gmState.connected = now;
    if (!gmState.open) return;
    if (!now) {
        gmSetStatus('设备已断开，请重新连接', true);
        gmRender();
        return;
    }
    if (!gmState.op && !(window.ArkDevice && window.ArkDevice.busy())) gmRefresh();
}

function initGameManager() {
    var screen = document.getElementById('game-manager-screen');
    if (!screen) return;

    var input = document.getElementById('gbRomFileInput');
    if (input) {
        input.addEventListener('change', function (ev) {
            var files = ev.target && ev.target.files;
            gmHandleFiles(files);
        });
    }

    var list = document.getElementById('gm-list');
    if (list) {
        list.addEventListener('click', function (ev) {
            var btn = ev.target.closest ? ev.target.closest('button[data-gm-delete]') : null;
            if (!btn || btn.disabled) return;
            var index = parseInt(btn.getAttribute('data-gm-delete'), 10);
            if (index >= 0 && index < gmState.games.length) gmDelete(index);
        });
    }

    window.addEventListener('ark-device-state', gmSyncConnection);
    document.addEventListener('keydown', function (e) {
        if (e.key === 'Escape' && gmState.open) closeGameManager();
    });

    gmState.connected = gmConnected();
}

window.addEventListener('DOMContentLoaded', initGameManager);
