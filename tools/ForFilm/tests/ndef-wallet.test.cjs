const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const vm = require('node:vm');
const { crc32 } = require('node:zlib');
const ndef = require('../js/ndef.js');

const script = fs.readFileSync(path.join(__dirname, '../js/nfc-wallet.js'), 'utf8');
const uid = Uint8Array.of(4, 17, 34, 51, 68, 85, 102);
const otherUid = Uint8Array.of(4, 0, 1, 2, 3, 4, 5);
const settled = () => new Promise(setImmediate);

function fakeElement(value = '') {
    return {
        value, files: [], innerHTML: '', textContent: '', events: {},
        classList: { add() {}, toggle() {}, remove() {} },
        addEventListener(event, callback) { this.events[event] = callback; },
        emit(event, data) { return this.events[event](data); }
    };
}

function setup(supportsNdef = true) {
    const fields = Object.fromEntries([
        ['kind', '2'], ['uid', Buffer.from(uid).toString('hex')], ['name', '卡片'],
        ['content-kind', 'text'], ['ndef', '示例'], ['uri', 'https://www.example.com/x'],
        ['create'], ['connection'], ['capacity'], ['toast'], ['list'],
        ['ndef-file'], ['text-field'], ['uri-field'], ['file-field'], ['backup-file'], ['backup-field'],
        ['create-identity'], ['create-name'], ['create-cover'],
        ['ndef-edit-dialog'], ['ndef-edit-target'], ['ndef-edit-format'], ['ndef-edit-text'],
        ['ndef-edit-uri'], ['ndef-edit-file'], ['ndef-edit-text-field'], ['ndef-edit-uri-field'],
        ['ndef-edit-file-field'], ['ndef-edit-status'], ['ndef-edit-save'], ['ndef-edit-cancel']
    ].map(([name, value]) => ['wallet-' + name, fakeElement(value)]));
    const editDialog = fields['wallet-ndef-edit-dialog'];
    editDialog.showModal = () => { editDialog.open = true; };
    editDialog.close = () => { editDialog.open = false; };
    const messages = {
        0: ndef.textMessage('x'.repeat(420)),
        1: ndef.uriMessage('https://www.example.org/session')
    };
    const requests = [];
    const downloads = [];
    const events = {};
    const device = {
        caps: supportsNdef ? 6 : 2,
        begin: null,
        listReply: () => Uint8Array.of(0, 2, 0, 0, 2,
            8, 2, 7, 0, 0x44, 0, ...otherUid, 0, 0,
            20, 1, 7, 0, 0x44, 0, ...otherUid, 0, 0),
        getReply: (id) => {
            const name = new TextEncoder().encode('旅行卡');
            return Uint8Array.of(0,id,2,7,0,0x44,0,...otherUid,2,name.length,...name,2,28,0,0);
        },
        dataReply(frame) {
            const received = (frame[0] << 8) + frame[1] + frame.length - 2;
            return Uint8Array.of(0, received >> 8, received & 0xFF);
        },
        commitReply() {
            if (device.begin[1] === 5) return Uint8Array.of(0, device.begin[2], 2, 0, 7, ...device.begin.slice(3, 10));
            const incoming = device.begin.slice(6, 13);
            const isExisting = device.begin[0] === 2 && incoming.every((byte, index) => byte === otherUid[index]);
            return Uint8Array.of(0, isExisting ? 8 : 23, isExisting ? 2 : 3, 0, 7, ...incoming);
        },
        exportReply(id, source, offset) {
            const message = messages[source];
            const header = Buffer.alloc(11);
            header[1] = id;
            header[2] = source;
            header.writeUInt16BE(offset, 3);
            header.writeUInt16BE(message.length, 5);
            header.writeUInt32BE(crc32(message), 7);
            return Buffer.concat([header, message.subarray(offset, offset + 176)]);
        },
        connected: () => true,
        run: (label, execute) => execute({
            request: async (channel, payload) => {
                const frame = Array.from(payload);
                requests.push([channel, frame]);
                if (channel === 0x59) return Uint8Array.of(1, 0, device.caps, 0, 0x80);
                if (channel === 0x63) {
                    device.begin = frame;
                    return Uint8Array.of(0, 0, 180);
                }
                if (channel === 0x64) return device.dataReply(frame);
                if (channel === 0x65) return device.commitReply();
                assert.equal(channel, 0x66);
                if (frame[0] === 0x03) return device.getReply(frame[1]);
                if (frame[0] === 0x08) {
                    assert.equal(frame.length, 5);
                    return device.exportReply(frame[1], frame[2], (frame[3] << 8) | frame[4]);
                }
                assert.deepEqual(frame, [0, 0]);
                return device.listReply();
            }
        })
    };
    const document = {
        getElementById: id => fields[id],
        body: { appendChild() {} },
        createElement: tag => tag === 'a' ? {
            remove() {},
            click() { downloads.push({ filename: this.download, blob: this.href }); }
        } : {},
        querySelector: () => null,
        addEventListener(type, listener) { events[type] = listener; }
    };
    const url = { createObjectURL: blob => blob };
    const window = { ArkDevice: device, WalletNdef: ndef };
    const math = Object.create(Math);
    let randomByte = 0;
    math.random = () => (++randomByte % 256) / 256;
    vm.runInNewContext(script, {
        window, document, TextEncoder, TextDecoder, URL: url, Blob, Math: math, setTimeout() {}
    });
    events.DOMContentLoaded();

    function choose(format) {
        fields['wallet-content-kind'].value = format;
        fields['wallet-content-kind'].emit('input');
    }

    function clickExport(id, source) {
        const button = { dataset: { walletExport: String(id), source: String(source) } };
        fields['wallet-list'].emit('click', { target: { closest: () => button } });
    }

    function clickBackup(id) {
        const button = { dataset: { walletBackup: String(id) } };
        fields['wallet-list'].emit('click', { target: { closest: () => button } });
    }

    function create() {
        return fields['wallet-create'].emit('click');
    }

    function clickEdit(id) {
        const button = { dataset: { walletEditNdef: String(id) } };
        fields['wallet-list'].emit('click', { target: { closest: () => button } });
    }

    return { requests, downloads, fields, device, messages, choose, clickExport, clickBackup, clickEdit, create, wallet: window.NfcWallet };
}

