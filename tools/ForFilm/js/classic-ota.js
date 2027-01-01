/**
 * 经典固件（frame_film）在线版本检查：0x56 BUILD_INFO_GET + 0x5D 硬件识别。
 *
 * 只做“读当前构建 → 与 GitHub 发布清单对比 → 预置 OTA 数据”；真正的传输仍走
 * 现有的 0x10~0x13 BLE OTA 通道（startOtaUpgrade）。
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
        var match = /^(pro|still)-(n4r2|n16r8)$/.exec(targetId || '');
        if (!match) return null;
        var model = match[1];
        var panel = typeof currentPanelId === 'number' ? currentPanelId : 0;
        var screen = root.ClassicFirmware.screenOf(panel, model);
        if (!screen) return null;
        return root.ClassicFirmware.target(match[2], screen.screen, model);
    }

    async function check() {
        if (typeof isClassicFilmDevice !== 'function' || !isClassicFilmDevice()) return;
        if (!device || !device.gatt || !device.gatt.connected) {
            showMessage('请先连接设备', 'error');
            return;
        }
        if (!root.ClassicFirmware) {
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
            var targetId = hardwareTarget(hardware);
            if (sizeEl) {
                sizeEl.textContent = '当前 ' + build.version + ' · ' + build.elfSha256.slice(0, 12) + '…';
            }

            var expected = expectedTarget(targetId);
            if (!expected) {
                note('当前构建 ' + build.version + '（' + build.elfSha256.slice(0, 12) +
                    '…）；自动检查更新暂只支持 Pro / Still 机型。');
                return;
            }

            note(expected.label + ' · 正在检查' +
                (channel() === 'ci' ? ' CI 最新构建' : ' GitHub 正式发布') + '…');
            var release = await root.ClassicFirmware.latest(channel());
            var manifest = await root.ClassicFirmware.readManifest(release, expected.model);
            var item = root.ClassicFirmware.selectOta(release, manifest, expected);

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
                bytes = await root.ClassicFirmware.download(item);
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

            await root.ClassicFirmware.verifyBytes(bytes, item);
            var image = await root.ClassicFirmware.inspectApp(bytes);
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

    root.ClassicOta = { check: check };

    /* OTA 检查按钮统一入口：Ark / Ink 走 0x56 + 校验 OTA，经典固件走本地清单对比 */
    root.otaCheck = function () {
        if (typeof currentDeviceType !== 'undefined' &&
            (currentDeviceType === 'FRAMEFILMARK' || currentDeviceType === 'FRAMEFILMINK') &&
            root.ArkOta) {
            return root.ArkOta.check();
        }
        if (typeof currentDeviceType !== 'undefined' && currentDeviceType === 'FRAMEFILMBLUINK' &&
            root.BluInkOta) {
            return root.BluInkOta.check();
        }
        if (typeof isClassicFilmDevice === 'function' && isClassicFilmDevice() &&
            root.ClassicOta) {
            return root.ClassicOta.check();
        }
    };
})(window);
