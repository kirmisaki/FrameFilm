/* ForFilm · NFC 卡包（仅 Ark n16r8）
 * 协议：0x63~0x65 建卡，0x66 管理，0x67~0x69 封面。
 */
(function () {
    'use strict';

    var CH_CARD_BEGIN = 0x63;
    var CH_CARD_DATA = 0x64;
    var CH_CARD_COMMIT = 0x65;
    var CH_WALLET_CTRL = 0x66;
    var CH_COVER_BEGIN = 0x67;
    var CH_COVER_DATA = 0x68;
    var CH_COVER_COMMIT = 0x69;
    var WALLET_EMU_FAIL = 7;
    var NDEF_CHUNK = 176;
    var CHUNK = 180;
    var COVER_W = 440;
    var COVER_H = 200;
    var COVER_PAYLOAD = COVER_W * COVER_H / 8;

    var m_cards = [];
    var m_current = 0;
    var m_connectionVersion = 0;
    var m_writeModesSupported = false;
    var m_ndefSupported = false;
    var m_backupSupported = false;
    var m_ndefEditSupported = false;
    var m_ndefEdit = null;
    var m_autoRetryUid = '';
    var m_backupRetryUid = null;
    var WRITE_MODES = ['只读', '临时可写', '持久可写'];

    function $(id) { return document.getElementById(id); }

    function esc(s) {
        return String(s == null ? '' : s).replace(/[&<>"]/g, function (c) {
            return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c];
        });
    }

    function crc32(bytes) {
        var c = 0xFFFFFFFF;
        for (var i = 0; i < bytes.length; i++) {
            c ^= bytes[i];
            for (var j = 0; j < 8; j++) c = (c >>> 1) ^ (0xEDB88320 & -(c & 1));
        }
        return (c ^ 0xFFFFFFFF) >>> 0;
    }

    function be16(v) { return new Uint8Array([(v >> 8) & 0xFF, v & 0xFF]); }
    function be32(v) {
        return new Uint8Array([(v >>> 24) & 0xFF, (v >>> 16) & 0xFF, (v >>> 8) & 0xFF, v & 0xFF]);
    }
    function get16(b, o) { return ((b[o] << 8) | b[o + 1]) >>> 0; }
    function u8(b, o) { return b[o]; }

    function hexToBytes(text, len) {
        var clean = String(text || '').replace(/[^0-9a-fA-F]/g, '');
        if (clean.length !== len * 2) throw new Error('UID 需要 ' + (len * 2) + ' 位十六进制');
        var out = new Uint8Array(len);
        for (var i = 0; i < len; i++) out[i] = parseInt(clean.substr(i * 2, 2), 16);
        return out;
    }

    function uidText(uid, len) {
        var s = '';
        for (var i = 0; i < len; i++) s += (uid[i] < 16 ? '0' : '') + uid[i].toString(16).toUpperCase();
        return s;
    }

    function kindName(kind) {
        return ['M1 UID', 'NTAG213', 'NTAG215', 'NTAG216', 'M1 1K', 'M1 2K', 'M1 4K'][kind] || ('KIND ' + kind);
    }

    function randomUid() {
        var uid = new Uint8Array(7);
        uid[0] = 0x04;
        for (var i = 1; i < 7; i++) uid[i] = Math.floor(Math.random() * 256);
        return uid;
    }

    function statusText(status) {
        return ['OK', 'BUSY', 'PARAM', 'NO SD', 'NOT FOUND', 'NO MEM', 'SAVE FAIL', 'EMU FAIL',
            '卡片没有 NDEF 内容', '不支持的卡片布局或无效的 NDEF', '该卡没有活动模拟会话'][status] || ('ERR ' + status);
    }

    function connected() {
        return !!(window.ArkDevice && window.ArkDevice.connected());
    }

    // Bit 7 is advertised only by N16R8 firmware with the current wallet protocol.
    function hasWalletCapability(caps) {
        return !!caps && caps.length === 5 && caps[0] === 1 && (caps[4] & 0x80) !== 0;
    }

    function hasWriteModeCapability(caps) {
        return hasWalletCapability(caps) && (caps[2] & 0x02) !== 0;
    }

    function hasNdefCapability(caps) {
        return hasWalletCapability(caps) && (caps[2] & 0x04) !== 0;
    }

    function hasBackupCapability(caps) {
        return hasNdefCapability(caps) && hasWriteModeCapability(caps) && (caps[2] & 0x08) !== 0;
    }

    function hasNdefEditCapability(caps) {
        return hasNdefCapability(caps) && (caps[2] & 0x10) !== 0;
    }

    function setCapabilities(caps) {
        m_backupSupported = hasBackupCapability(caps);
        m_ndefEditSupported = hasNdefEditCapability(caps);
        if (!m_ndefEditSupported) closeNdefEdit();
        if (!caps) {
            m_connectionVersion++;
            clearAutoRetryUid();
            m_backupRetryUid = null;
            m_cards = [];
            m_current = 0;
            m_writeModesSupported = false;
            m_ndefSupported = false;
            var list = $('wallet-list');
            if (list) list.innerHTML = '';
            var toast = $('wallet-toast');
            if (toast) toast.classList.remove('is-show');
            setConnection('连接 Ark 后读取设备卡包。');
        }
        syncCreateContent();
        var nav = document.querySelector('.nav-item[data-page="wallet-page"]');
        if (!nav) return;
        nav.hidden = !connected() || !hasWalletCapability(caps);
        if (nav.hidden && nav.classList.contains('active')) {
            var dialog = $('wallet-cover-dialog');
            if (dialog && dialog.open) dialog.close();
            document.querySelector('.nav-item[data-page="convert-page"]')?.click();
        }
    }

    function setConnection(text) {
        var el = $('wallet-connection');
        if (el) el.textContent = text;
    }

    /* 轻量结果提示：不受卡包列表状态文本影响 */
    var m_toastTimer = 0;

    function walletToast(text, isError) {
        var el = $('wallet-toast');
        if (!el) return;
        el.textContent = text;
        el.classList.toggle('is-error', !!isError);
        el.classList.add('is-show');
        if (m_toastTimer) clearTimeout(m_toastTimer);
        m_toastTimer = setTimeout(function () {
            el.classList.remove('is-show');
            m_toastTimer = 0;
        }, 3200);
    }

    function run(label, fn) {
        if (!window.ArkDevice) return Promise.reject(new Error('ArkDevice 未加载'));
        return window.ArkDevice.run(label, async function (ctx) {
            var caps = await ctx.request(0x59, new Uint8Array(), 2500).catch(function () { return null; });
            if (hasWalletCapability(caps)) return fn(ctx, caps);
            throw new Error('此固件未确认支持 NFC 卡包（需 N16R8）');
        });
    }

    async function walletCtrl(ctx, payload) {
        var rsp = await ctx.request(CH_WALLET_CTRL, new Uint8Array(payload), 10000);
        if (!rsp || rsp.length < 1) throw new Error('卡包无响应');
        if (rsp[0] !== 0) {
            var error = new Error('卡包错误：' + statusText(rsp[0]));
            if (rsp.length === 1) error.walletStatus = rsp[0];
            throw error;
        }
        return rsp;
    }

    /* 解析一页 LIST 回复并追加到 out；返回本页卡片数。
       固件一帧最多 192 字节，卡片多/名字长时会分页，靠 start 参数翻页。 */
    function parsePage(rsp, out) {
        var n = rsp[4];
        var pos = 5;
        for (var i = 0; i < n; i++) {
            if (pos + 15 > rsp.length) throw new Error('卡包列表记录不完整');
            var id = rsp[pos++];
            var kind = rsp[pos++];
            var uidLen = rsp[pos++];
            var sak = rsp[pos++];
            var atqa = [rsp[pos++], rsp[pos++]];
            var uid = rsp.slice(pos, pos + 7); pos += 7;
            var flags = rsp[pos++];
            var nameLen = rsp[pos++];
            if (pos + nameLen > rsp.length) throw new Error('卡包列表名称不完整');
            /* 固件里 name 是 UTF-8 字节（改名时同样按 UTF-8 下发），
               逐字节 fromCharCode 会把中文拆成乱码，必须整体解码。 */
            var name = new TextDecoder('utf-8').decode(new Uint8Array(rsp.slice(pos, pos + nameLen)));
            pos += nameLen;
            out.push({ id: id, kind: kind, uidLen: uidLen, sak: sak, atqa: atqa, uid: uid, flags: flags, name: name });
        }
        if (pos !== rsp.length) throw new Error('卡包列表长度不符');
        return n;
    }

    function isNtag(card) {
        return card.kind >= 1 && card.kind <= 3;
    }

    function canSetWriteMode(card) {
        return m_writeModesSupported && isNtag(card);
    }

    function exportButtons(card, current) {
        if (!m_ndefSupported || !isNtag(card)) return '';
        return '<div class="wallet-row-actions wallet-row-export">' +
            '<button type="button" class="secondary-button" data-wallet-export="' + card.id +
            '" data-source="0">导出存档 .ndef</button>' +
            (current ? '<button type="button" class="secondary-button" data-wallet-export="' + card.id +
                '" data-source="1">导出当前会话 .ndef</button>' : '') +
            (m_backupSupported ? '<button type="button" class="secondary-button" data-wallet-backup="' + card.id +
                '">备份卡片</button>' : '') +
            (m_ndefEditSupported ? '<button type="button" class="secondary-button" data-wallet-edit-ndef="' + card.id +
                '">编辑存档 NDEF</button>' : '') + '</div>';
    }

    function writeModeOptions(card) {
        if (!canSetWriteMode(card)) return '';
        var current = (card.flags >> 1) & 0x03;
        var options = current === 3 ? '<option value="3" selected disabled hidden>未知模式</option>' : '';
        for (var mode = 0; mode < WRITE_MODES.length; mode++) {
            options += '<option value="' + mode + '"' + (mode === current ? ' selected' : '') + '>' + WRITE_MODES[mode] + '</option>';
        }
        return '<label class="wallet-row__write-mode">写入模式' +
            '<select aria-label="' + esc((card.name || kindName(card.kind)) + ' 写入模式') +
            '" data-wallet-write-mode="' + card.id + '">' + options + '</select></label>';
    }

    function renderList() {
        var list = $('wallet-list');
        if (!list) return;
        if (!m_cards.length) {
            list.innerHTML = '<p class="field-hint">卡包为空。先创建一张 NTAG 卡，或在设备上读卡复制。</p>';
            return;
        }
        var html = '<div class="wallet-rows">';
        for (var i = 0; i < m_cards.length; i++) {
            var c = m_cards[i];
            var cur = i === m_current;
            html += '<div class="wallet-row' + (cur ? ' is-current' : '') + '">' +
                '<div class="wallet-row__body">' +
                '<div class="wallet-row__name">' + esc(c.name || 'CARD') +
                (cur ? '<span class="wallet-row__badge">当前</span>' : '') + '</div>' +
                '<div class="wallet-row__meta">' + esc(kindName(c.kind)) + ' · ' + uidText(c.uid, c.uidLen) + '</div>' +
                writeModeOptions(c) +
                '</div>' +
                '<div class="wallet-row-actions">' +
                '<button type="button" class="secondary-button' + (cur ? ' is-current' : '') + '" data-wallet-select="' + c.id + '">选中</button>' +
                '<button type="button" class="secondary-button" data-wallet-rename="' + c.id + '">改名</button>' +
                '<button type="button" class="secondary-button" data-wallet-delete="' + c.id + '">删除</button>' +
                '<button type="button" class="secondary-button" data-wallet-cover="' + c.id + '">封面</button>' +
                '</div>' +
                exportButtons(c, cur) +
                '</div>';
        }
        html += '</div>';
        if (m_cards.some(canSetWriteMode)) {
            html += '<p class="field-hint">写入模式只作用于 NTAG 用户数据区。临时写入在本次模拟期间可读回，' +
                '切换卡片或模式、关闭 NFC、休眠后恢复原数据。持久写入保存到 SD 卡，重启后可读回。' +
                '新卡默认为只读，模式按卡保存。</p>';
        }
        if (m_ndefSupported && m_cards.some(isNtag)) {
            html += '<p class="field-hint">存档导出卡库中的 NDEF；当前会话导出正在模拟的内容，可包含临时写入。</p>';
        }
        list.innerHTML = html;
    }

    async function readWalletList(ctx, caps, version) {
        var cards = [];
        var current = 0;
        do {
            if (version !== m_connectionVersion) return;
            var start = cards.length;
            var rsp = await walletCtrl(ctx, [0x00, start]);
            if (rsp.length < 5 || rsp[3] !== start) throw new Error('卡包列表响应无效');
            var total = rsp[1];
            current = rsp[2];
            var count = parsePage(rsp, cards);
            if (cards.length > total || (count === 0 && start < total)) {
                throw new Error('卡包列表页数不符');
            }
        } while (cards.length < total);

        if (version !== m_connectionVersion) return;
        m_cards = cards;
        m_current = current;
        m_writeModesSupported = hasWriteModeCapability(caps);
        m_ndefSupported = hasNdefCapability(caps);
        m_backupSupported = hasBackupCapability(caps);
        m_ndefEditSupported = hasNdefEditCapability(caps);
        syncCreateContent();
        renderList();
    }

    async function refresh() {
        if (!connected()) { setConnection('请先连接 Ark（n16r8）。'); return; }
        var version = m_connectionVersion;
        setConnection('正在读取卡包…');
        try {
            await run('刷新 NFC 卡包', function (ctx, caps) {
                return readWalletList(ctx, caps, version);
            });
            if (version === m_connectionVersion) setConnection('卡包已刷新 · ' + m_cards.length + ' 张卡');
        } catch (e) {
            if (version === m_connectionVersion) setConnection('刷新失败：' + e.message);
        }
    }

    async function reconcileWriteMode(ctx, caps, version, card, mode, error) {
        if (version !== m_connectionVersion) return;
        var message = error.walletStatus === WALLET_EMU_FAIL ? 'NFC 模拟启动失败' : error.message;
        try {
            await readWalletList(ctx, caps, version);
        } catch (e) {
            if (version !== m_connectionVersion) return;
            card.flags |= 0x06;
            renderList();
            walletToast(message + '，未能读回写入模式，请刷新卡包确认', true);
            return;
        }
        if (version !== m_connectionVersion) return;

        var actual = m_cards.find(function (item) { return item.id === card.id; });
        if (!actual) {
            walletToast(message + '，设备卡包中已找不到这张卡', true);
            return;
        }
        var actualMode = (actual.flags >> 1) & 0x03;
        if (actualMode === mode) {
            if (error.walletStatus === WALLET_EMU_FAIL) {
                walletToast('写入模式已保存为' + WRITE_MODES[actualMode] + '，NFC 模拟启动失败', true);
            } else {
                walletToast('已从设备确认写入模式为' + WRITE_MODES[actualMode]);
            }
            return;
        }
        walletToast(message + '，设备当前模式为' + (WRITE_MODES[actualMode] || '未知'), true);
    }

    async function readNdef(ctx, card, source, version) {
        var bytes;
        var checksum;
        var offset = 0;
        do {
            if (version !== m_connectionVersion) return null;
            var rsp;
            try {
                rsp = await walletCtrl(ctx, [0x08, card.id, source, offset >> 8, offset & 0xFF]);
            } catch (e) {
                if (offset > 0) throw new Error('NDEF 分片读取中断，请重试导出（' + e.message + '）');
                throw e;
            }
            if (version !== m_connectionVersion) return null;
            if (rsp.length < 12 || rsp.length > 11 + NDEF_CHUNK ||
                rsp[1] !== card.id || rsp[2] !== source || get16(rsp, 3) !== offset) {
                throw new Error('NDEF 分片响应无效，请重试导出');
            }
            var total = get16(rsp, 5);
            var crc = new DataView(rsp.buffer, rsp.byteOffset, rsp.byteLength).getUint32(7);
            if (!bytes) {
                if (!total || window.WalletNdef.layout(card.kind, total).overflow) {
                    throw new Error('设备报告的 NDEF 长度无效');
                }
                bytes = new Uint8Array(total);
                checksum = crc;
            }
            if (bytes.length !== total || checksum !== crc) {
                throw new Error('导出期间 NDEF 内容发生变化，请重新导出');
            }
            var chunk = rsp.subarray(11);
            if (offset + chunk.length > total) throw new Error('NDEF 分片超过消息长度，请重试导出');
            bytes.set(chunk, offset);
            offset += chunk.length;
        } while (offset < bytes.length);

        if (crc32(bytes) !== checksum) throw new Error('NDEF 内容校验失败，请重试导出');
        if (!window.WalletNdef.validMessage(bytes)) throw new Error('设备返回的 NDEF 消息无效');
        return bytes;
    }

    async function exportNdef(id, source) {
        var card = m_cards.find(function (item) { return item.id === id; });
        if (!card || !isNtag(card) || !m_ndefSupported ||
            (source !== 0 && (source !== 1 || m_cards[m_current] !== card))) return;
        var version = m_connectionVersion;
        try {
            var bytes = await run('导出 NDEF', function (ctx, caps) {
                if (!hasNdefCapability(caps)) throw new Error('此固件不支持导出 NDEF');
                return readNdef(ctx, card, source, version);
            });
            if (!bytes || version !== m_connectionVersion) return;
            downloadCardFile(card, bytes, (source === 1 ? '-session' : '') + '.ndef', 'application/octet-stream');
            walletToast('NDEF 已导出');
        } catch (e) {
            if (version === m_connectionVersion) walletToast('导出 NDEF 失败：' + e.message, true);
        }
    }

    function downloadCardFile(card, data, suffix, mime) {
        var url = URL.createObjectURL(new Blob([data], { type: mime }));
        var link = document.createElement('a');
        var name = (card.name || kindName(card.kind)).replace(/[<>:"/\\|?*\u0000-\u001F]/g, '_').trim();
        link.href = url;
        link.download = (name || kindName(card.kind)) + '-' + card.id + suffix;
        document.body.appendChild(link);
        link.click();
        link.remove();
        setTimeout(function () { URL.revokeObjectURL(url); }, 5000);
    }

    async function exportBackup(id) {
        var card = m_cards.find(function (item) { return item.id === id; });
        if (!card || !isNtag(card) || !m_backupSupported) return;
        var version = m_connectionVersion;
        try {
            await run('备份 NTAG', async function (ctx, caps) {
                if (!hasBackupCapability(caps)) throw new Error('此固件不支持 Ark 备份');
                var before = await walletCtrl(ctx, [0x03, id]);
                if (version !== m_connectionVersion) return;
                var nameLen = before[15];
                if (before[1] !== card.id || before[2] !== card.kind || before[3] !== 7 ||
                    !sameBytes(card.uid, before.subarray(7, 14)) || nameLen > 23 ||
                    before.length !== 20 + nameLen) {
                    throw new Error('卡片资料已变化，请刷新卡包');
                }
                var message = await readNdef(ctx, card, 0, version);
                if (!message || version !== m_connectionVersion) return;
                var after = await walletCtrl(ctx, [0x03, id]);
                if (version !== m_connectionVersion) return;
                if (!sameBytes(before, after)) throw new Error('备份期间卡片资料已变化，请重试');
                var name = new TextDecoder('utf-8', { fatal: true }).decode(before.subarray(16, 16 + nameLen));
                name = name || kindName(card.kind);
                var file = window.WalletNdef.encodeBackup(name, card.kind, (before[14] >> 1) & 3, message);
                downloadCardFile({ name: name, kind: card.kind, id: id }, file, '.arkntag', 'application/json');
                walletToast('Ark 备份已导出');
            });
        } catch (e) {
            if (version === m_connectionVersion) walletToast('备份失败：' + e.message, true);
        }
    }

    async function setWriteMode(select) {
        var id = Number(select.dataset.walletWriteMode);
        var card = m_cards.find(function (item) { return item.id === id; });
        if (!card || !canSetWriteMode(card)) return;

        var mode = Number(select.value);
        var previous = (card.flags >> 1) & 0x03;
        select.value = String(previous);
        if (!Number.isInteger(mode) || mode < 0 || mode >= WRITE_MODES.length || mode === previous) return;

        var version = m_connectionVersion;
        select.disabled = true;
        try {
            var acknowledged = await run('设置 NTAG 写入模式', async function (ctx, caps) {
                if (!hasWriteModeCapability(caps)) throw new Error('此固件不支持设置 NTAG 写入模式');
                if (version !== m_connectionVersion) return;
                try {
                    var rsp = await walletCtrl(ctx, [0x07, id, mode]);
                    if (rsp.length !== 3 || rsp[1] !== id || rsp[2] !== mode) {
                        throw new Error('设备确认的卡片或写入模式与请求不一致');
                    }
                    return true;
                } catch (e) {
                    if (e.walletStatus >= 1 && e.walletStatus < WALLET_EMU_FAIL) throw e;
                    await reconcileWriteMode(ctx, caps, version, card, mode, e);
                    return false;
                }
            });
            if (!acknowledged || version !== m_connectionVersion) return;
            card.flags = (card.flags & ~0x06) | (mode << 1);
            select.value = String(mode);
            walletToast('写入模式已设为' + WRITE_MODES[mode]);
        } catch (e) {
            if (version === m_connectionVersion) walletToast('设置写入模式失败：' + e.message, true);
        } finally {
            select.disabled = false;
        }
    }

    async function selectCard(id) {
        try {
            await run('选中卡', async function (ctx) {
                await walletCtrl(ctx, [0x01, id]);
            });
            walletToast('已切换当前卡');
            await refresh();
        } catch (e) { setConnection('选中失败：' + e.message); walletToast('选中失败：' + e.message, true); }
    }

    async function deleteCard(id) {
        if (!confirm('删除这张卡？设备上的封面也会删除。')) return;
        try {
            await run('删除卡', async function (ctx) {
                await walletCtrl(ctx, [0x02, id]);
            });
            walletToast('已删除卡片');
            await refresh();
        } catch (e) { setConnection('删除失败：' + e.message); walletToast('删除失败：' + e.message, true); }
    }

    async function renameCard(id) {
        var old = '';
        for (var i = 0; i < m_cards.length; i++) if (m_cards[i].id === id) old = m_cards[i].name;
        var name = prompt('新的卡片名称（1~23 字节）', old);
        if (name == null) return;
        name = name.trim();
        if (!name) { setConnection('名称不能为空'); return; }
        var bytes = new TextEncoder().encode(name);
        if (bytes.length > 23) { setConnection('名称最多 23 字节'); return; }
        try {
            await run('重命名卡', async function (ctx) {
                var payload = [0x05, id, bytes.length];
                for (var j = 0; j < bytes.length; j++) payload.push(bytes[j]);
                await walletCtrl(ctx, payload);
            });
            walletToast('卡片已改名');
            await refresh();
        } catch (e) { setConnection('重命名失败：' + e.message); walletToast('重命名失败：' + e.message, true); }
    }

    /* ---------- 封面编辑器：导入图片 → 1-bit 预览 / 调整 ---------- */
    var COVER_BAYER = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]];
    var COVER_SCALE_MIN = 0.2;
    var COVER_SCALE_MAX = 8;

    var m_coverImage = null;
    var m_coverRot = 0;
    var m_coverScale = 1;
    var m_coverOffX = 0;
    var m_coverOffY = 0;
    var m_coverThreshold = 128;
    var m_coverDither = false;
    var m_coverFitMode = 'cover';   /* cover = 铺满裁切（导入默认），contain = 完整显示不裁切 */
    var m_coverPayload = null;
    var m_coverTargetId = 0;
    var m_coverDialogMode = 'create';   /* create = 新卡封面草稿，target = 改已有卡封面 */
    var m_coverSnapshot = null;
    var m_coverPointers = {};
    var m_coverDrag = null;
    var m_coverPinch = null;
    var m_coverOut = null;
    var m_coverWork = document.createElement('canvas');
    m_coverWork.width = COVER_W;
    m_coverWork.height = COVER_H;

    function coverClampScale(s) {
        return Math.max(COVER_SCALE_MIN, Math.min(COVER_SCALE_MAX, s));
    }

    function coverReset() {
        m_coverRot = 0;
        m_coverScale = 1;
        m_coverOffX = 0;
        m_coverOffY = 0;
        m_coverFitMode = 'cover';
    }

    function coverSyncMode() {
        var btn = $('wallet-cover-mode');
        if (!btn) return;
        btn.textContent = m_coverFitMode === 'cover' ? '铺满裁切' : '完整显示';
        btn.title = m_coverFitMode === 'cover'
            ? '当前铺满画幅：超出部分会被裁掉，点击改为完整显示'
            : '当前完整显示：整张图都能看到，点击改为铺满裁切';
    }

    /* 缩放滑杆跟着实际比例走（滚轮/双指缩放也会回写） */
    function coverSyncZoom() {
        var pct = Math.round(m_coverScale * 100);
        var el = $('wallet-cover-zoom');
        var val = $('wallet-cover-zoom-val');
        if (el) el.value = pct;
        if (val) val.textContent = pct + '%';
    }

    function coverSyncSummary() {
        var has = !!m_coverPayload;
        var thumb = $('wallet-cover-thumb');
        var editBtn = $('wallet-cover-edit');
        var removeBtn = $('wallet-cover-remove');
        var hint = $('wallet-cover-summary-hint');
        if (thumb) thumb.hidden = !has;
        if (editBtn) editBtn.textContent = has ? '编辑封面' : '添加封面';
        if (removeBtn) removeBtn.hidden = !has;
        if (hint) {
            hint.textContent = has
                ? '封面已就绪，创建卡片时一起上传。'
                : '440×200 1-bit · 封面可选，不选也能创建。';
        }
        if (!has) return;
        var thumbCanvas = $('wallet-cover-thumb-canvas');
        var canvas = $('wallet-cover-canvas');
        if (thumbCanvas && canvas) {
            thumbCanvas.getContext('2d').drawImage(canvas, 0, 0, thumbCanvas.width, thumbCanvas.height);
        }
    }

    function coverSyncControls() {
        var has = !!m_coverImage;
        ['wallet-cover-rotate', 'wallet-cover-mode', 'wallet-cover-fit', 'wallet-cover-clear',
         'wallet-cover-zoom', 'wallet-cover-threshold', 'wallet-cover-dither'].forEach(function (id) {
            var el = $(id);
            if (el) el.disabled = !has;
        });
        var confirm = $('wallet-cover-upload');
        if (confirm) {
            confirm.disabled = !has || (m_coverDialogMode === 'target' && !connected());
            confirm.textContent = m_coverDialogMode === 'target' ? '上传封面' : '完成';
        }
        var hint = $('wallet-cover-hint');
        if (hint) {
            hint.textContent = has
                ? '导入后默认铺满画布；可拖动 / 缩放微调，或切到「完整显示」看整张图'
                : '导入图片后可预览 1-bit 效果，默认铺满画布';
        }
        coverSyncMode();
        coverSyncZoom();
    }

    /* 打开弹窗前记下新建卡的封面草稿，取消/上传后回滚，互不影响 */
    function coverSnapshotCapture() {
        return {
            image: m_coverImage,
            rot: m_coverRot,
            scale: m_coverScale,
            offX: m_coverOffX,
            offY: m_coverOffY,
            threshold: m_coverThreshold,
            dither: m_coverDither,
            fitMode: m_coverFitMode,
            payload: m_coverPayload,
            targetId: m_coverTargetId
        };
    }

    function coverSnapshotRestore(s) {
        if (!s) return;
        m_coverImage = s.image;
        m_coverRot = s.rot;
        m_coverScale = s.scale;
        m_coverOffX = s.offX;
        m_coverOffY = s.offY;
        m_coverThreshold = s.threshold;
        m_coverDither = s.dither;
        m_coverFitMode = s.fitMode;
        m_coverPayload = s.payload;
        m_coverTargetId = s.targetId;
        var th = $('wallet-cover-threshold');
        if (th) th.value = m_coverThreshold;
        var thv = $('wallet-cover-threshold-val');
        if (thv) thv.textContent = m_coverThreshold;
        var dither = $('wallet-cover-dither');
        if (dither) dither.checked = m_coverDither;
        coverRender();
        coverSyncControls();
    }

    /* 把源图按“铺满/完整显示 + 用户缩放/位移/旋转”画到 440×200，再按阈值（可选
       Bayer 抖动）量化成 1bpp。画布直接显示量化结果，保证预览与上传内容一致。 */
    function coverRender() {
        var canvas = $('wallet-cover-canvas');
        if (!canvas) return;
        /* 封面画布的后备像素必须严格是 440×200：只要它被 HTML/CSS/外部脚本改过尺寸，
           putImageData 就只会写左上角一块，看起来就是“图只显示在画布左上角” */
        if (canvas.width !== COVER_W || canvas.height !== COVER_H) {
            canvas.width = COVER_W;
            canvas.height = COVER_H;
        }
        if (m_coverWork.width !== COVER_W || m_coverWork.height !== COVER_H) {
            m_coverWork.width = COVER_W;
            m_coverWork.height = COVER_H;
        }
        var ctx = canvas.getContext('2d');
        ctx.setTransform(1, 0, 0, 1, 0, 0);
        var empty = $('wallet-cover-empty');
        if (!m_coverImage) {
            ctx.fillStyle = '#fff';
            ctx.fillRect(0, 0, COVER_W, COVER_H);
            m_coverPayload = null;
            if (empty) empty.hidden = false;
            coverSyncSummary();
            return;
        }
        if (empty) empty.hidden = true;

        var work = m_coverWork.getContext('2d');
        work.setTransform(1, 0, 0, 1, 0, 0);
        work.fillStyle = '#fff';
        work.fillRect(0, 0, COVER_W, COVER_H);

        var rot = ((m_coverRot % 4) + 4) % 4;
        var rw = (rot % 2 === 0) ? m_coverImage.width : m_coverImage.height;
        var rh = (rot % 2 === 0) ? m_coverImage.height : m_coverImage.width;
        var fit = m_coverFitMode === 'cover'
            ? Math.max(COVER_W / rw, COVER_H / rh)
            : Math.min(COVER_W / rw, COVER_H / rh);
        var s = fit * coverClampScale(m_coverScale);
        work.save();
        work.translate(COVER_W / 2 + m_coverOffX, COVER_H / 2 + m_coverOffY);
        work.rotate(rot * Math.PI / 2);
        work.imageSmoothingEnabled = true;
        work.imageSmoothingQuality = 'high';
        work.drawImage(m_coverImage,
            -m_coverImage.width * s / 2, -m_coverImage.height * s / 2,
            m_coverImage.width * s, m_coverImage.height * s);
        work.restore();

        var src = work.getImageData(0, 0, COVER_W, COVER_H);
        if (!m_coverOut) m_coverOut = ctx.createImageData(COVER_W, COVER_H);
        var out = m_coverOut;
        var payload = new Uint8Array(COVER_PAYLOAD);
        var threshold = m_coverThreshold;
        var dither = m_coverDither;
        for (var y = 0; y < COVER_H; y++) {
            var row = COVER_BAYER[y & 3];
            for (var x = 0; x < COVER_W; x++) {
                var i = y * COVER_W + x;
                var o = i * 4;
                var lum = 0.299 * src.data[o] + 0.587 * src.data[o + 1] + 0.114 * src.data[o + 2];
                if (dither) lum += (row[x & 3] - 8) * 8;
                var black = lum < threshold;
                var v = black ? 0 : 255;
                out.data[o] = out.data[o + 1] = out.data[o + 2] = v;
                out.data[o + 3] = 255;
                if (black) payload[i >> 3] |= 0x80 >> (i & 7);
            }
        }
        ctx.putImageData(out, 0, 0);
        m_coverPayload = payload;
        coverSyncSummary();
        coverSyncZoom();
    }

    function coverLoad(file) {
        if (!file) return;
        var reader = new FileReader();
        reader.onload = function (ev) {
            var img = new Image();
            img.onload = function () {
                m_coverImage = img;
                coverReset();
                coverRender();
                coverSyncControls();
                walletToast('封面已导入：已铺满画布，可拖动 / 缩放调整构图');
            };
            img.onerror = function () { walletToast('封面图片读取失败', true); };
            img.src = ev.target.result;
        };
        reader.onerror = function () { walletToast('封面图片读取失败', true); };
        reader.readAsDataURL(file);
    }

    function coverClear() {
        m_coverImage = null;
        m_coverPayload = null;
        coverReset();
        coverRender();
        coverSyncControls();
    }

    function coverCardName(id) {
        for (var i = 0; i < m_cards.length; i++) {
            if (m_cards[i].id === id) return m_cards[i].name || 'CARD';
        }
        return 'CARD';
    }

    /* 新卡封面与已有卡换封面共用同一个弹窗；mode 决定确认按钮语义 */
    function coverOpenDialog(mode, id) {
        var dlg = $('wallet-cover-dialog');
        if (!dlg) return;
        m_coverSnapshot = coverSnapshotCapture();
        m_coverDialogMode = mode;
        m_coverTargetId = 0;
        var title = $('wallet-cover-dialog-title');
        var sub = $('wallet-cover-dialog-sub');
        if (mode === 'target') {
            m_coverTargetId = id;
            /* 设备上的旧封面读不回来，每次从空白开始 */
            m_coverImage = null;
            m_coverPayload = null;
            coverReset();
            if (title) title.textContent = '「' + coverCardName(id) + '」的封面';
            if (sub) sub.textContent = '导入图片并上传后，会覆盖设备上这张卡的封面';
        } else {
            if (title) title.textContent = '新卡封面';
            if (sub) sub.textContent = '440×200 · 1-bit · 创建卡片时一起上传';
        }
        if (!dlg.open) dlg.showModal();
        coverRender();
        coverSyncControls();
    }

    function coverCloseDialog() {
        var dlg = $('wallet-cover-dialog');
        if (dlg && dlg.open) dlg.close();
    }

    async function coverUploadTarget() {
        if (!m_coverTargetId) return;
        if (!m_coverPayload) { walletToast('请先导入封面图片', true); return; }
        var id = m_coverTargetId;
        var name = coverCardName(id);
        var payload = m_coverPayload;
        try {
            await run('上传封面', async function (ctx) {
                await uploadCover(ctx, id, payload, function (pct) {
                    setConnection('正在上传封面… ' + pct + '%');
                });
            });
            /* 成功后恢复新建卡封面草稿，避免把这张卡的封面带到新卡 */
            var snap = m_coverSnapshot;
            m_coverSnapshot = null;
            m_coverTargetId = 0;
            coverCloseDialog();
            coverSnapshotRestore(snap);
            walletToast('封面已上传到「' + name + '」');
            await refresh();
        } catch (e) {
            walletToast('封面上传失败：' + e.message, true);
            setConnection('封面上传失败：' + e.message);
        }
    }

    function coverConfirm() {
        if (m_coverDialogMode === 'target') { coverUploadTarget(); return; }
        if (!m_coverPayload) { walletToast('请先导入封面图片', true); return; }
        m_coverSnapshot = null;
        coverCloseDialog();
        coverSyncSummary();
        walletToast('封面已就绪，创建卡片时一起上传');
    }

    function coverPoint(ev) {
        var canvas = $('wallet-cover-canvas');
        var rect = canvas.getBoundingClientRect();
        return {
            x: (ev.clientX - rect.left) * COVER_W / Math.max(1, rect.width),
            y: (ev.clientY - rect.top) * COVER_H / Math.max(1, rect.height)
        };
    }

    function coverDist(a, b) {
        var dx = a.x - b.x;
        var dy = a.y - b.y;
        return Math.sqrt(dx * dx + dy * dy);
    }

    function bindCoverEditor() {
        var canvas = $('wallet-cover-canvas');
        var importBtn = $('wallet-cover-import');
        var fileInput = $('wallet-cover-file');
        if (importBtn && fileInput) importBtn.addEventListener('click', function () { fileInput.click(); });
        if (fileInput) fileInput.addEventListener('change', function () {
            coverLoad(this.files && this.files[0]);
            this.value = '';
        });

        var rotateBtn = $('wallet-cover-rotate');
        if (rotateBtn) rotateBtn.addEventListener('click', function () {
            if (!m_coverImage) return;
            m_coverRot = (m_coverRot + 1) % 4;
            coverRender();
        });
        var modeBtn = $('wallet-cover-mode');
        if (modeBtn) modeBtn.addEventListener('click', function () {
            if (!m_coverImage) return;
            /* 切换适配方式时回到该方式的 100%，否则两种基准混在一起会放大过头 */
            m_coverFitMode = m_coverFitMode === 'cover' ? 'contain' : 'cover';
            m_coverScale = 1;
            m_coverOffX = 0;
            m_coverOffY = 0;
            coverRender();
            coverSyncMode();
        });
        var fitBtn = $('wallet-cover-fit');
        if (fitBtn) fitBtn.addEventListener('click', function () {
            if (!m_coverImage) return;
            coverReset();
            coverRender();
            coverSyncMode();
        });
        var clearBtn = $('wallet-cover-clear');
        if (clearBtn) clearBtn.addEventListener('click', coverClear);
        var zoom = $('wallet-cover-zoom');
        if (zoom) zoom.addEventListener('input', function () {
            m_coverScale = coverClampScale((+this.value) / 100);
            coverRender();
            coverSyncZoom();
        });
        var threshold = $('wallet-cover-threshold');
        if (threshold) threshold.addEventListener('input', function () {
            m_coverThreshold = +this.value;
            var label = $('wallet-cover-threshold-val');
            if (label) label.textContent = this.value;
            coverRender();
        });
        var dither = $('wallet-cover-dither');
        if (dither) dither.addEventListener('change', function () {
            m_coverDither = this.checked;
            coverRender();
        });
        var confirmBtn = $('wallet-cover-upload');
        if (confirmBtn) confirmBtn.addEventListener('click', coverConfirm);
        var cancelBtn = $('wallet-cover-cancel');
        if (cancelBtn) cancelBtn.addEventListener('click', coverCloseDialog);
        var closeBtn = $('wallet-cover-close');
        if (closeBtn) closeBtn.addEventListener('click', coverCloseDialog);
        var editBtn = $('wallet-cover-edit');
        if (editBtn) editBtn.addEventListener('click', function () { coverOpenDialog('create', 0); });
        var removeBtn = $('wallet-cover-remove');
        if (removeBtn) removeBtn.addEventListener('click', function () { coverClear(); });

        /* 关闭弹窗（取消 / Esc）时回滚到打开前的草稿 */
        var dialog = $('wallet-cover-dialog');
        if (dialog) dialog.addEventListener('close', function () {
            m_coverTargetId = 0;
            var snap = m_coverSnapshot;
            m_coverSnapshot = null;
            coverSnapshotRestore(snap);
            coverSyncControls();
            coverSyncSummary();
        });

        if (!canvas) return;
        canvas.addEventListener('pointerdown', function (e) {
            if (!m_coverImage) return;
            e.preventDefault();
            if (canvas.setPointerCapture) canvas.setPointerCapture(e.pointerId);
            m_coverPointers[e.pointerId] = coverPoint(e);
            var ids = Object.keys(m_coverPointers);
            if (ids.length === 1) {
                m_coverDrag = { id: e.pointerId, x: m_coverPointers[e.pointerId].x, y: m_coverPointers[e.pointerId].y };
                m_coverPinch = null;
            } else if (ids.length === 2) {
                m_coverDrag = null;
                m_coverPinch = {
                    dist: coverDist(m_coverPointers[ids[0]], m_coverPointers[ids[1]]),
                    scale: m_coverScale
                };
            }
        });
        canvas.addEventListener('pointermove', function (e) {
            if (!m_coverImage || !m_coverPointers[e.pointerId]) return;
            m_coverPointers[e.pointerId] = coverPoint(e);
            var ids = Object.keys(m_coverPointers);
            if (ids.length >= 2 && m_coverPinch) {
                var d = coverDist(m_coverPointers[ids[0]], m_coverPointers[ids[1]]);
                if (m_coverPinch.dist > 0) {
                    m_coverScale = coverClampScale(m_coverPinch.scale * d / m_coverPinch.dist);
                    coverRender();
                }
                e.preventDefault();
                return;
            }
            if (m_coverDrag && m_coverDrag.id === e.pointerId) {
                var p = m_coverPointers[e.pointerId];
                m_coverOffX += p.x - m_coverDrag.x;
                m_coverOffY += p.y - m_coverDrag.y;
                m_coverDrag.x = p.x;
                m_coverDrag.y = p.y;
                coverRender();
                e.preventDefault();
            }
        });
        function endPointer(e) {
            delete m_coverPointers[e.pointerId];
            if (m_coverDrag && m_coverDrag.id === e.pointerId) m_coverDrag = null;
            if (Object.keys(m_coverPointers).length < 2) m_coverPinch = null;
        }
        canvas.addEventListener('pointerup', endPointer);
        canvas.addEventListener('pointercancel', endPointer);
        canvas.addEventListener('wheel', function (e) {
            if (!m_coverImage) return;
            e.preventDefault();
            m_coverScale = coverClampScale(m_coverScale * (e.deltaY > 0 ? 0.9 : 1.1));
            coverRender();
        }, { passive: false });

        coverRender();
        coverSyncControls();
    }

    async function uploadCover(ctx, id, payload, onStatus) {
        var crc = crc32(payload);
        var begin = new Uint8Array(12);
        begin[0] = id;
        begin[1] = 1;
        begin.set(be16(COVER_W), 2);
        begin.set(be16(COVER_H), 4);
        begin.set(be16(COVER_PAYLOAD), 6);
        begin.set(be32(crc), 8);
        var rsp = await ctx.request(CH_COVER_BEGIN, begin, 10000);
        if (!rsp || rsp[0] !== 0) throw new Error('封面开始失败：' + statusText(rsp ? rsp[0] : 0xFF));
        for (var off = 0; off < payload.length; off += CHUNK) {
            var part = payload.slice(off, Math.min(off + CHUNK, payload.length));
            var frame = new Uint8Array(2 + part.length);
            frame.set(be16(off), 0);
            frame.set(part, 2);
            rsp = await ctx.request(CH_COVER_DATA, frame, 10000);
            if (!rsp || rsp[0] !== 0) throw new Error('封面上传失败：' + statusText(rsp ? rsp[0] : 0xFF));
            if (onStatus) onStatus(Math.min(100, Math.round((off + part.length) * 100 / payload.length)));
        }
        rsp = await ctx.request(CH_COVER_COMMIT, new Uint8Array(), 10000);
        if (!rsp || rsp[0] !== 0) throw new Error('封面提交失败：' + statusText(rsp ? rsp[0] : 0xFF));
    }

    var m_ndefFile = null;
    var m_ndefFileStatus = '请选择 .ndef 文件';
    var m_backup = null;
    var m_backupStatus = '请选择 .arkntag 文件';

    function createMessage() {
        var format = $('wallet-content-kind').value;
        if (format === 'text') return window.WalletNdef.textMessage($('wallet-ndef').value);
        if (format === 'uri') return window.WalletNdef.uriMessage($('wallet-uri').value);
        if (!m_ndefFile) throw new Error(m_ndefFileStatus);
        return m_ndefFile;
    }

    function syncCreateContent() {
        var control = $('wallet-content-kind');
        var hint = $('wallet-capacity');
        if (!control || !hint) return;
        var restoring = control.value === 'backup';
        ['text', 'uri', 'file', 'backup'].forEach(function (format) {
            var field = $('wallet-' + format + '-field');
            if (field) field.hidden = format !== control.value;
        });
        ['identity', 'name', 'cover'].forEach(function (field) {
            var wrapper = $('wallet-create-' + field);
            if (wrapper) wrapper.hidden = restoring;
        });
        $('wallet-create').textContent = restoring ? '恢复为新卡' : '创建 NTAG 卡';
        if (restoring) {
            hint.textContent = !m_backupSupported ? '此设备需升级固件后才能恢复 Ark 备份。' :
                m_backup ? [m_backup.name, kindName(m_backup.kind), WRITE_MODES[m_backup.mode],
                    'NDEF ' + m_backup.message.length + ' 字节'].join(' · ') : m_backupStatus;
            return;
        }
        try {
            var message = createMessage();
            var space = window.WalletNdef.layout(Number($('wallet-kind').value), message.length);
            hint.textContent = ndefCapacityText(message, space);
        } catch (e) {
            hint.textContent = e.message;
        }
    }

    function ndefCapacityText(message, space) {
        return 'NDEF ' + message.length + ' 字节，用户区需 ' + space.required + ' / ' + space.capacity + ' 字节' +
            (space.overflow ? '，超出 ' + space.overflow + ' 字节' : '，剩余 ' + (space.capacity - space.required) + ' 字节');
    }

    async function readNdefFile(file) {
        if (file.size > window.WalletNdef.maxMessageBytes) {
            throw new Error('NDEF 文件超过 NTAG216 最大容量 ' + (file.size - window.WalletNdef.maxMessageBytes) + ' 字节');
        }
        var bytes = new Uint8Array(await file.arrayBuffer());
        if (!window.WalletNdef.validMessage(bytes)) throw new Error('文件不是完整的二进制 NDEF 消息');
        return bytes;
    }

    async function readCreateFile(input) {
        var file = input.files[0];
        m_ndefFile = null;
        m_ndefFileStatus = file ? '正在读取 .ndef 文件…' : '请选择 .ndef 文件';
        syncCreateContent();
        if (!file) return;
        try {
            var bytes = await readNdefFile(file);
            if (input.files[0] !== file) return;
            m_ndefFile = bytes;
        } catch (e) {
            if (input.files[0] !== file) return;
            m_ndefFileStatus = e.message;
        }
        syncCreateContent();
    }

    function closeNdefEdit() {
        m_ndefEdit = null;
        var dialog = $('wallet-ndef-edit-dialog');
        if (dialog && dialog.open) dialog.close();
    }

    function openNdefEdit(id) {
        var card = m_cards.find(function (item) { return item.id === id; });
        if (!connected() || !m_ndefEditSupported || !card || !isNtag(card) || card.uidLen !== 7 || m_ndefEdit) return;
        m_ndefEdit = { card: card, file: null, fileStatus: '请选择 .ndef 文件', saving: false };
        $('wallet-ndef-edit-target').textContent = (card.name ? card.name + ' · ' : '') +
            kindName(card.kind) + ' · ' + uidText(card.uid, card.uidLen);
        $('wallet-ndef-edit-format').value = 'text';
        ['text', 'uri', 'file'].forEach(function (format) { $('wallet-ndef-edit-' + format).value = ''; });
        syncNdefEdit();
        $('wallet-ndef-edit-dialog').showModal();
    }

    function ndefEditMessage(edit) {
        var format = $('wallet-ndef-edit-format').value;
        if (format === 'text') {
            var text = $('wallet-ndef-edit-text').value;
            if (!text.length) throw new Error('请输入替换后的文本');
            return window.WalletNdef.textMessage(text);
        }
        if (format === 'uri') return window.WalletNdef.uriMessage($('wallet-ndef-edit-uri').value);
        if (!edit.file) throw new Error(edit.fileStatus);
        return edit.file;
    }

    function syncNdefEdit(error) {
        var edit = m_ndefEdit;
        if (!edit) return;
        var format = $('wallet-ndef-edit-format');
        ['text', 'uri', 'file'].forEach(function (field) {
            $('wallet-ndef-edit-' + field + '-field').hidden = format.value !== field;
            $('wallet-ndef-edit-' + field).disabled = edit.saving;
        });
        format.disabled = edit.saving;
        $('wallet-ndef-edit-cancel').disabled = edit.saving;
        var save = $('wallet-ndef-edit-save');
        var status = $('wallet-ndef-edit-status');
        status.classList.toggle('is-error', !!error);
        save.disabled = true;
        if (edit.saving) {
            status.textContent = '正在保存存档 NDEF…';
            return;
        }
        try {
            var message = ndefEditMessage(edit);
            var space = window.WalletNdef.layout(edit.card.kind, message.length);
            status.textContent = error || '按型号估算：' + ndefCapacityText(message, space);
            save.disabled = !!space.overflow;
        } catch (e) {
            status.textContent = e.message;
        }
    }

    async function readNdefEditFile(input) {
        var edit = m_ndefEdit;
        if (!edit) return;
        var file = input.files[0];
        edit.file = null;
        edit.fileStatus = file ? '正在读取 .ndef 文件…' : '请选择 .ndef 文件';
        syncNdefEdit();
        if (!file) return;
        try {
            var bytes = await readNdefFile(file);
            if (edit !== m_ndefEdit || input.files[0] !== file) return;
            edit.file = bytes;
        } catch (e) {
            if (edit !== m_ndefEdit || input.files[0] !== file) return;
            edit.fileStatus = e.message;
        }
        syncNdefEdit();
    }

    async function readBackupFile(input) {
        var file = input.files[0];
        m_backup = null;
        m_backupRetryUid = null;
        m_backupStatus = file ? '正在读取 Ark 备份…' : '请选择 .arkntag 文件';
        syncCreateContent();
        if (!file) return;
        try {
            if (file.size > window.WalletNdef.maxBackupBytes) throw new Error('Ark 备份文件超过 4 KiB');
            var bytes = new Uint8Array(await file.arrayBuffer());
            if (input.files[0] !== file) return;
            m_backup = window.WalletNdef.decodeBackup(bytes);
        } catch (e) {
            if (input.files[0] !== file) return;
            m_backupStatus = e.message;
        }
        syncCreateContent();
    }

    function sameBytes(left, right) {
        return left.length === right.length && left.every(function (byte, index) { return byte === right[index]; });
    }

    function uidExists(uid) {
        return m_cards.some(function (card) {
            return card.uidLen === uid.length && sameBytes(uid, card.uid);
        });
    }

    function clearAutoRetryUid() {
        var input = $('wallet-uid');
        if (m_autoRetryUid && input && input.value === m_autoRetryUid) input.value = '';
        m_autoRetryUid = '';
    }

    async function uploadCardData(ctx, begin, data, version) {
        var rsp = await ctx.request(CH_CARD_BEGIN, begin, 10000);
        if (!rsp || rsp[0] !== 0) {
            var status = rsp ? rsp[0] : 0xFF;
            var error = new Error('开始失败：' + statusText(status));
            error.walletStatus = status;
            throw error;
        }
        for (var off = 0; off < data.length; off += CHUNK) {
            if (version !== m_connectionVersion) return;
            var part = data.subarray(off, off + CHUNK);
            var frame = new Uint8Array(2 + part.length);
            frame.set(be16(off), 0);
            frame.set(part, 2);
            rsp = await ctx.request(CH_CARD_DATA, frame, 10000);
            if (!rsp || rsp[0] !== 0) throw new Error('数据失败：' + statusText(rsp ? rsp[0] : 0xFF));
            if (rsp.length !== 3 || get16(rsp, 1) !== off + part.length) {
                throw new Error('设备确认的数据长度与本次上传不符，请重试');
            }
        }
    }

    function validCardCommit(rsp, uid) {
        return rsp.length === 5 + uid.length && !!rsp[1] && rsp[3] < rsp[2] &&
            rsp[4] === uid.length && sameBytes(uid, rsp.subarray(5));
    }

    async function saveNdefEdit() {
        var edit = m_ndefEdit;
        if (!edit || edit.saving || !connected()) return;
        var version = m_connectionVersion;
        var card = edit.card;
        var simulationFailed = false;
        edit.saving = true;
        syncNdefEdit();
        try {
            var message = ndefEditMessage(edit);
            var space = window.WalletNdef.layout(card.kind, message.length);
            if (space.overflow) throw new Error('NDEF 内容超过卡片容量 ' + space.overflow + ' 字节');
            await run('替换存档 NDEF', async function (ctx, caps) {
                if (edit !== m_ndefEdit || version !== m_connectionVersion) return;
                if (!hasNdefEditCapability(caps)) throw new Error('此固件不支持编辑存档 NDEF');
                var begin = new Uint8Array([card.kind, 5, card.id, ...card.uid,
                    ...be16(message.length), ...be32(crc32(message))]);
                await uploadCardData(ctx, begin, message, version);
                if (edit !== m_ndefEdit || version !== m_connectionVersion) return;
                var rsp = await ctx.request(CH_CARD_COMMIT, new Uint8Array(), 10000);
                if (rsp && rsp.length === 1 && rsp[0] === WALLET_EMU_FAIL) {
                    simulationFailed = true;
                    return;
                }
                if (!rsp || rsp[0] !== 0) {
                    var status = rsp ? rsp[0] : 0xFF;
                    var error = new Error('提交失败：' + statusText(status));
                    error.walletStatus = status;
                    throw error;
                }
                if (!validCardCommit(rsp, card.uid) || rsp[1] !== card.id) {
                    throw new Error('无法确认替换结果，请核对存档内容后重试');
                }
            });
            if (edit !== m_ndefEdit || version !== m_connectionVersion) return;
            closeNdefEdit();
            walletToast(simulationFailed ? '存档 NDEF 已保存，NFC 模拟重启失败' : '存档 NDEF 已替换', simulationFailed);
        } catch (e) {
            if (edit !== m_ndefEdit || version !== m_connectionVersion) return;
            edit.saving = false;
            var reason = {
                4: '找不到匹配的卡片，请刷新卡包后重新选择',
                9: '卡片的数据布局或提交的 NDEF 无法编辑',
                11: '新 NDEF 超过卡片实际可用空间'
            }[e.walletStatus];
            syncNdefEdit(reason || e.message);
        }
    }

    async function createCard() {
        if (!connected()) { setConnection('请先连接 Ark（n16r8）。'); return; }
        var version = m_connectionVersion;
        var restoring = $('wallet-content-kind').value === 'backup';
        var backup = restoring ? m_backup : null;
        var kind = backup ? backup.kind : Number($('wallet-kind').value);
        var cover = restoring ? null : m_coverPayload;
        var cardId = 0;
        var commitAttempted = false;
        var uidInput = $('wallet-uid');
        var uidField = restoring ? '' : uidInput.value.trim();
        var uid;
        try {
            if (restoring && !m_backupSupported) throw new Error('此设备需升级固件后才能恢复 Ark 备份');
            if (restoring && !backup) throw new Error(m_backupStatus);
            var retryUid = restoring ? m_backupRetryUid : null;
            uid = retryUid || (uidField ? hexToBytes(uidField, 7) : randomUid());
            if (!uidField && !retryUid) {
                for (var attempt = 0; attempt < 16 && uidExists(uid); attempt++) uid = randomUid();
                if (uidExists(uid)) throw new Error('无法生成未使用的 UID，请重试或手动填写');
            }
            var message = backup ? backup.message : createMessage();
            var space = window.WalletNdef.layout(kind, message.length);
            if (space.overflow) throw new Error('NDEF 内容超过卡片容量 ' + space.overflow + ' 字节');
            var name = backup ? backup.name : ($('wallet-name').value || '').trim() || kindName(kind);
            var nameBytes = new TextEncoder().encode(name);
            if (nameBytes.length > 23) throw new Error('名称最多 23 字节');

            var action = restoring ? '恢复' : '创建';
            setConnection((restoring ? '正在恢复 ' : uidField ? '正在写入 ' : '正在创建 ') + kindName(kind) + '…');
            await run(action + ' NTAG 卡', async function (ctx, caps) {
                if (version !== m_connectionVersion) return;

                var ndefSupported = hasNdefCapability(caps);
                var data = ndefSupported ? message : window.WalletNdef.pageImage(kind, uid, message);
                var contentMode = ndefSupported ? 3 : 0;
                if (backup) {
                    if (!hasBackupCapability(caps)) throw new Error('此设备需升级固件后才能恢复 Ark 备份');
                    contentMode = 4;
                    data = new Uint8Array(message.length + 1);
                    data[0] = backup.mode;
                    data.set(message, 1);
                }
                var begin = new Uint8Array([kind, contentMode, 7, 0, 0x44, 0,
                    ...uid, nameBytes.length, ...nameBytes, ...be16(data.length), ...be32(crc32(data))]);
                await uploadCardData(ctx, begin, data, version);
                if (version !== m_connectionVersion) return;
                commitAttempted = true;
                var rsp = await ctx.request(CH_CARD_COMMIT, new Uint8Array(), 10000);
                if (!rsp || rsp[0] !== 0) throw new Error('提交失败：' + statusText(rsp ? rsp[0] : 0xFF));
                if (!validCardCommit(rsp, uid)) {
                    throw new Error('设备提交回执中的卡片编号或 UID 无法确认，请刷新卡包');
                }
                if (version !== m_connectionVersion) return;
                cardId = rsp[1];
                if (cover) {
                    setConnection('卡片已创建，正在上传封面…');
                    await uploadCover(ctx, cardId, cover, function (pct) {
                        if (version === m_connectionVersion) setConnection('正在上传封面… ' + pct + '%');
                    });
                }
            });
            if (version !== m_connectionVersion) return;
            if (backup) {
                if (m_backup === backup) {
                    var input = $('wallet-backup-file');
                    input.value = '';
                    await readBackupFile(input);
                }
                walletToast('备份已恢复 · 已选中新卡');
            } else {
                if (uidField && uidField === m_autoRetryUid) clearAutoRetryUid();
                if (m_coverPayload === cover) coverClear();
                walletToast(uidField ? '写入成功 · 已选中卡片' : '创建成功 · 已选中新卡');
            }
            await refresh();
        } catch (e) {
            if (version !== m_connectionVersion) return;
            if (backup && m_backup === backup && commitAttempted) m_backupRetryUid = uid;
            if (!restoring && !uidField && commitAttempted && !uidInput.value.trim()) {
                m_autoRetryUid = uidText(uid, uid.length);
                uidInput.value = m_autoRetryUid;
            }
            var error = (restoring ? '恢复失败：' : cardId ? '卡片已创建，封面上传失败：' : '创建失败：') + e.message;
            if (backup && m_backup === backup && m_backupRetryUid) {
                error += '。再次点击恢复会重试同一张卡';
            } else if (!restoring && m_autoRetryUid && uidInput.value === m_autoRetryUid) {
                error += '。已保留本次 UID，重试时保留该值，清空则创建新卡';
            }
            setConnection(error);
            walletToast(error, true);
            if (cardId) {
                await refresh();
                if (version === m_connectionVersion) setConnection(error);
            }
        }
    }

    function bindButtons() {
        bindCoverEditor();
        var editDialog = $('wallet-ndef-edit-dialog');
        if (editDialog) {
            editDialog.addEventListener('cancel', function (e) {
                e.preventDefault();
                if (m_ndefEdit && !m_ndefEdit.saving) closeNdefEdit();
            });
            $('wallet-ndef-edit-cancel').addEventListener('click', closeNdefEdit);
            $('wallet-ndef-edit-save').addEventListener('click', saveNdefEdit);
            ['format', 'text', 'uri'].forEach(function (field) {
                $('wallet-ndef-edit-' + field).addEventListener('input', function () { syncNdefEdit(); });
            });
            var editFile = $('wallet-ndef-edit-file');
            editFile.addEventListener('change', function () { return readNdefEditFile(editFile); });
        }
        var refreshBtn = $('wallet-refresh');
        if (refreshBtn) refreshBtn.addEventListener('click', refresh);
        var createBtn = $('wallet-create');
        if (createBtn) createBtn.addEventListener('click', createCard);
        var uidInput = $('wallet-uid');
        if (uidInput) uidInput.addEventListener('input', function () {
            if (uidInput.value !== m_autoRetryUid) m_autoRetryUid = '';
        });
        ['wallet-content-kind', 'wallet-kind', 'wallet-ndef', 'wallet-uri'].forEach(function (id) {
            var input = $(id);
            if (input) input.addEventListener('input', syncCreateContent);
        });
        var ndefFile = $('wallet-ndef-file');
        if (ndefFile) ndefFile.addEventListener('change', function () { return readCreateFile(ndefFile); });
        var backupFile = $('wallet-backup-file');
        if (backupFile) backupFile.addEventListener('change', function () { return readBackupFile(backupFile); });
        syncCreateContent();
        var connectBtn = $('wallet-connect');
        if (connectBtn) connectBtn.addEventListener('click', function () {
            var nav = document.querySelector('.nav-item[data-page="bluetooth-page"]');
            if (nav) nav.click();
        });
        var list = $('wallet-list');
        if (list) list.addEventListener('change', function (e) {
            if (e.target.matches('select[data-wallet-write-mode]')) setWriteMode(e.target);
        });
        if (list) list.addEventListener('click', function (e) {
            var b = e.target.closest('button');
            if (!b) return;
            if (b.dataset.walletSelect) selectCard(parseInt(b.dataset.walletSelect, 10));
            else if (b.dataset.walletRename) renameCard(parseInt(b.dataset.walletRename, 10));
            else if (b.dataset.walletDelete) deleteCard(parseInt(b.dataset.walletDelete, 10));
            else if (b.dataset.walletCover) editCardCover(parseInt(b.dataset.walletCover, 10));
            else if (b.dataset.walletExport) exportNdef(Number(b.dataset.walletExport), Number(b.dataset.source));
            else if (b.dataset.walletBackup) exportBackup(Number(b.dataset.walletBackup));
            else if (b.dataset.walletEditNdef) openNdefEdit(Number(b.dataset.walletEditNdef));
        });
        var navWallet = document.querySelector('.nav-item[data-page="wallet-page"]');
        if (navWallet) navWallet.addEventListener('click', function () {
            if (connected()) refresh();
        });
        document.addEventListener('ark-device-state', function (e) {
            var on = e.detail && e.detail.connected;
            document.querySelectorAll('#wallet-page [data-ark-connected]').forEach(function (el) {
                el.disabled = !on;
            });
            coverSyncControls();
            if (on && document.getElementById('wallet-page').classList.contains('active')) refresh();
        });
    }

    function editCardCover(id) {
        coverOpenDialog('target', id);
    }

    document.addEventListener('DOMContentLoaded', bindButtons);
    window.NfcWallet = { refresh: refresh, setCapabilities: setCapabilities };
})();