test('editing saved NDEF requires wallet, NDEF and edit capabilities and uploads to the given slot', async () => {
    const { requests, fields, device, wallet, clickEdit } = setup();
    const list = fields['wallet-list'];
    const dialog = fields['wallet-ndef-edit-dialog'];
    for (const caps of [6, 0x10]) {
        device.caps = caps;
        await wallet.refresh();
        assert.doesNotMatch(list.innerHTML, /data-wallet-edit-ndef/);
        clickEdit(20);
        assert.ok(!dialog.open);
    }
    device.caps = 0x14;
    await wallet.refresh();
    assert.match(list.innerHTML, /data-wallet-edit-ndef="20"/);
    clickEdit(20);
    assert.ok(dialog.open);
    assert.match(fields['wallet-ndef-edit-target'].textContent, /NTAG213 · 04000102030405/);
    const save = fields['wallet-ndef-edit-save'];
    assert.ok(save.disabled);
    const text = fields['wallet-ndef-edit-text'];
    text.value = '新的普通文本';
    text.emit('input');
    assert.equal(save.disabled, false);
    await save.emit('click');
    const message = ndef.textMessage(text.value);
    const begin = Buffer.from(device.begin);
    assert.deepEqual([...begin.subarray(0, 10)], [1, 5, 20, ...otherUid]);
    assert.equal(begin.length, 16);
    assert.equal(begin.readUInt16BE(10), message.length);
    assert.equal(begin.readUInt32BE(12), crc32(message));
    assert.deepEqual(requests.filter(([channel]) => [0x63, 0x64, 0x65, 0x67].includes(channel)),
        [[0x63, [...begin]], [0x64, [0, 0, ...message]], [0x65, []]]);
    assert.match(fields['wallet-toast'].textContent, /存档 NDEF 已替换/);
    assert.equal(dialog.open, false);
});

