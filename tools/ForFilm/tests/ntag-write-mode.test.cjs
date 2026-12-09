const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const vm = require('node:vm');

const source = fs.readFileSync(path.join(__dirname, '../js/nfc-wallet.js'), 'utf8');

function record(id, kind, flags) {
    return [id, kind, 7, 0, 0x44, 0, 4, 1, 2, 3, 4, 5, 6, flags, 0];
}

function setup() {
    const events = {};
    const requests = [];
    const list = {
        innerHTML: '',
        addEventListener(type, handler) { events[type] = handler; }
    };
    const toast = { textContent: '', classList: { add() {}, remove() {}, toggle() {} } };
    const document = {
        getElementById(id) { return { 'wallet-list': list, 'wallet-toast': toast }[id]; },
        createElement() { return {}; },
        querySelector() { return null; },
        addEventListener(type, handler) { events[type] = handler; }
    };
    const device = {
        supported: true,
        firstFlags: 3,
        reply: ([, id, mode]) => {
            if (id === 8) device.firstFlags = (device.firstFlags & 1) | (mode << 1);
            return Uint8Array.of(0, id, mode);
        },
        listReply: () => Uint8Array.of(0, 3, 0, 0, 3,
            ...record(8, 1, device.firstFlags), ...record(20, 3, 4), ...record(22, 4, 0)),
        connected: () => true,
        run: (label, runOperation) => runOperation({
            request: async (channel, payload) => {
                const bytes = Array.from(payload);
                requests.push([channel, bytes]);
                if (channel === 0x59) return Uint8Array.of(1, 0, device.supported ? 2 : 0, 0, 0x80);
                if (bytes[0] === 0x07) return device.reply(bytes);
                assert.deepEqual(bytes, [0, 0]);
                return device.listReply();
            }
        })
    };
    const window = { ArkDevice: device };
    vm.runInNewContext(source, { window, document, TextDecoder, setTimeout: () => 0 });
    events.DOMContentLoaded();

    function change(id, mode) {
        const select = {
            value: String(mode),
            dataset: { walletWriteMode: String(id) },
            matches: () => true
        };
        events.change({ target: select });
        return select;
    }

    return { list, toast, device, wallet: window.NfcWallet, requests, change };
}

const settled = () => new Promise(setImmediate);

test('only capable NTAG rows expose independently decoded modes', async () => {
    const { list, device, wallet } = setup();
    await wallet.refresh();
    assert.match(list.innerHTML, /data-wallet-write-mode="8">[^<]*<option value="0">只读<\/option><option value="1" selected>临时可写/);
    assert.match(list.innerHTML, /data-wallet-write-mode="20">.*?<option value="2" selected>持久可写/);
    assert.doesNotMatch(list.innerHTML, /data-wallet-write-mode="22"/);
    device.supported = false;
    wallet.setCapabilities(null);
    assert.equal(list.innerHTML, '');
    await wallet.refresh();
    assert.match(list.innerHTML, /data-wallet-select="8"/);
    assert.doesNotMatch(list.innerHTML, /data-wallet-write-mode/);
});

test('only a matching device acknowledgement commits a mode change', async () => {
    const { change, wallet, requests, toast, device, list } = setup();
    await wallet.refresh();
    const first = change(8, 0);
    const other = change(20, 2);
    assert.equal(first.value, '1');
    assert.equal(first.disabled, true);
    await settled();
    assert.deepEqual(requests.at(-1), [0x66, [0x07, 8, 0]]);
    assert.equal(first.value, '0');
    assert.equal(first.disabled, false);
    assert.equal(other.value, '2');
    assert.match(toast.textContent, /已设为只读/);
    await wallet.refresh();
    assert.match(list.innerHTML, /data-wallet-write-mode="8"><option value="0" selected>只读/);
    assert.match(list.innerHTML, /data-wallet-write-mode="20">.*?<option value="2" selected>持久可写/);

    device.reply = () => Uint8Array.of(0, 8, 1);
    const mismatch = change(20, 1);
    await settled();
    assert.equal(mismatch.value, '2');
    assert.match(toast.textContent, /与请求不一致/);
    assert.deepEqual(requests.at(-1), [0x66, [0, 0]]);

    device.reply = () => Uint8Array.of(6);
    const failure = change(20, 0);
    await settled();
    assert.equal(failure.value, '2');
    assert.match(toast.textContent, /SAVE FAIL/);
    assert.deepEqual(requests.at(-1), [0x66, [0x07, 20, 0]]);

    device.supported = false;
    const unsupported = change(20, 0);
    await settled();
    assert.equal(unsupported.value, '2');
    assert.deepEqual(requests.at(-1), [0x59, []]);
    assert.match(toast.textContent, /不支持设置/);
});

test('an emulation failure reports whether the requested setting was saved', async () => {
    const { change, wallet, list, toast, device } = setup();
    await wallet.refresh();
    device.reply = () => Uint8Array.of(7);
    change(8, 0);
    await settled();
    assert.match(toast.textContent, /NFC 模拟启动失败，设备当前模式为临时可写/);

    device.reply = () => {
        device.firstFlags = 1;
        return Uint8Array.of(7);
    };
    change(8, 0);
    await settled();
    assert.match(list.innerHTML, /data-wallet-write-mode="8"><option value="0" selected>只读/);
    assert.match(list.innerHTML, /data-wallet-write-mode="20">.*?<option value="2" selected>持久可写/);
    assert.match(toast.textContent, /写入模式已保存为只读，NFC 模拟启动失败/);
});

test('a lost acknowledgement can be confirmed by the list but a late ACK is never read as a list', async () => {
    const { change, wallet, list, toast, device } = setup();
    await wallet.refresh();
    device.reply = () => {
        device.firstFlags = 5;
        throw new Error('设备未响应');
    };
    change(8, 2);
    await settled();
    assert.match(list.innerHTML, /data-wallet-write-mode="8">.*?<option value="2" selected>持久可写/);
    assert.match(toast.textContent, /已从设备确认写入模式为持久可写/);

    device.listReply = () => Uint8Array.of(0, 8, 0);
    change(8, 0);
    await settled();
    assert.match(list.innerHTML, /data-wallet-write-mode="8"><option value="3" selected/);
    assert.match(toast.textContent, /未能读回写入模式/);
});

test('changing connections discards an outstanding acknowledgement', async () => {
    const { change, wallet, list, toast, device } = setup();
    await wallet.refresh();
    let acknowledge;
    device.reply = () => new Promise(resolve => { acknowledge = resolve; });
    const select = change(8, 2);
    await settled();
    wallet.setCapabilities(null);
    acknowledge(Uint8Array.of(0, 8, 2));
    await settled();
    assert.equal(list.innerHTML, '');
    assert.equal(select.value, '1');
    assert.equal(toast.textContent, '');
});

test('read-back from a previous connection cannot overwrite the new wallet', async () => {
    const { change, wallet, list, toast, device } = setup();
    await wallet.refresh();
    let finishRead;
    device.reply = () => Uint8Array.of(7);
    device.listReply = () => new Promise(resolve => { finishRead = resolve; });
    change(8, 2);
    await settled();

    wallet.setCapabilities(null);
    device.listReply = () => Uint8Array.of(0, 1, 0, 0, 1, ...record(11, 2, 1));
    await wallet.refresh();
    finishRead(Uint8Array.of(0, 1, 0, 0, 1, ...record(8, 1, 5)));
    await settled();
    assert.match(list.innerHTML, /data-wallet-write-mode="11"/);
    assert.doesNotMatch(list.innerHTML, /data-wallet-write-mode="8"/);
    assert.equal(toast.textContent, '');
});
