// 游戏管理界面逻辑测试：用最小 DOM 桩 + 假 ArkFiles/gbUploadFiles 验证
// 打开/列表（dir=4）、删除（0x60 dir=4）、上传后刷新与旧固件参数错误提示。
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

function makeClassList() {
    const set = new Set();
    return {
        add(name) { set.add(name); },
        remove(name) { set.delete(name); },
        contains(name) { return set.has(name); },
        toggle(name, force) {
            if (force === undefined) force = !set.has(name);
            if (force) set.add(name); else set.delete(name);
            return force;
        }
    };
}

function makeElement(id) {
    return {
        id,
        innerHTML: '',
        textContent: '',
        disabled: false,
        hidden: false,
        style: { width: '' },
        classList: makeClassList(),
        listeners: {},
        addEventListener(type, fn) { (this.listeners[type] = this.listeners[type] || []).push(fn); },
        click() { this.clicked = (this.clicked || 0) + 1; },
        value: ''
    };
}

function loadGameManager(overrides) {
    const elements = {};
    const ids = ['game-manager-screen', 'gm-status', 'gm-progress', 'gm-progress-bar',
        'gm-upload-btn', 'gm-refresh', 'gbRomFileInput', 'gm-list'];
    for (const id of ids) elements[id] = makeElement(id);
    elements['gm-progress'].hidden = true;

    const windowListeners = {};
    const documentListeners = {};
    const sandbox = {
        console,
        setTimeout,
        clearTimeout,
        TextEncoder,
        TextDecoder,
        confirm: () => true,
        showMessage: (msg, type) => { sandbox.messages.push([msg, type]); },
        messages: [],
        currentDeviceType: 'FRAMEFILMARK',
        device: { gatt: { connected: true } },
        characteristic: { writeValue: async () => {} },
        document: {
            body: { classList: makeClassList() },
            getElementById: id => elements[id] || null,
            addEventListener: (type, fn) => { (documentListeners[type] = documentListeners[type] || []).push(fn); }
        },
        body: { classList: makeClassList() },
        ArkDevice: { busy: () => false },
        ArkFiles: {
            DIR_GB: 4,
            list: async (ctx, dir) => { sandbox.calls.push(['list', dir]); return overrides.list ? overrides.list(dir) : ['魂斗罗.gb', 'contra.gbc']; },
            remove: async (ctx, dir, name) => { sandbox.calls.push(['remove', dir, name]); if (overrides.remove) return overrides.remove(dir, name); },
            run: async (label, fn) => fn({})
        },
        gbUploadFiles: async (files, onProgress) => {
            const names = files.map(f => f.name);
            if (onProgress) onProgress({ name: names[0], index: 0, count: names.length, sent: 1, total: 2, pct: 50 });
            if (overrides.upload) return overrides.upload(names, onProgress);
            sandbox.calls.push(['upload', ...names]);
            return names;
        },
        calls: []
    };
    sandbox.window = sandbox;
    sandbox.addEventListener = (type, fn) => { (windowListeners[type] = windowListeners[type] || []).push(fn); };
    vm.createContext(sandbox);
    const src = fs.readFileSync(path.join(__dirname, '..', 'js', 'game-manager.js'), 'utf8');
    vm.runInContext(src, sandbox, { filename: 'game-manager.js' });
    return { sandbox, elements, documentListeners };
}

const tick = () => new Promise(resolve => setTimeout(resolve, 0));

test('打开游戏管理读取 /sdcard/gb（dir=4）并渲染列表', async () => {
    const { sandbox, elements } = loadGameManager({});
    sandbox.openGameManager();
    await tick();
    assert.equal(elements['game-manager-screen'].classList.contains('show'), true);
    assert.deepEqual(sandbox.calls[0], ['list', 4]);
    assert.match(elements['gm-list'].innerHTML, /魂斗罗\.gb/);
    assert.match(elements['gm-list'].innerHTML, /contra\.gbc/);
    assert.match(elements['gm-status'].textContent, /共 2 个游戏/);
    assert.equal(elements['gm-status'].classList.contains('is-error'), false);
});

test('删除游戏走 0x60 同款 remove(dir=4, name) 并从列表移除', async () => {
    const { sandbox, elements } = loadGameManager({});
    sandbox.openGameManager();
    await tick();
    await sandbox.gmDelete(1);
    assert.deepEqual(sandbox.calls[1], ['remove', 4, 'contra.gbc']);
    assert.doesNotMatch(elements['gm-list'].innerHTML, /contra\.gbc/);
    assert.match(elements['gm-list'].innerHTML, /魂斗罗\.gb/);
    assert.match(elements['gm-status'].textContent, /已删除 contra\.gbc/);
});

test('上传游戏接入管理界面：进度更新、完成后刷新列表', async () => {
    let uploadedNames = [];
    const { sandbox, elements } = loadGameManager({
        list: () => uploadedNames.length ? uploadedNames : ['旧游戏.gb'],
        upload: (names) => {
            uploadedNames = ['新游戏.gb'];
            sandbox.calls.push(['upload', ...names]);
            assert.match(elements['gm-status'].textContent, /正在上传 新游戏\.gb 50%/);
            return names;
        }
    });
    sandbox.openGameManager();
    await tick();
    await sandbox.gmHandleFiles([{ name: '新游戏.gb' }]);
    assert.deepEqual(sandbox.calls[1], ['upload', '新游戏.gb']);
    assert.deepEqual(sandbox.calls[2], ['list', 4]);
    assert.match(elements['gm-list'].innerHTML, /新游戏\.gb/);
    assert.match(elements['gm-status'].textContent, /共 1 个游戏/);
    assert.equal(elements['gbRomFileInput'].value, '');
});

test('旧固件不支持 dir=4 时提示升级固件', async () => {
    const { sandbox, elements } = loadGameManager({
        list: () => { throw new Error('读取目录失败：参数错误'); }
    });
    sandbox.openGameManager();
    await tick();
    assert.match(elements['gm-status'].textContent, /当前固件不支持游戏管理，请升级 Ark 固件/);
    assert.equal(elements['gm-status'].classList.contains('is-error'), true);
    assert.equal(elements['gm-list'].innerHTML.includes('设备里还没有游戏'), false);
});

test('非 Ark 或未连接时不能打开', () => {
    const { sandbox, elements } = loadGameManager({});
    sandbox.currentDeviceType = 'PRO';
    sandbox.openGameManager();
    assert.equal(elements['game-manager-screen'].classList.contains('show'), false);
    assert.match(sandbox.messages.at(-1)[0], /仅通行证版/);

    sandbox.currentDeviceType = 'FRAMEFILMARK';
    sandbox.device.gatt.connected = false;
    sandbox.openGameManager();
    assert.equal(elements['game-manager-screen'].classList.contains('show'), false);
    assert.match(sandbox.messages.at(-1)[0], /请先连接设备/);
});