test('NDEF edit preserves the target for retries and distinguishes a saved commit with simulation failure', async () => {
    const { requests, fields, device, wallet, clickEdit } = setup();
    device.caps = 0x14;
    await wallet.refresh();
    clickEdit(8);
    const format = fields['wallet-ndef-edit-format'];
    format.value = 'file';
    format.emit('input');
    const file = fields['wallet-ndef-edit-file'];
    const message = ndef.textMessage('a'.repeat(320));
    file.files = [{ size: message.length, arrayBuffer: async () => message.buffer }];
    await file.emit('change');
    const save = fields['wallet-ndef-edit-save'];
    const commit = device.commitReply;
    device.commitReply = () => {
        const wrong = commit();
        wrong[1] = 20;
        return wrong;
    };
    await save.emit('click');
    assert.match(fields['wallet-ndef-edit-status'].textContent, /无法确认替换结果/);
    const first = device.begin;
    device.commitReply = () => Uint8Array.of(7);
    await save.emit('click');
    assert.deepEqual(device.begin, first);
    const data = requests.filter(([channel]) => channel === 0x64).map(([, frame]) => frame);
    assert.deepEqual(data.map(frame => frame[1]), [0, 180, 0, 180]);
    assert.deepEqual(Uint8Array.from(data.slice(0, 2).flatMap(frame => frame.slice(2))), message);
    assert.match(fields['wallet-toast'].textContent, /存档 NDEF 已保存，NFC 模拟重启失败/);
    assert.equal(fields['wallet-ndef-edit-dialog'].open, false);
});

test('Ark backup round-trips name, model, mode and message and rejects incompatible files', () => {
    const bytes = ndef.textMessage('中'.repeat(286));
    const json = ndef.encodeBackup('旅行卡', 3, 2, bytes);
    assert.deepEqual(ndef.decodeBackup(Buffer.from(json)), { name: '旅行卡', kind: 3, mode: 2, message: bytes });
    for (const field of [{ kind: 1 }, { name: '越'.repeat(8) }, { mode: 3 }, { version: 2 }, { ndef: '?' }]) {
        const bad = { ...JSON.parse(json), ...field };
        assert.throws(() => ndef.decodeBackup(Buffer.from(JSON.stringify(bad))), /备份/);
    }
    assert.throws(() => ndef.decodeBackup(Buffer.alloc(4097)), /4 KiB/);
});

test('backup uses fresh stored metadata and the stored message and restores with a new UID in one commit', async () => {
    const app = setup();
    app.device.caps = 14;
    await app.wallet.refresh();
    assert.match(app.fields['wallet-list'].innerHTML, /data-wallet-backup="8"/);
    app.clickBackup(8);
    await settled();
    assert.equal(app.downloads[0].filename, '旅行卡-8.arkntag');
    const blob = app.downloads[0].blob;
    const data = ndef.decodeBackup(new Uint8Array(await blob.arrayBuffer()));
    assert.deepEqual(data, { name: '旅行卡', kind: 2, mode: 1, message: app.messages[0] });
    assert.ok(app.requests.filter(([, frame]) => frame[0] === 8).every(([, frame]) => frame[2] === 0));

    const input = app.fields['wallet-backup-file'];
    app.choose('backup');
    input.files = [{ size: blob.size, arrayBuffer: () => blob.arrayBuffer() }];
    await input.emit('change');
    assert.match(app.fields['wallet-capacity'].textContent, /旅行卡.*NTAG215.*临时可写/);
    const originalCommit = app.device.commitReply;
    app.device.commitReply = () => { throw new Error('丢失提交回执'); };
    await app.create();
    assert.match(app.fields['wallet-toast'].textContent, /重试同一张卡/);
    const first = app.device.begin.slice(6, 13);
    assert.notDeepEqual(first, [...uid]);
    assert.notDeepEqual(first, [...otherUid]);
    app.device.commitReply = originalCommit;
    await app.create();
    assert.equal(app.fields['wallet-uid'].value, Buffer.from(uid).toString('hex'));
    assert.deepEqual(app.device.begin.slice(0, 6), [2, 4, 7, 0, 0x44, 0]);
    assert.deepEqual(app.device.begin.slice(6, 13), first);
    const chunks = app.requests.filter(([channel]) => channel === 0x64).slice(-3);
    assert.deepEqual(Buffer.concat(chunks.map(([, frame]) => Buffer.from(frame.slice(2)))),
        Buffer.concat([Buffer.from([1]), Buffer.from(data.message)]));
});

