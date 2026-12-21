// Ark / Ink firmware family, manifest and flash verification contracts.
const test = require('node:test');
const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const fs = require('node:fs');
const vm = require('node:vm');
const path = require('node:path');

const source = fs.readFileSync(path.join(__dirname, '../js/ark-firmware.js'), 'utf8');
const MIB = 1024 * 1024;
const sha = bytes => crypto.createHash('sha256').update(bytes).digest('hex');

function load() {
    const window = {};
    const context = vm.createContext({
        window, crypto: crypto.webcrypto, Uint8Array, DataView, TextDecoder, TextEncoder,
        Object, Number, Map, Array, Date, JSON, Error, Promise, RegExp, String, ArrayBuffer
    });
    vm.runInContext(source, context);
    return window;
}

function appBytes(target, project = 'frame_film_ark', version = '1.0.0') {
    const app = new Uint8Array(368), view = new DataView(app.buffer);
    app[0] = 0xe9; app[1] = 1;
    view.setUint16(12, 9, true);
    view.setUint32(28, 320, true);
    view.setUint32(32, 0xabcd5432, true);
    const text = (s, offset) => app.set(new TextEncoder().encode(s), offset);
    text(version, 48); text(project, 80);
    app.set(new Uint8Array(32).fill(17), 176);
    text('FFARKHW1', 288); app[296] = 1; app[297] = 64;
    view.setUint16(298, 9, true);
    view.setUint32(300, target.flashBytes, true);
    view.setUint32(304, target.psramBytes, true);
    app[308] = target.psramBus === 'octal' ? 2 : 1;
    text(target.targetId, 312);
    app[367] = app.subarray(32, 352).reduce((sum, byte) => sum ^ byte, 0xef);
    return app;
}

function merged(app) {
    const bytes = new Uint8Array(0x30000 + app.length);
    bytes[0] = 0xe9; bytes[12] = 9;
    bytes[0x8000] = 0xaa; bytes[0x8001] = 0x50;
    bytes.set(app, 0x30000);
    return bytes;
}

function buildBytes(project) {
    const version = '1.0.0';
    const value = new Uint8Array(1 + 4 + 32 + version.length + 1 + project.length + 1);
    value[0] = 1;
    new DataView(value.buffer).setUint32(1, 0x100000, true);
    value.set(new Uint8Array(32).fill(7), 5);
    value.set(new TextEncoder().encode(version + '\0' + project + '\0'), 37);
    return value;
}

function manifestEntry(hardware, app) {
    const elf = Array.from(app.subarray(176, 208), byte => byte.toString(16).padStart(2, '0')).join('');
    return {
        targetId: hardware.targetId, chipId: hardware.chipId, flashBytes: hardware.flashBytes,
        psramBytes: hardware.psramBytes, psramBus: hardware.psramBus,
        asset: hardware.otaName, size: app.length, sha256: sha(app),
        elfSha256: elf, displayVersion: '1.0.0'
    };
}

test('Ink targets share hardware ids but use Ink labels and asset names', () => {
    const { ArkFirmware: fw } = load();
    const ink = fw.target('ark-esp32s3-n4r2', 'ink');
    assert.equal(ink.label, 'Ink N4R2');
    assert.equal(ink.family, 'ink');
    assert.equal(ink.project, 'frame_film_ink');
    assert.equal(ink.otaName, 'frame_film_ink-n4r2.bin');
    assert.equal(ink.flashName, 'frame_film_ink-n4r2-flash.bin');
    assert.equal(fw.target('ark-esp32s3-n4r2').label, 'Ark N4R2');
    assert.deepEqual([...fw.targetsFor('ink')].map(t => t.label), ['Ink N4R2', 'Ink N16R8']);
    assert.deepEqual(Array.from(fw.targets, t => t.label), ['Ark N4R2', 'Ark N16R8']);
    assert.equal(fw.familyOfProject('frame_film_ink'), 'ink');
    assert.equal(fw.familyOfProject('frame_film_ark'), 'ark');
    assert.equal(fw.familyOfProject('frame_film_other'), null);
});

test('parseBuild identifies Ark and Ink by project name and rejects unknown projects', () => {
    const { ArkFirmware: fw } = load();
    const ink = fw.parseBuild(buildBytes('frame_film_ink'));
    assert.equal(ink.family, 'ink');
    assert.equal(ink.project, 'frame_film_ink');
    const ark = fw.parseBuild(buildBytes('frame_film_ark'));
    assert.equal(ark.family, 'ark');
    assert.throws(() => fw.parseBuild(buildBytes('frame_film_other')), /构建指纹/);
});

test('inspectApp accepts Ink OTA images and reports their family', async () => {
    const { ArkFirmware: fw } = load();
    const inkTarget = fw.target('ark-esp32s3-n4r2', 'ink');
    const app = appBytes(inkTarget, 'frame_film_ink', '1.0.0');
    const image = await fw.inspectApp(app);
    assert.equal(image.family, 'ink');
    assert.equal(image.project, 'frame_film_ink');
    assert.equal(image.targetId, 'ark-esp32s3-n4r2');
    assert.equal(image.elfSha256, '11'.repeat(32));
    assert.equal(image.displayVersion, '1.0.0');
    const other = appBytes(inkTarget, 'frame_film_other');
    await assert.rejects(fw.inspectApp(other), /Ark \/ Ink ESP32-S3 OTA/);
});

