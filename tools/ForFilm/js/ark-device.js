// Ark 专用 BLE 操作。页面和同源编辑器共用父窗口的这一实例。
(function (root) {
    'use strict';

    var transport = null;
    var active = null;
    var pending = null;
    var writeTail = Promise.resolve();
    /* 本次连接缓存的 0x59 flags；-1 表示尚未查到（断连/重连即失效） */
    var capsFlags = -1;
    var ZLIB_UPLOAD_FLAG = 0x00020000;   // bit17：固件支持 zlib 压缩上传（FILE_LEN 5B 0x5A）
    var WIRE_ZLIB_FLAG = 0x5A;
    function delay(ms) { return new Promise(function (resolve) { setTimeout(resolve, ms); }); }

    function connected() { return !!transport && transport.connected(); }
    function busy() { return !!active; }
    function emit() {
        if (root.dispatchEvent && root.CustomEvent) {
            root.dispatchEvent(new root.CustomEvent('ark-device-state', {
                detail: { connected: connected(), busy: busy(), label: active ? active.label : '' }
            }));
        }
    }
    function failPending(error) {
        if (!pending) return;
        var item = pending;
        pending = null;
        clearTimeout(item.timer);
        item.reject(error);
    }
    function bind(next) {
        failPending(new Error('BLE 连接已变更'));
        transport = next;
        capsFlags = -1;
        emit();
    }
    function disconnected() {
        failPending(new Error('设备已断开'));
        capsFlags = -1;
        if (active) active.controller.abort();
        emit();
    }
    function asBytes(value) {
        if (value == null) return new Uint8Array();
        // 同源 iframe 的 Uint8Array 来自另一 realm，不能用 instanceof 判定。
        if (!ArrayBuffer.isView(value) || value.BYTES_PER_ELEMENT !== 1)
            throw new Error('BLE 数据必须为 Uint8Array');
        return new Uint8Array(value.buffer, value.byteOffset, value.byteLength);
    }
    function frame(channel, payload) {
        payload = asBytes(payload);
        if (!Number.isInteger(channel) || channel < 0 || channel > 255 || payload.length > 244)
            throw new Error('BLE 命令参数无效');
        var bytes = new Uint8Array(payload.length + 4);
        bytes[0] = 0x55; bytes[1] = channel; bytes[2] = payload.length;
        bytes.set(payload, 3);
        var sum = 0;
        for (var i = 0; i < bytes.length - 1; i++) sum += bytes[i];
        bytes[bytes.length - 1] = sum & 255;
        return bytes;
    }
    function valid(bytes) {
        if (!(bytes instanceof Uint8Array) || bytes.length < 4 || bytes[0] !== 0x55 || bytes[2] + 4 !== bytes.length) return false;
        var sum = 0;
        for (var i = 0; i < bytes.length - 1; i++) sum += bytes[i];
        return (sum & 255) === bytes[bytes.length - 1];
    }
    function notification(bytes) {
        if (!pending || !valid(bytes) || bytes[1] !== pending.channel) return false;
        var item = pending;
        pending = null;
        clearTimeout(item.timer);
        item.resolve(bytes.slice(3, -1));
        return true;
    }
    function check(task) {
        if (task.controller.signal.aborted) throw new Error('操作已取消');
        if (!connected()) throw new Error('设备未连接');
    }
    /* 只有大块数据走无响应写；控制命令仍用带响应写，保证可靠与顺序 */
    function bulkChannel(channel) { return channel === 0x02 || channel === 0x11; }
    function bulkReady() {
        return !!(transport && transport.writeBulk && transport.canWriteBulk && transport.canWriteBulk());
    }
    function serialWrite(task, channel, payload) {
        var bytes = frame(channel, payload || new Uint8Array());
        var work = writeTail.catch(function () {}).then(function () {
            check(task);
            if (bulkChannel(channel) && bulkReady()) return transport.writeBulk(bytes);
            return transport.write(bytes);
        });
        writeTail = work.catch(function () {});
        return work;
    }
    async function send(task, channel, payload) {
        if (channel === 0x10 || channel === 0x12) task.otaOpen = true;
        await serialWrite(task, channel, payload);
        check(task);
        if (channel === 0x13) task.otaOpen = false;
    }
    async function request(task, channel, payload, timeoutMs) {
        check(task);
        if (pending) throw new Error('上一条 Ark 查询尚未结束');
        var wait = new Promise(function (resolve, reject) {
            pending = { channel: channel, resolve: resolve, reject: reject, timer: null };
        });
        // 断连可以在 writeValue 仍未返回时拒绝此 Promise；立即附加 rejection handler。
        wait.catch(function () {});
        var item = pending;
        try {
            await serialWrite(task, channel, payload);
            check(task);
            if (pending === item) {
                item.timer = setTimeout(function () { failPending(new Error('设备未响应')); }, timeoutMs || 7000);
            }
            return await wait;
        } catch (error) {
            if (pending === item) failPending(error);
            throw error;
        }
    }
    function u32(value) {
        return new Uint8Array([(value >>> 24) & 255, (value >>> 16) & 255, (value >>> 8) & 255, value & 255]);
    }
    /* 旧固件（特征值/MTU 上限 200）放不下 244B 数据帧，表现为 ATT 0x0D。
       Web Bluetooth 读不到协商 MTU，只能在写失败时按档位缩小分包重发。 */
    function isAttrLengthError(error) {
        return /attribute length|invalid attribute|value length/i.test(String((error && error.message) || error));
    }
    function smallerChunk(chunk) {
        var ladder = [192, 128, 64, 20];
        for (var i = 0; i < ladder.length; i++) if (ladder[i] < chunk) return ladder[i];
        return 0;
    }
    /* 路径按 UTF-8 下发（固件 FATFS API 为 UTF-8，中文长文件名可原样保留），
       仍拒绝控制字符、路径分隔符以外的非法 FAT 字符与 . / .. 段。 */
    function pathBytes(path) {
        if (typeof path !== 'string' || !path || path.length > 63) return null;
        if (/[\\\x00-\x1f\x7f]/.test(path)) return null;
        if (path.split('/').some(function (part) {
            return !part || part === '.' || part === '..' || !part.trim() || /[<>:"|?*]/.test(part);
        })) return null;
        var bytes = new TextEncoder().encode(path);
        return bytes.length > 63 ? null : bytes;
    }
    /* 查询并缓存 0x59 能力位；失败按不支持处理（不缓存，下次重试） */
    async function supportsZlibUpload(task) {
        if (capsFlags >= 0) return (capsFlags & ZLIB_UPLOAD_FLAG) !== 0;
        try {
            var caps = await request(task, 0x59, new Uint8Array(), 2500);
            if (!caps || caps.length !== 5 || caps[0] !== 1) return false;
            capsFlags = (((caps[1] << 24) | (caps[2] << 16) | (caps[3] << 8) | caps[4]) >>> 0);
            return (capsFlags & ZLIB_UPLOAD_FLAG) !== 0;
        } catch (e) {
            return false;
        }
    }
    /* 统一压缩入口：所有经 uploadFile 传的文件（图片/动图/游戏/资源）共用；
       仅当压缩后严格变小才替换，否则原样传输，兼容所有文件类型。 */
    async function maybeCompress(task, bytes) {
        if (bytes.length < 64 || !(await supportsZlibUpload(task))) return null;
        if (typeof root.compressFilmDeflate !== 'function') return null;
        try {
            var compressed = await root.compressFilmDeflate(bytes);
            if (compressed && compressed.length >= 32 && compressed.length < bytes.length) {
                console.log('Ark 上传 zlib 压缩: ' + bytes.length + ' -> ' + compressed.length +
                            ' 字节 (' + Math.round(compressed.length * 100 / bytes.length) + '%)');
                return compressed;
            }
        } catch (e) {
            console.warn('Ark 上传压缩失败，改用原始传输:', e);
        }
        return null;
    }
    function fileLenPayload(length, compressed) {
        if (!compressed) return u32(length);
        var out = new Uint8Array(5);
        out.set(u32(length), 0);
        out[4] = WIRE_ZLIB_FLAG;
        return out;
    }
    async function uploadFile(task, path, bytes, onProgress) {
        bytes = asBytes(bytes);
        var pathUtf8 = pathBytes(path);
        if (!pathUtf8 || !bytes.length)
            throw new Error('文件路径或内容无效');
        var compressed = await maybeCompress(task, bytes);
        if (compressed) bytes = compressed;
        var name = new Uint8Array(pathUtf8.length + 1);
        name.set(pathUtf8);
        task.uploadOpen = true;
        await send(task, 0x03);
        await delay(50);
        await send(task, 0x00, name);
        await delay(50);
        await send(task, 0x01, fileLenPayload(bytes.length, !!compressed));
        await delay(50);
        var chunks = 0;
        /* 无响应写不需要逐包等回执，也就不必用 4ms 延时压速；屏障间隔同时收紧到 16 包，
           避免突发量超过设备的 BLE 消息队列 */
        var bulk = bulkReady();
        var burst = bulk ? 16 : 32;
        /* 包大小跟随蓝牙传输层（Apple 178B / 其它 240B），没有则按旧协议上限 192B */
        var chunk = (transport && transport.bulkChunk) || 192;
        for (var offset = 0; offset < bytes.length; ) {
            var end = Math.min(offset + chunk, bytes.length);
            try {
                await send(task, 0x02, bytes.slice(offset, end));
            } catch (error) {
                check(task);
                /* 该包被链路/设备拒绝，没有写入任何字节；缩小分包后从同一偏移重发 */
                var next = isAttrLengthError(error) ? smallerChunk(chunk) : 0;
                if (!next) throw error;
                chunk = next;
                continue;
            }
            offset = end;
            if (!bulk) await delay(4);
            chunks++;
            if (chunks % burst === 0) await fileBarrier(task);
            if (onProgress) onProgress(offset, bytes.length);
        }
        await send(task, 0x04);
        await delay(50);
        await fileBarrier(task);
        task.uploadOpen = false;
        return { sent: bytes.length, confirmed: false };
    }
    async function fileBarrier(task) {
        var screen = await request(task, 0x42, new Uint8Array(), 15000);
        if (screen.length !== 5) throw new Error('设备处理屏障响应无效');
    }
    async function run(label, operation) {
        if (active) throw new Error('已有 Ark 操作进行中：' + active.label);
        if (!connected()) throw new Error('请先连接 Ark / Ink');
        if (transport.canRun && !transport.canRun()) throw new Error('已有文件传输进行中，请完成或重新连接后再试');
        var task = { label: String(label || 'Ark 操作'), controller: new AbortController(), uploadOpen: false, otaOpen: false };
        active = task;
        emit();
        var ctx = {
            signal: task.controller.signal,
            send: function (ch, data) { return send(task, ch, data); },
            request: function (ch, data, timeout) { return request(task, ch, data, timeout); },
            uploadFile: function (path, data, progress) { return uploadFile(task, path, data, progress); }
        };
        try { return await operation(ctx); }
        finally {
            if (pending) failPending(new Error('操作已结束'));
            if ((task.uploadOpen || task.otaOpen) && transport && transport.disconnect) transport.disconnect();
            active = null;
            emit();
        }
    }
    function cancel() {
        if (!active) return false;
        active.controller.abort();
        failPending(new Error('操作已取消'));
        if (transport && transport.disconnect) transport.disconnect();
        emit();
        return true;
    }
    async function openImage(name) {
        if (typeof name !== 'string' || !name || name === '.' || name === '..' ||
            name.indexOf('/') !== -1 || name.indexOf('\\') !== -1 || name.indexOf('\0') !== -1)
            throw new Error('图片文件名无效，请从设备目录重新选择');
        var encoded = new TextEncoder().encode(name);
        if (encoded.length > 189) throw new Error('图片文件名超过 189 个 UTF-8 字节');
        return run('按文件名打开图片', async function (ctx) {
            var capabilities = await ctx.request(0x59, new Uint8Array());
            if (capabilities.length !== 5 || capabilities[0] !== 1 || (capabilities[4] & 8) === 0)
                throw new Error('此固件不支持按文件名打开图片，请升级设备固件');
            var payload = new Uint8Array(encoded.length + 2);
            payload[0] = 0;
            payload.set(encoded, 1);
            var reply = await ctx.request(0x4B, payload, 45000);
            if (reply.length !== 2 || reply[0] !== 0)
                throw new Error('打开图片响应无效，请重连后重试');
            if (reply[1] === 1) throw new Error('设备不支持本次打开参数，请检查文件名或升级固件');
            if (reply[1] === 2) throw new Error('图片目录中未找到该文件，请刷新后重新选择');
            if (reply[1] === 3) throw new Error('设备正在忙，请等待当前操作结束后重试');
            if (reply[1] !== 0) throw new Error('设备打开图片失败，请重试');
            return { submitted: true, name: name };
        });
    }
    async function reconnect() {
        if (active) throw new Error('操作进行中，不能重连');
        if (!transport || !transport.reconnect) throw new Error('当前浏览器没有已授权 Ark / Ink 设备');
        await transport.reconnect();
        emit();
        return connected();
    }
    root.ArkDevice = { connected: connected, busy: busy, run: run, cancel: cancel,
        reconnect: reconnect, openImage: openImage, bind: bind, disconnected: disconnected, notification: notification };
})(window);
