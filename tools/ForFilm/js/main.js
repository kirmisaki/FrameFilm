// 页面导航：切换页面 + 同步头部标题
/* ForFilm 网页版本号：发布时手动递增 */
var APP_VERSION = '1.0.0';
/* 提交号：优先从 GitHub API 读取 main 的最新提交，离线/限流时用下面的回退值 */
var APP_REPO = 'kirmisaki/FrameFilm';
var APP_COMMIT_FALLBACK = '0c4b730';

var PAGE_TITLES = {
    'bluetooth-page': '设备连接',
    'frame-page': 'Frame 制作',
    'convert-page': '照片转换',
    'anim-page': '动画工坊',
    'pass-page': '个人通行证',
    'config-page': '设备设置'
};

function initNavigation() {
    const navItems = document.querySelectorAll('.nav-item');
    const pages = document.querySelectorAll('.page');
    const titleEl = document.getElementById('appTitle');
    const scroller = document.getElementById('page-content');

    navItems.forEach(item => {
        item.addEventListener('click', function (e) {
            e.preventDefault();
            const pageId = this.getAttribute('data-page');
            if (!pageId) return;

            navItems.forEach(nav => nav.classList.remove('active'));
            this.classList.add('active');

            pages.forEach(page => page.classList.remove('active'));
            const target = document.getElementById(pageId);
            if (target) target.classList.add('active');

            if (titleEl && PAGE_TITLES[pageId]) {
                titleEl.textContent = PAGE_TITLES[pageId];
            }
            if (scroller) scroller.scrollTop = 0;
            window.scrollTo(0, 0);
            // 进入设备设置页时读取一次系统设置（0x6F）；未连接或旧固件会静默失败
            if (pageId === 'config-page' && typeof loadDeviceSettings === 'function' &&
                typeof device !== 'undefined' && device && device.gatt && device.gatt.connected) {
                loadDeviceSettings();
            }
        });
    });
}

/* 页脚提交号：先显示内置回退值，联网成功后再替换为仓库最新提交 */
async function syncCommitId() {
    const el = document.getElementById('appCommit');
    let sha = APP_COMMIT_FALLBACK;
    try {
        const rsp = await fetch('https://api.github.com/repos/' + APP_REPO + '/commits/main', {
            headers: { Accept: 'application/vnd.github+json' }
        });
        if (!rsp.ok) throw new Error('HTTP ' + rsp.status);
        const data = await rsp.json();
        if (data && typeof data.sha === 'string' && data.sha) sha = data.sha.slice(0, 7);
    } catch (e) { /* 离线或接口受限时保留回退值 */ }
    if (!el) return;
    el.textContent = sha;
    el.href = 'https://github.com/' + APP_REPO + '/commit/' + sha;
}

/* 可折叠卡片：默认只显示标题，点标题或右侧箭头展开 / 收起 */
function initFoldCards() {
    const cards = document.querySelectorAll('.card--fold');
    cards.forEach(function(card) {
        const title = card.querySelector('.card__title');
        if (!title || title.querySelector('.card__fold')) return;

        /* 箭头用真正的 button：标题栏里已有按钮时，键盘用户也能展开 */
        const fold = document.createElement('button');
        fold.type = 'button';
        fold.className = 'card__fold';
        fold.setAttribute('aria-expanded', 'false');
        fold.setAttribute('aria-label', '展开');
        fold.innerHTML = '<svg class="ic" viewBox="0 0 24 24"><use href="#i-chevron"/></svg>';
        title.appendChild(fold);

        fold.addEventListener('click', function(e) {
            e.stopPropagation();
            toggleFoldCard(card);
        });

        title.addEventListener('click', function(e) {
            /* 标题栏里的按钮 / 下拉框保持原行为，不触发折叠 */
            if (e.target.closest('button, a, select, input, label')) return;
            toggleFoldCard(card);
        });
    });
}

function toggleFoldCard(card) {
    if (!card) return;
    const open = card.classList.toggle('is-open');
    const fold = card.querySelector('.card__title .card__fold');
    if (!fold) return;
    fold.setAttribute('aria-expanded', open ? 'true' : 'false');
    fold.setAttribute('aria-label', open ? '收起' : '展开');
}

// 初始化应用
function initApp() {
    const versionEl = document.getElementById('appVersion');
    if (versionEl) versionEl.textContent = 'v' + APP_VERSION;
    syncCommitId();
    initNavigation();
    initBluetooth();
    initUsb();
    initKeyboardSetting();
    initGamepad();
    initFoldCards();
    initConvertTool();
}

// 页面加载完成后初始化
window.addEventListener('DOMContentLoaded', initApp);
