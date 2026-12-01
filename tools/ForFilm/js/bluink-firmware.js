/* FrameFilm blu-ink firmware release rules shared by the serial flash page. */
(function (root) {
    'use strict';

    const repo = 'kirmisaki/FrameFilm';
    const api = 'https://api.github.com/repos/' + repo + '/releases';
    const project = 'blu_ink';
    const model = 'blu_ink';
    const mib = 1024 * 1024;
    const shaPattern = /^[0-9a-f]{64}$/i;
    const digestPattern = /^sha256:[0-9a-f]{64}$/i;
    const appOffset = 0x30000;
    const otaName = 'blu_ink-ota.bin';
    const flashName = 'blu_ink-flash.bin';

    const targetInfo = Object.freeze({
        variant: 'n4r2', targetId: 'blu-ink-n4r2',
        label: 'blu-ink · 4 MB Flash / 2 MB PSRAM',
        flashBytes: 4 * mib, psramBytes: 2 * mib, psramBus: 'quad', otaMax: 1536 * 1024,
        screen: 'e6-3.70-720x480', panelId: 2, width: 720, height: 480
    });
    const targets = Object.freeze([targetInfo]);

    const view = bytes => new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const hex = bytes => Array.from(bytes, byte => byte.toString(16).padStart(2, '0')).join('');
    const sha256 = async bytes => hex(new Uint8Array(await crypto.subtle.digest('SHA-256', bytes)));

    function text(bytes, start, end) {
        const data = bytes.subarray(start, end);
        const nul = data.indexOf(0);
        if (nul < 1 || data.subarray(0, nul).some(byte => byte < 32 || byte > 126)) {
            throw new Error('固件标识字符串格式无效');
        }
        return String.fromCharCode(...data.subarray(0, nul));
    }

    function target(targetId) {
        return targetInfo.targetId === targetId ? targetInfo : null;
    }

    function matches(entry) {
        return ['variant', 'flashBytes', 'psramBytes', 'psramBus',
            'screen', 'panelId', 'width', 'height'].every(key => entry[key] === targetInfo[key]);
    }

    async function inspectApp(bytes) {
        const dv = view(bytes);
        if (bytes.length < 352 || bytes[0] !== 0xe9 || bytes[1] < 1 || bytes[1] > 16 ||
            dv.getUint16(12, true) !== 9 || dv.getUint32(32, true) !== 0xabcd5432 ||
            text(bytes, 80, 112) !== project) {
            throw new Error('请选择 FrameFilm blu-ink 的 ESP32-S3 应用镜像');
        }
        const elfSha256 = hex(bytes.subarray(176, 208));
        if (/^0+$/.test(elfSha256)) throw new Error('固件缺少有效的 ELF 指纹');
        return { elfSha256, displayVersion: text(bytes, 48, 80) };
    }

    function latestFormal(releases) {
        if (!Array.isArray(releases)) throw new Error('GitHub 发布列表格式无效');
        return releases.filter(item => item && item.draft !== true && item.prerelease !== true &&
            typeof item.tag_name === 'string' && item.tag_name.startsWith('blu-ink-') &&
            Number.isFinite(Date.parse(item.published_at)))
            .sort((a, b) => Date.parse(b.published_at) - Date.parse(a.published_at))[0] || null;
    }

    async function latest(channel) {
        const ci = channel === 'ci';
        const mirrored = await root.FirmwareMirror?.release(ci ? 'bluinkCi' : 'bluinkFormal');
        if (mirrored) return mirrored;
        if (ci) {
            const response = await fetch(api + '/tags/bluink-ci-latest', { signal: AbortSignal.timeout(20000) });
            if (response.status === 404) throw new Error('暂无 blu-ink CI 构建');
            if (!response.ok) throw new Error('GitHub 发布查询失败（HTTP ' + response.status + '）');
            const release = await response.json();
            if (!release || release.draft === true) throw new Error('暂无 blu-ink CI 构建');
            return release;
        }
        const response = await fetch(api + '?per_page=100', { signal: AbortSignal.timeout(20000) });
        if (!response.ok) throw new Error('GitHub 发布查询失败（HTTP ' + response.status + '）');
        const release = latestFormal(await response.json());
        if (!release) throw new Error('暂无 blu-ink 正式固件发布');
        return release;
    }

    function asset(release, name) {
        const found = Array.isArray(release.assets) ? release.assets.filter(item => item?.name === name) : [];
        if (found.length !== 1 || !Number.isSafeInteger(found[0].size) || found[0].size <= 0 ||
            !Number.isSafeInteger(found[0].id) || found[0].id <= 0) {
            throw new Error('正式发布 ' + release.tag_name + ' 缺少有效的 ' + name);
        }
        const url = 'https://github.com/' + repo + '/releases/download/' +
            encodeURIComponent(release.tag_name) + '/' + name;
        return { ...found[0], url, tag: release.tag_name, mirrored: release.mirrored === true };
    }

    class DownloadUnavailable extends Error {
        constructor(message) { super(message); this.name = 'DownloadUnavailable'; }
    }

    async function readAsset(item) {
        try {
            if (item.mirrored) return await root.FirmwareMirror.download(item);
            const response = await fetch(api + '/assets/' + item.id, {
                headers: { Accept: 'application/octet-stream' },
                signal: AbortSignal.timeout(45000)
            });
            if (!response.ok || (response.url.startsWith('https://api.github.com/') &&
                /json/i.test(response.headers.get('content-type') || ''))) throw new Error();
            return new Uint8Array(await response.arrayBuffer());
        } catch {
            throw new DownloadUnavailable('浏览器无法直接读取附件，请下载后导入');
        }
    }

    async function verifyBytes(bytes, item) {
        if (bytes.length !== item.size || await sha256(bytes) !== item.sha256) {
            throw new Error('下载或导入的文件与发布的大小 / SHA-256 不一致');
        }
    }

    async function readManifest(release) {
        const item = asset(release, 'framefilm-bluink-firmware.json');
        const block = /<!-- framefilm-bluink-firmware:v1\r?\n([\s\S]*?)\r?\n-->/.exec(release.body || '');
        if (block) return JSON.parse(block[1]);
        let bytes;
        try {
            bytes = await readAsset(item);
        } catch (error) {
            if (!(error instanceof DownloadUnavailable)) throw error;
            throw new Error('该发行版未提供网页可读取的固件清单，可导入对应的本地完整镜像');
        }
        if (digestPattern.test(item.digest || '')) {
            await verifyBytes(bytes, { ...item, sha256: item.digest.slice(7).toLowerCase() });
        }
        return JSON.parse(new TextDecoder().decode(bytes));
    }

    function selectFlash(release, manifest, expected) {
        if (manifest?.schemaVersion !== 1 || manifest.project !== project ||
            manifest.model !== model || !Array.isArray(manifest.firmwares) ||
            manifest.firmwares.length !== 1) {
            throw new Error('固件发布清单格式无效');
        }
        const entry = manifest.firmwares[0];
        if (!expected || expected.targetId !== targetInfo.targetId || !matches(entry) ||
            entry.ota?.asset !== otaName || entry.flash?.asset !== flashName ||
            !Number.isSafeInteger(entry.flash.size) || entry.flash.size <= 0 ||
            !shaPattern.test(entry.flash.sha256 || '') ||
            !Number.isSafeInteger(entry.ota.size) || entry.ota.size <= 0 ||
            !shaPattern.test(entry.ota.sha256 || '') ||
            !shaPattern.test(entry.ota.elfSha256 || '') ||
            typeof entry.ota.version !== 'string') {
            throw new Error('固件清单的目标或指纹无效');
        }
        const flash = asset(release, entry.flash.asset);
        const ota = asset(release, entry.ota.asset);
        const flashSha = entry.flash.sha256.toLowerCase();
        const otaSha = entry.ota.sha256.toLowerCase();
        if (flash.size !== entry.flash.size || ota.size !== entry.ota.size ||
            (flash.digest && flash.digest.toLowerCase() !== 'sha256:' + flashSha) ||
            (ota.digest && ota.digest.toLowerCase() !== 'sha256:' + otaSha)) {
            throw new Error('固件清单与 GitHub 附件不一致');
        }
        return { ...flash, family: 'bluink', targetId: targetInfo.targetId,
            label: 'FrameFilm Blu-Ink · ' + targetInfo.label,
            variant: targetInfo.variant, screen: targetInfo.screen,
            flashBytes: targetInfo.flashBytes, psramBytes: targetInfo.psramBytes,
            psramBus: targetInfo.psramBus, panelId: targetInfo.panelId,
            width: targetInfo.width, height: targetInfo.height,
            sha256: flashSha, elfSha256: entry.ota.elfSha256.toLowerCase(),
            otaSize: entry.ota.size, version: entry.ota.version, tag: release.tag_name };
    }

    /* 选出本板匹配的 OTA（app-only）附件；校验规则与 selectFlash 一致。 */
    function selectOta(release, manifest, expected) {
        if (manifest?.schemaVersion !== 1 || manifest.project !== project ||
            manifest.model !== model || !Array.isArray(manifest.firmwares) ||
            manifest.firmwares.length !== 1) {
            throw new Error('固件发布清单格式无效');
        }
        const entry = manifest.firmwares[0];
        if (!expected || expected.targetId !== targetInfo.targetId || !matches(entry) ||
            entry.ota?.asset !== otaName ||
            !Number.isSafeInteger(entry.ota.size) || entry.ota.size <= 0 ||
            !shaPattern.test(entry.ota.sha256 || '') ||
            !shaPattern.test(entry.ota.elfSha256 || '') ||
            typeof entry.ota.version !== 'string') {
            throw new Error('固件清单的目标或指纹无效');
        }
        const ota = asset(release, entry.ota.asset);
        const otaSha = entry.ota.sha256.toLowerCase();
        if (ota.size !== entry.ota.size ||
            (ota.digest && ota.digest.toLowerCase() !== 'sha256:' + otaSha)) {
            throw new Error('固件清单与 GitHub 附件不一致');
        }
        return { ...ota, family: 'bluink', targetId: targetInfo.targetId,
            label: 'FrameFilm Blu-Ink · ' + targetInfo.label,
            variant: targetInfo.variant, screen: targetInfo.screen,
            flashBytes: targetInfo.flashBytes, psramBytes: targetInfo.psramBytes,
            psramBus: targetInfo.psramBus, panelId: targetInfo.panelId,
            width: targetInfo.width, height: targetInfo.height,
            sha256: otaSha, elfSha256: entry.ota.elfSha256.toLowerCase(),
            version: entry.ota.version, tag: release.tag_name };
    }

    async function verifyFlash(bytes, item) {
        await verifyBytes(bytes, item);
        if (bytes.length < appOffset + 352 || bytes[0] !== 0xe9 ||
            view(bytes).getUint16(12, true) !== 9 || bytes[0x8000] !== 0xaa || bytes[0x8001] !== 0x50) {
            throw new Error('文件不是 blu-ink 完整串口镜像');
        }
        if (item.otaSize && bytes.length < appOffset + item.otaSize) {
            throw new Error('完整镜像内的应用分区已截断');
        }
        const image = await inspectApp(bytes.subarray(appOffset));
        if (item.elfSha256 && image.elfSha256 !== item.elfSha256) {
            throw new Error('完整镜像内的应用构建指纹不匹配');
        }
    }

    root.BluInkFirmware = { repo, project, model, targets, target, inspectApp,
        latestFormal, latest, readManifest, selectFlash, selectOta, download: readAsset,
        verifyBytes, verifyFlash, DownloadUnavailable };
})(window);