test('selectOta validates the Ink manifest project and asset metadata', async () => {
    const { ArkFirmware: fw } = load();
    const hardware = fw.target('ark-esp32s3-n4r2', 'ink');
    const app = appBytes(hardware, 'frame_film_ink');
    const release = {
        tag_name: 'ark-ci-latest', body: '',
        assets: [{ id: 1, name: hardware.otaName, size: app.length, digest: 'sha256:' + sha(app) }]
    };
    const manifest = { schemaVersion: 1, project: 'frame_film_ink', firmwares: [manifestEntry(hardware, app)] };
    const item = fw.selectOta(release, manifest, hardware);
    assert.equal(item.project, 'frame_film_ink');
    assert.equal(item.family, 'ink');
    assert.equal(item.targetId, hardware.targetId);
    assert.equal(item.elfSha256, '11'.repeat(32));
    const wrongProject = { ...manifest, project: 'frame_film_ark' };
    assert.throws(() => fw.selectOta(release, wrongProject, hardware), /固件发布清单格式无效/);
});

test('selectFlash and verifyFlash keep Ark and Ink projects apart', async () => {
    const { ArkFirmware: fw } = load();
    const inkTarget = fw.target('ark-esp32s3-n4r2', 'ink');
    const arkTarget = fw.target('ark-esp32s3-n4r2');
    const inkApp = appBytes(inkTarget, 'frame_film_ink');
    const arkApp = appBytes(arkTarget, 'frame_film_ark');
    const inkMerged = merged(inkApp);
    const arkMerged = merged(arkApp);
    const release = {
        tag_name: 'ark-test',
        assets: [
            { id: 1, name: inkTarget.flashName, size: inkMerged.length, digest: 'sha256:' + sha(inkMerged) },
            { id: 2, name: arkTarget.flashName, size: arkMerged.length, digest: 'sha256:' + sha(arkMerged) }
        ]
    };
    const inkItem = fw.selectFlash(release, inkTarget);
    assert.equal(inkItem.family, 'ink');
    assert.equal(inkItem.project, 'frame_film_ink');
    assert.equal(inkItem.name, 'frame_film_ink-n4r2-flash.bin');
    const arkItem = fw.selectFlash(release, arkTarget);
    assert.equal(arkItem.family, 'ark');
    assert.equal(arkItem.project, 'frame_film_ark');
    await fw.verifyFlash(inkMerged, inkItem);
    await fw.verifyFlash(arkMerged, arkItem);
    await assert.rejects(fw.verifyFlash(inkMerged, { ...arkItem, size: inkMerged.length, sha256: sha(inkMerged) }),
        /项目/);
    await assert.rejects(fw.verifyFlash(arkMerged, { ...inkItem, size: arkMerged.length, sha256: sha(arkMerged) }),
        /项目/);
});

test('readManifest reads the Ink body block and falls back to the Ink asset', async () => {
    const { ArkFirmware: fw } = load();
    const manifest = { schemaVersion: 1, project: 'frame_film_ink', firmwares: [] };
    const release = {
        tag_name: 'ark-ci-latest',
        body: 'CI notes\n\n<!-- framefilm-ink-firmware:v1\n' + JSON.stringify(manifest) + '\n-->\n',
        assets: [{ id: 9, name: 'framefilm-ink-firmware.json', size: 20 }]
    };
    assert.deepEqual(await fw.readManifest(release, 'ink'), manifest);
    const arkOnly = {
        tag_name: 'ark-ci-latest',
        body: '<!-- framefilm-ark-firmware:v1\n{"schemaVersion":1}\n-->',
        assets: [{ id: 9, name: 'framefilm-ink-firmware.json', size: 20 }]
    };
    await assert.rejects(fw.readManifest(arkOnly, 'ink'), /未提供网页可读取的固件清单/);
});

test('latestFor routes Ark and Ink to their own mirror catalog channels', async () => {
    const window = load();
    const calls = [];
    window.FirmwareMirror = {
        release: async channel => {
            calls.push(channel);
            return { tag_name: 'mirror-' + channel, assets: [] };
        }
    };
    const fw = window.ArkFirmware;
    assert.equal((await fw.latestFor('formal', 'ark')).tag_name, 'mirror-arkFormal');
    assert.equal((await fw.latestFor('ci', 'ark')).tag_name, 'mirror-arkCi');
    assert.equal((await fw.latestFor('formal', 'ink')).tag_name, 'mirror-inkFormal');
    assert.equal((await fw.latestFor('ci', 'ink')).tag_name, 'mirror-inkCi');
    assert.deepEqual(calls, ['arkFormal', 'arkCi', 'inkFormal', 'inkCi']);
});
