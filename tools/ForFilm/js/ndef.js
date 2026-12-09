/* NFC Forum message encoding and Type 2 Tag layout for the wallet. */
(function (root) {
    'use strict';

    var TAGS = {
        1: { image: 180, cc: 0x12 },
        2: { image: 540, cc: 0x3E },
        3: { image: 924, cc: 0x6D }
    };
    var encoder = new TextEncoder();
    var URI_PREFIXES = ['http://www.', 'https://www.', 'http://', 'https://'];
    var BACKUP_FORMAT = 'framefilm-ark-ntag';
    var maxBackupBytes = 4096;

    function singleRecord(type, payload) {
        var short = payload.length < 256;
        var prefix = short ? 4 : 7;
        var message = new Uint8Array(prefix + payload.length);
        message[0] = short ? 0xD1 : 0xC1;
        message[1] = 1;
        if (short) message[2] = payload.length;
        else new DataView(message.buffer).setUint32(2, payload.length);
        message[prefix - 1] = type;
        message.set(payload, prefix);
        return message;
    }

    function textMessage(text) {
        var utf8 = encoder.encode(text);
        var payload = new Uint8Array(3 + utf8.length);
        payload.set([2, 0x65, 0x6E]); // UTF-8, language "en".
        payload.set(utf8, 3);
        return singleRecord(0x54, payload);
    }

    function uriMessage(value) {
        var url;
        try {
            if (!/^https?:\/\//i.test(value.trim())) throw new Error();
            url = new URL(value.trim());
        } catch (error) {
            throw new Error('请输入完整的 HTTP 或 HTTPS 网址');
        }
        var index = URI_PREFIXES.findIndex(function (prefix) { return url.href.startsWith(prefix); });
        var suffix = encoder.encode(url.href.slice(URI_PREFIXES[index].length));
        var payload = new Uint8Array(1 + suffix.length);
        payload[0] = index + 1;
        payload.set(suffix, 1);
        return singleRecord(0x55, payload);
    }

    function validMessage(message) {
        var pos = 0;
        var chunk = false;
        var first = true;
        var view = new DataView(message.buffer, message.byteOffset, message.byteLength);
        while (pos < message.length) {
            if (message.length - pos < 3) return false;
            var header = message[pos++];
            var typeLength = message[pos++];
            var end = (header & 0x40) !== 0;
            var continues = (header & 0x20) !== 0;
            var short = (header & 0x10) !== 0;
            var hasId = (header & 0x08) !== 0;
            var tnf = header & 7;
            if (((header & 0x80) !== 0) !== first || (continues && end) || tnf === 7) return false;
            if (chunk !== (tnf === 6) || (chunk && hasId)) return false;
            if (message.length - pos < (short ? 1 : 4) + (hasId ? 1 : 0)) return false;

            var payloadLength = short ? message[pos] : view.getUint32(pos);
            pos += short ? 1 : 4;
            var idLength = hasId ? message[pos++] : 0;
            if (tnf === 0 && (typeLength || idLength || payloadLength || continues)) return false;
            if (tnf >= 5 && typeLength) return false;
            if (tnf >= 1 && tnf <= 4 && !typeLength) return false;

            var length = typeLength + idLength + payloadLength;
            if (length > message.length - pos) return false;
            pos += length;
            if (end) return pos === message.length;
            first = false;
            chunk = continues;
        }
        return false;
    }

    function layout(kind, length) {
        var tag = TAGS[kind];
        if (!tag) throw new Error('未知的 NTAG 类型');
        var capacity = tag.cc * 8;
        var tlvLength = length < 255 ? 2 : 4;
        var required = tlvLength + length;
        return {
            capacity: capacity,
            tlvLength: tlvLength,
            required: required,
            overflow: Math.max(0, required - capacity)
        };
    }

    function pageImage(kind, uid, message) {
        var tag = TAGS[kind];
        var space = layout(kind, message.length);
        if (space.overflow) throw new Error('NDEF 内容超过卡片容量 ' + space.overflow + ' 字节');
        if (uid.length !== 7) throw new Error('UID 需要 7 字节');

        var image = new Uint8Array(tag.image);
        image.set(uid.subarray(0, 3));
        // Match the raw-upload BCC check in the initial Ark wallet firmware.
        image[3] = 0x88 ^ uid[0] ^ uid[1] ^ uid[2] ^ uid[3];
        image.set(uid.subarray(3), 4);
        image[8] = uid[3] ^ uid[4] ^ uid[5] ^ uid[6];
        image.set([0xE1, 0x10, tag.cc, 0x00], 12);
        var start = 16 + space.tlvLength;
        if (space.tlvLength === 2) image.set([3, message.length], 16);
        else image.set([3, 0xFF, message.length >> 8, message.length & 0xFF], 16);
        image.set(message, start);
        var end = start + message.length;
        if (end < 16 + space.capacity) image[end] = 0xFE;
        return image;
    }

    function validateBackup(name, kind, mode, message) {
        if (typeof name !== 'string' || !name.trim() || name.includes('\0') ||
            encoder.encode(name).length > 23) {
            throw new Error('备份卡名需要 1–23 个 UTF-8 字节');
        }
        if (!Number.isInteger(kind) || !TAGS[kind] || !Number.isInteger(mode) || mode < 0 || mode > 2) {
            throw new Error('备份中的 NTAG 型号或写入模式无效');
        }
        if (!validMessage(message) || layout(kind, message.length).overflow) {
            throw new Error('备份中的 NDEF 消息无效或超出所选型号容量');
        }
    }

    function encodeBackup(name, kind, mode, message) {
        validateBackup(name, kind, mode, message);
        var ndef = btoa(String.fromCharCode(...message));
        return JSON.stringify({ format: BACKUP_FORMAT, version: 1, name: name, kind: kind, mode: mode, ndef: ndef }, null, 2) + '\n';
    }

    function decodeBackup(bytes) {
        if (bytes.length > maxBackupBytes) throw new Error('Ark 备份文件超过 4 KiB');
        var data;
        try {
            data = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(bytes));
        } catch (e) {
            throw new Error('Ark 备份文件格式无效');
        }
        if (!data || data.format !== BACKUP_FORMAT || data.version !== 1 || typeof data.ndef !== 'string') {
            throw new Error('Ark 备份格式或版本不受支持');
        }
        var message;
        try {
            message = Uint8Array.from(atob(data.ndef), function (ch) { return ch.charCodeAt(0); });
        } catch (e) {
            throw new Error('备份中的 Base64 数据无效');
        }
        validateBackup(data.name, data.kind, data.mode, message);
        return { name: data.name, kind: data.kind, mode: data.mode, message: message };
    }

    var api = { textMessage: textMessage, uriMessage: uriMessage, validMessage: validMessage,
        layout: layout, pageImage: pageImage, maxMessageBytes: 868,
        encodeBackup: encodeBackup, decodeBackup: decodeBackup, maxBackupBytes: maxBackupBytes };
    if (typeof module !== 'undefined' && module.exports) module.exports = api;
    else root.WalletNdef = api;
})(typeof window === 'undefined' ? globalThis : window);