test('backup rejects stale metadata and restore waits for a capable device', async () => {
    const app = setup();
    app.device.caps = 14;
    const oldReply = app.device.getReply;
    let reads = 0;
    app.device.getReply = (id) => {
        const frame = oldReply(id);
        if (++reads === 2) frame[14] = 4;
        return frame;
    };
    await app.wallet.refresh();
    app.clickBackup(8);
    await settled();
    assert.equal(app.downloads.length, 0);
    assert.match(app.fields['wallet-toast'].textContent, /资料已变化/);
    app.device.caps = 6;
    await app.wallet.refresh();
    assert.doesNotMatch(app.fields['wallet-list'].innerHTML, /data-wallet-backup/);
    app.choose('backup');
    await app.create();
    assert.match(app.fields['wallet-toast'].textContent, /升级固件/);
    assert.equal(app.requests.some(([channel]) => channel === 0x63), false);
});

test('NDEF text and URI use the correct UTF-8 and short/long wire layouts', () => {
    assert.deepEqual([...ndef.textMessage('例')], [0xD1, 1, 6, 0x54, 2, 0x65, 0x6E, 0xE4, 0xBE, 0x8B]);
    assert.deepEqual([...ndef.textMessage('x'.repeat(252)).subarray(0, 4)], [0xD1, 1, 255, 0x54]);
    assert.deepEqual([...ndef.textMessage('x'.repeat(253)).subarray(0, 7)], [0xC1, 1, 0, 0, 1, 0, 0x54]);
    const urls = ['http://www.example.com/x', 'https://www.example.com/x', 'http://example.com/x', 'https://example.com/x'];
    urls.forEach((url, index) => {
        const message = ndef.uriMessage(url);
        assert.deepEqual([...message.subarray(0, 5)], [0xD1, 1, 14, 0x55, index + 1]);
        assert.equal(new TextDecoder().decode(message.subarray(5)), 'example.com/x');
    });
    assert.throws(() => ndef.uriMessage('ftp://example.com'), /HTTP/);
    assert.throws(() => ndef.uriMessage('https://'), /HTTP/);
});

