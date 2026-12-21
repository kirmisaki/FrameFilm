// Simulated BLE integration for FRAMEFILMINK: Ark-parity pages open by capability.
// Run with a tools/ HTTP server at 127.0.0.1:8768 and Playwright available.
const { chromium } = require('playwright');
const assert = require('node:assert/strict');
const { mockBluetooth } = require('./ark-browser.test.cjs');

(async () => {
    const browser = await chromium.launch({ headless: true, channel: 'msedge' });
    try {
        const page = await browser.newPage({ viewport: { width: 1440, height: 1000 }, reducedMotion: 'reduce' });
        const errors = [];
        page.on('pageerror', error => errors.push(error.message));
        await page.route(/fonts\.(googleapis|gstatic)\.com/, route => route.abort());
        await page.addInitScript(mockBluetooth, 'FRAMEFILMINK-测试');
        await page.goto('http://127.0.0.1:8768/ForFilm/', { waitUntil: 'networkidle' });
        await page.locator('#scan-button').click();
        await page.waitForFunction(() => window.ArkDevice && ArkDevice.connected());
        assert.equal(await page.evaluate(() => currentDeviceType), 'FRAMEFILMINK');

        // 通行证 / 动画 / 遥控 / 时间同步 / 系统设置与 Ark 同样按 app 框架能力开放
        assert(await page.evaluate(() => document.body.classList.contains('show-ark-tabs')));
        assert.equal(await page.locator('.nav-item[data-page="pass-page"]').isVisible(), true);
        assert(await page.evaluate(() => document.body.classList.contains('show-anim-tab')));
        assert.equal(await page.locator('#ark-pass-connection').textContent().then(t => t.includes('Ink')), true);
        assert.equal(await page.evaluate(() => document.getElementById('remote-section').style.display), '');
        assert.equal(await page.evaluate(() => document.getElementById('time-sync-section').style.display), '');
        assert.equal(await page.locator('#ark-system-section').isHidden(), false);
        assert.equal(await page.locator('#ark-system-title').textContent(), 'Ink');
        assert.equal(await page.locator('#ark-reconnect-button').isDisabled(), false);

        // Ink 同屏支持 8bpp 选项；串口烧录默认预选 Ink 家族
        assert.equal(await page.evaluate(() =>
            document.querySelector('#ditherType option[value="colorFast55"]').disabled), false);
        assert.equal(await page.locator('#fw-online-family').inputValue(), 'ink');
        assert.deepEqual(await page.locator('#fw-online-target option').allTextContents(), ['Ink N4R2', 'Ink N16R8']);

        // 明日方舟主题仅属于 Ark 皮肤
        assert.equal(await page.evaluate(() => document.body.classList.contains('theme-ark')), false);

        // 通行证编辑与设备页面切换共用同一条 Ink 连接
        await page.locator('[data-page="pass-page"]').click();
        await page.locator('#ark-pass-open').click();
        await page.waitForFunction(() => window.mockArk.app === 6 && !ArkDevice.busy());
        await page.locator('[data-page="config-page"]').click();
        await page.locator('#ark-open-settings').click();
        await page.waitForFunction(() => window.mockArk.app === 4 && !ArkDevice.busy());
        assert.deepEqual(errors, []);
        console.log('PASS Ink simulated BLE integration: device type, pages, capabilities, serial family preselect.');
    } finally { await browser.close(); }
})().catch(error => { console.error(error); process.exitCode = 1; });
