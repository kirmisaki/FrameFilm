/**
 * blu-ink 在线版本检查：0x56 BUILD_INFO_GET + 0x5D 硬件识别。
 *
 * 与经典固件流程一致：读当前构建 → 与发布清单对比 → 预置 OTA 数据；
 * 传输仍走现有 0x10~0x13 BLE OTA 通道（startOtaUpgrade）。
 */
(function (root) {
    'use strict';

    function note(message) {
        var el = document.getElementById('ark-ota-online-status');
        if (el) el.textContent = message;
    }

    function channel() {
        var el = document.getElementById('ark-ota-channel');
        return el && el.value === 'ci' ? 'ci' : 'formal';
    }

    function u32be(bytes, offset) {
        return (((bytes[offset] << 24) | (bytes[offset + 1] << 16) |
                 (bytes[offset + 2] << 8) | bytes[offset + 3]) >>> 0);
    }

    /* 0x56 回包：status(1) + otaMax(4) + elfSha256(32) + version\0 + project\0 */
    function parseBuild(payload) {
        if (!payload || payload.length < 39 || payload[0] !== 1)
            throw new Error('构建信息格式无效');
        var sha = '';
        for (var i = 5; i < 37; i++) sha += payload[i].toString(16).padStart(2, '0');
        var nul = payload.indexOf(0, 37);
        if (nul < 0) throw new Error('构建信息缺少版本结束符');
        var version = '';
        for (var j = 37; j < nul; j++) version += String.fromCharCode(payload[j]);
        return { otaMax: u32be(payload, 1), elfSha256: sha, version: version };
    }

    /* 0x5D 回包：status(1) + chip(2) + rev(2) + flash(4) + psram(4) + bus(1) + target\0 */
    function hardwareTarget(payload) {
        if (!payload || payload.length < 15 || payload[0] !== 1) return '';
        var target = '';
        for (var i = 14; i < payload.length && payload[i] !== 0; i++) {
            target += String.fromCharCode(payload[i]);
        }
        return target;
    }

    function expectedTarget(targetId) {
        var fw = root.BluInkFirmware;
        if (!fw) return null;
        /* 单板机型：优先按 0x5D 的目标校验，读不到时回落到唯一目标 */
        return fw.target(targetId) || (fw.targets && fw.targets[0]) || null;
    }

    async function check() {
        if (typeof currentDeviceType === 'undefined' || currentDeviceType !== 'FRAMEFILMBLUINK') return;
        if (!device || !device.gatt || !device.gatt.connected) {
            showMessage('请先连接设备', 'error');
            return;
        }
        if (!root.BluInkFirmware) {
            showMessage('固件清单模块未加载', 'error');
            return;
        }

        var sizeEl = document.getElementById('ota-file-size');
        var link = document.getElementById('ark-ota-download-link');
        if (link) {
            link.hidden = true;
            link.removeAttribute('href');
        }
        window.selectedOtaData = null;

        note('正在读取设备构建信息…');
        try {
            var build = parseBuild(await requestClassic(BLE_FILM_TRANS_CH_BUILD_INFO_GET, null, 3000));
            var hardware = await requestClassic(BLE_FILM_TRANS_CH_HARDWARE_INFO_GET, null, 3000)
                .catch(function () { return null; });
            var expected = expectedTarget(hardwareTarget(hardware));
            if (!expected) throw new Error('无法确认 blu-ink 硬件目标');
            if (sizeEl) {
                sizeEl.textContent = '当前 ' + build.version + ' · ' + build.elfSha256.slice(0, 12) + '…';
            }

            note(expected.label + ' · 正在检查' +
                (channel() === 'ci' ? ' CI 最新构建' : ' GitHub 正式发布') + '…');
            var release = await root.BluInkFirmware.latest(channel());
            var manifest = await root.BluInkFirmware.readManifest(release);
            var item = root.BluInkFirmware.selectOta(release, manifest, expected);

            if (item.elfSha256 === build.elfSha256) {
                note(expected.label + ' · 已是最新 ' + item.version + '（' + item.tag + '）');
                return;
            }
            if (item.size > build.otaMax) {
                throw new Error('新固件超出当前设备的 OTA 分区容量');
            }

            note(expected.label + ' · 发现 ' + item.version + '，正在下载…');
            var bytes;
            try {
                bytes = await root.BluInkFirmware.download(item);
            } catch (error) {
                if (link && item.url) {
                    link.href = item.url;
                    link.hidden = false;
                }
                if (error && error.name === 'DownloadUnavailable') {
                    throw new Error(error.message + '；可用上方链接下载后点「选择文件」');
                }
                throw error;
            }

            await root.BluInkFirmware.verifyBytes(bytes, item);
            var image = await root.BluInkFirmware.inspectApp(bytes);
            if (image.elfSha256 !== item.elfSha256) {
                throw new Error('镜像 ELF 指纹与发布清单不一致');
            }

            window.selectedOtaData = bytes;
            if (sizeEl) {
                sizeEl.textContent = '待升级: ' + item.version + ' · ' + bytes.length + ' 字节';
            }
            note(expected.label + ' · ' + item.tag + ' · 点击「开始升级」。');
            showMessage('发现新版本 ' + item.version + '，点击「开始升级」', 'info');
        } catch (error) {
            var message = error && error.message ? error.message : String(error);
            note('检查更新失败：' + message);
            showMessage('检查更新失败：' + message, 'error');
        }
    }

    root.BluInkOta = { check: check };
})(window);