test('the legacy page layout enforces CC capacity, wraps TLV lengths and omits a full-area terminator', () => {
    const samples = [[1, 180, 0x12, 135], [2, 540, 0x3E, 482], [3, 924, 0x6D, 858]];
    for (const [kind, imageLength, cc, maxText] of samples) {
        const message = ndef.textMessage('x'.repeat(maxText));
        const image = ndef.pageImage(kind, uid, message);
        const header = message.length < 255 ? [3, message.length] : [3, 0xFF, message.length >> 8, message.length & 0xFF];
        const bcc = 0x88 ^ uid[0] ^ uid[1] ^ uid[2] ^ uid[3];
        assert.equal(image.length, imageLength);
        assert.deepEqual([...image.subarray(0, 16)], [4, 17, 34, bcc, 51, 68, 85, 102, 68, 0, 0, 0, 0xE1, 0x10, cc, 0]);
        assert.deepEqual([...image.subarray(16, 16 + header.length)], header);
        assert.deepEqual(image.subarray(16 + header.length, 16 + 8 * cc), message);
        assert.equal(image[16 + 8 * cc], 0);
        assert.throws(() => ndef.pageImage(kind, uid, ndef.textMessage('x'.repeat(maxText + 1))), /超过.*1 字节/);
    }
    const compact = ndef.textMessage('x'.repeat(247));
    const extended = ndef.textMessage('x'.repeat(248));
    assert.deepEqual([...ndef.pageImage(2, uid, compact).subarray(16, 18)], [3, 254]);
    assert.deepEqual([...ndef.pageImage(2, uid, extended).subarray(16, 20)], [3, 255, 0, 255]);
    assert.equal(ndef.pageImage(2, uid, extended)[20 + extended.length], 0xFE);
});

test('only complete standard NDEF messages are accepted, including multi-record and chunked messages', () => {
    const multi = Uint8Array.of(0x91, 1, 1, 0x54, 0, 0x51, 1, 1, 0x55, 0);
    const chunked = Uint8Array.of(0xB1, 1, 1, 0x54, 0, 0x56, 0, 1, 0);
    assert.equal(ndef.validMessage(multi), true);
    assert.equal(ndef.validMessage(chunked), true);
    assert.equal(ndef.validMessage(Uint8Array.of(0xD0, 0, 0)), true);
    assert.equal(ndef.validMessage(multi.subarray(0, -1)), false);
    assert.equal(ndef.validMessage(Uint8Array.of(3, multi.length, ...multi, 0xFE)), false);
    assert.equal(ndef.validMessage(Uint8Array.of(...multi, 0)), false);
    assert.equal(ndef.validMessage(ndef.pageImage(2, uid, multi)), false);
});

test('creation uploads raw pages on old firmware and the untouched .ndef message on capable firmware', async () => {
    for (const supported of [false, true]) {
        const { requests, fields, choose, create } = setup(supported);
        const bytes = ndef.uriMessage('https://www.example.com/x');
        if (supported) {
            choose('file');
            fields['wallet-ndef-file'].files = [{ size: bytes.length, arrayBuffer: async () => bytes.buffer }];
            await fields['wallet-ndef-file'].emit('change');
        } else {
            choose('uri');
        }
        await create();
        const begin = requests.find(([channel]) => channel === 0x63)[1];
        assert.deepEqual(begin.slice(0, 6), [2, supported ? 3 : 0, 7, 0, 0x44, 0]);
        assert.deepEqual(begin.slice(6, 13), [...uid]);
        assert.equal(new TextDecoder().decode(Uint8Array.from(begin.slice(14, 14 + begin[13]))), '卡片');
        const expected = supported ? bytes : ndef.pageImage(2, uid, bytes);
        assert.equal(Buffer.from(begin).readUInt16BE(14 + begin[13]), expected.length);
        assert.equal(Buffer.from(begin).readUInt32BE(16 + begin[13]), crc32(expected));
        const data = requests.filter(([channel]) => channel === 0x64).map(([, frame]) => frame);
        data.forEach((frame, index) => assert.equal(Buffer.from(frame).readUInt16BE(0), index * 180));
        assert.deepEqual(Uint8Array.from(data.flatMap(frame => frame.slice(2))), expected);
        assert.match(fields['wallet-toast'].textContent, /写入成功/);
    }
});

test('creation refuses invalid imports and actual capacity overflow without writing', async () => {
    const { requests, fields, choose, create } = setup();
    fields['wallet-kind'].value = '1';
    fields['wallet-ndef'].value = 'x'.repeat(134);
    fields['wallet-ndef'].emit('input');
    assert.match(fields['wallet-capacity'].textContent, /需 143 \/ 144 字节，剩余 1/);
    fields['wallet-ndef'].value += 'x';
    fields['wallet-ndef'].emit('input');
    assert.match(fields['wallet-capacity'].textContent, /需 144 \/ 144 字节，剩余 0/);
    fields['wallet-ndef'].value += 'x';
    fields['wallet-ndef'].emit('input');
    assert.match(fields['wallet-capacity'].textContent, /超出 1 字节/);
    await create();

    choose('file');
    fields['wallet-ndef-file'].files = [{ size: 3, arrayBuffer: async () => Uint8Array.of(3, 0, 0xFE).buffer }];
    await fields['wallet-ndef-file'].emit('change');
    assert.match(fields['wallet-capacity'].textContent, /不是完整的二进制 NDEF/);
    await create();
    assert.equal(requests.some(([channel]) => channel === 0x63), false);
});

test('a manually specified UID still updates the existing card and can be retried after a lost commit ACK', async () => {
    for (const supported of [false, true]) {
        const { requests, fields, device, create } = setup(supported);
        fields['wallet-uid'].value = Buffer.from(otherUid).toString('hex');
        device.listReply = () => Uint8Array.of(1);
        const commit = device.commitReply;
        const committedIds = [];
        device.commitReply = () => {
            const response = commit();
            committedIds.push(response[1]);
            if (committedIds.length === 1) throw new Error('设备未响应');
            return response;
        };

        await create();
        assert.match(fields['wallet-toast'].textContent, /设备未响应/);
        await create();
        assert.match(fields['wallet-toast'].textContent, /写入成功/);
        assert.equal(fields['wallet-uid'].value, Buffer.from(otherUid).toString('hex'));

        const uploads = requests.filter(([channel]) => channel === 0x63).map(([, frame]) => frame.slice(0, 13));
        assert.equal(uploads.length, 2);
        assert.deepEqual(uploads[0], uploads[1]);
        assert.deepEqual(committedIds, [8, 8]);
        assert.equal(requests[1][0], 0x63);
    }
});

test('a blank UID retries the same card after a lost commit ACK and then permits a fresh card', async () => {
    const { requests, fields, device, create } = setup();
    const uidInput = fields['wallet-uid'];
    uidInput.value = '';
    const stored = new Map();
    device.commitReply = () => {
        const bytes = device.begin.slice(6, 13);
        const identity = Buffer.from(bytes).toString('hex').toUpperCase();
        const first = stored.size === 0;
        if (!stored.has(identity)) stored.set(identity, stored.size + 23);
        if (first) throw new Error('设备未响应');
        return Uint8Array.of(0, stored.get(identity), stored.size, 0, 7, ...bytes);
    };

    await create();
    assert.equal(stored.size, 1);
    assert.equal(uidInput.value, [...stored.keys()][0]);
    assert.match(fields['wallet-toast'].textContent, /已保留本次 UID/);
    await create();
    assert.equal(stored.size, 1);
    assert.equal(uidInput.value, '');
    assert.match(fields['wallet-toast'].textContent, /写入成功/);
    await create();
    assert.equal(stored.size, 2);
    const begins = requests.filter(([channel]) => channel === 0x63).map(([, frame]) => frame.slice(6, 13));
    assert.deepEqual(begins[1], begins[0]);
    assert.notDeepEqual(begins[2], begins[0]);
});

test('a generated retry UID belongs to the connection that attempted the commit', async () => {
    const { device, fields, create, wallet } = setup();
    const uidInput = fields['wallet-uid'];
    uidInput.value = '';
    device.commitReply = () => { throw new Error('设备未响应'); };
    await create();
    assert.match(uidInput.value, /^[0-9A-F]{14}$/);
    wallet.setCapabilities(null);
    assert.equal(uidInput.value, '');

    let rejectOldCommit;
    device.commitReply = () => new Promise((resolve, reject) => { rejectOldCommit = reject; });
    const pending = create();
    await settled();
    wallet.setCapabilities(null);
    rejectOldCommit(new Error('设备已断开'));
    await pending;
    assert.equal(uidInput.value, '');
});

test('creation rejects a stale data offset or a commit without the matching UID and nonzero ID', async () => {
    const { requests, fields, device, create } = setup(false);
    const data = device.dataReply;
    device.dataReply = () => Uint8Array.of(0, 0, 1);
    await create();
    assert.match(fields['wallet-toast'].textContent, /数据长度与本次上传不符/);
    assert.equal(requests.some(([channel]) => channel === 0x65), false);

    device.dataReply = data;
    device.commitReply = () => Uint8Array.of(0, 8, 2, 0, 7, ...otherUid);
    await create();
    assert.match(fields['wallet-toast'].textContent, /卡片编号或 UID 无法确认/);

    device.commitReply = () => Uint8Array.of(0, 0, 2, 0, 7, ...uid);
    await create();
    assert.match(fields['wallet-toast'].textContent, /卡片编号或 UID 无法确认/);
    assert.equal(requests.some(([channel]) => channel === 0x67), false);
});

test('capability and selected card gate exports, which download only the verified source bytes', async () => {
    const { device, requests, downloads, fields, clickExport, wallet, messages } = setup(false);
    await wallet.refresh();
    assert.doesNotMatch(fields['wallet-list'].innerHTML, /data-wallet-export/);
    clickExport(8, 0);
    assert.equal(requests.some(([channel, frame]) => channel === 0x66 && frame[0] === 8), false);

    device.caps = 6;
    await wallet.refresh();
    assert.match(fields['wallet-list'].innerHTML, /data-wallet-export="8" data-source="1"/);
    assert.doesNotMatch(fields['wallet-list'].innerHTML, /data-wallet-export="20" data-source="1"/);
    clickExport(20, 1);
    clickExport(8, 0);
    await settled();
    clickExport(8, 1);
    await settled();

    assert.deepEqual(requests.filter(([channel, frame]) => channel === 0x66 && frame[0] === 8).map(([, frame]) => frame),
        [[8, 8, 0, 0, 0], [8, 8, 0, 0, 176], [8, 8, 0, 1, 96], [8, 8, 1, 0, 0]]);
    assert.match(downloads[0].filename, /-8\.ndef$/);
    assert.match(downloads[1].filename, /-8-session\.ndef$/);
    for (const [source, download] of downloads.entries()) {
        assert.deepEqual(new Uint8Array(await download.blob.arrayBuffer()), messages[source]);
    }
});

test('export rejects changing metadata, corrupt bytes, firmware failures and stale responses', async () => {
    const { device, downloads, fields, clickExport, wallet } = setup();
    await wallet.refresh();
    const reply = device.exportReply;
    device.exportReply = (id, source, offset) => {
        const part = reply(id, source, offset);
        if (offset) part[7] ^= 1;
        return part;
    };
    clickExport(8, 0);
    await settled();
    assert.match(fields['wallet-toast'].textContent, /内容发生变化/);

    device.exportReply = (id, source, offset) => {
        const part = reply(id, source, offset);
        part[12] ^= 1;
        return part;
    };
    clickExport(8, 1);
    await settled();
    assert.match(fields['wallet-toast'].textContent, /校验失败/);

    device.exportReply = () => Uint8Array.of(10);
    clickExport(8, 1);
    await settled();
    assert.match(fields['wallet-toast'].textContent, /没有活动模拟会话/);

    let unblock;
    device.exportReply = () => new Promise(resolve => { unblock = resolve; });
    clickExport(8, 1);
    await settled();
    wallet.setCapabilities(null);
    unblock(reply(8, 1, 0));
    await settled();
    assert.equal(downloads.length, 0);
    assert.equal(fields['wallet-list'].innerHTML, '');
});
