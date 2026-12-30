// Layout (and shortcut color) regression tests for web/index.html, run in headless Chromium
// against an in-process mock of the firmware's JSON API.
//
//   ./tools/test_web.sh          (or: node --test test/web/)
//
// The bug this guards: installed to an iPhone home screen (status bar style
// black-translucent, viewport-fit=cover), iOS draws the page under the status
// bar and dims a band that reaches ~32pt below the safe-area inset. A header
// placed just under the inset sat in that band and looked cut off. Chromium
// can't reproduce the dimming, but it can emulate the inset (CDP
// Emulation.setSafeAreaInsetsOverride), so the test checks geometry: nothing
// interactive may start above inset + TOP_CLEARANCE.

const { test, before, after } = require('node:test');
const assert = require('node:assert/strict');
const http = require('node:http');
const fs = require('node:fs');
const path = require('node:path');
const { chromium } = require('playwright');

const WEB = path.join(__dirname, '..', '..', 'web');
// Measured on an iPhone 11 home-screen install (iOS 26): the dimmed band ends
// ~32pt below the 48pt inset. 36 leaves a little margin. Only applies when
// there is an inset: a browser tab starts below the status bar already.
const TOP_CLEARANCE = 36;
const minTopFor = dev => (dev.top > 0 ? dev.top + TOP_CLEARANCE : 0);

// Home-screen installs fill the whole screen, so viewport = screen size and
// the insets are the device's. Browser-tab cases have no top inset.
const DEVICES = [
  { name: 'iPhone SE home screen',         width: 375, height: 667, top: 20, bottom: 0 },
  { name: 'iPhone 11 home screen',         width: 414, height: 896, top: 48, bottom: 34 },
  { name: 'iPhone 13 home screen',         width: 390, height: 844, top: 47, bottom: 34 },
  { name: 'iPhone 15 Pro Max home screen', width: 430, height: 932, top: 59, bottom: 34 },
  { name: 'iPhone 13 Safari tab',          width: 390, height: 664, top: 0,  bottom: 0 },
  { name: 'Pixel 7 Chrome tab',            width: 412, height: 839, top: 0,  bottom: 0 },
];

const SIX_SHORTCUTS = ['Netflix', 'YouTube', 'Spotify', 'HBO Max', 'Tv4', 'Amazon Prime']
  .map(label => ({ label, app_id: `https://example.com/${label.replace(/\W/g, '')}` }));
const TEN_SHORTCUTS = Array.from({ length: 10 }, (_, i) => ({ label: `App ${i + 1}`, app_id: `app${i}://` }));

let server, base, browser;
const mock = { state: 'connected', shortcuts: SIX_SHORTCUTS };

function status() {
  const s = { paired: true, connected: true, state: 'connected', power: 'on',
    volume: { level: 0, max: 0, muted: false }, samsung: { connected: true }, version: '0.0.0' };
  if (mock.state === 'pairing') Object.assign(s, { paired: false, connected: false, state: 'wait_code', power: 'unknown' });
  if (mock.state === 'reconnecting') Object.assign(s, { connected: false, state: 'paired', power: 'unknown' });
  return s;
}

before(async () => {
  server = http.createServer((req, res) => {
    const url = new URL(req.url, 'http://x');
    const json = obj => { res.setHeader('Content-Type', 'application/json'); res.end(JSON.stringify(obj)); };
    if (url.pathname === '/api/status') return json(status());
    if (url.pathname === '/api/samsung/apps' && mock.appsStatus) { res.statusCode = mock.appsStatus; return res.end(); }
    if (url.pathname === '/api/samsung/apps') return json({ apps: [
      { name: 'Netflix', id: '3201907018807' }, { name: 'YouTube', id: '111299001912' }] });
    if (url.pathname === '/api/shortcuts' && req.method === 'POST') {
      let body = '';
      req.on('data', d => { body += d; });
      req.on('end', () => { mock.posted = JSON.parse(body); json({ ok: true }); });
      return;
    }
    if (url.pathname === '/api/shortcuts') return json({ items: mock.shortcuts });
    if (url.pathname === '/api/logs') return json({ text: '', next: 0, dropped: false });
    if (url.pathname.startsWith('/api/')) return json({ ok: true });
    const file = url.pathname === '/' ? 'index.html' : path.basename(url.pathname);
    fs.readFile(path.join(WEB, file), (err, data) => {
      if (err) { res.statusCode = 404; return res.end(); }
      res.end(data);
    });
  });
  await new Promise(r => server.listen(0, '127.0.0.1', r));
  base = `http://127.0.0.1:${server.address().port}/`;
  browser = await chromium.launch();
});

after(async () => {
  await browser?.close();
  server?.close();
});

async function open(dev) {
  const ctx = await browser.newContext({
    viewport: { width: dev.width, height: dev.height }, isMobile: true, hasTouch: true,
  });
  const page = await ctx.newPage();
  const cdp = await ctx.newCDPSession(page);
  await cdp.send('Emulation.setSafeAreaInsetsOverride', {
    insets: { top: dev.top, bottom: dev.bottom, left: 0, right: 0 },
  });
  await page.goto(base);
  // first /api/status + /api/shortcuts round trips render the real state
  await page.waitForFunction(() => document.getElementById('statustext').textContent !== 'connecting…'
    || document.body.classList.contains('pairing'));
  await page.waitForTimeout(100);
  return { ctx, page };
}

// Rects of everything the user reads or taps, at scroll position 0.
const visibleRects = (page, selector) => page.evaluate(sel => {
  return [...document.querySelectorAll(sel)]
    .filter(el => el.offsetParent !== null && getComputedStyle(el).visibility !== 'hidden')
    .map(el => {
      const r = el.getBoundingClientRect();
      return { id: el.id || el.getAttribute('aria-label') || el.textContent.trim(), top: r.top, bottom: r.bottom, left: r.left, right: r.right };
    });
}, selector);

const pageMetrics = page => page.evaluate(() => ({
  scrollHeight: document.scrollingElement.scrollHeight,
  scrollWidth: document.scrollingElement.scrollWidth,
  innerHeight, innerWidth,
}));

for (const dev of DEVICES) {
  for (const state of ['connected', 'pairing', 'reconnecting']) {
    test(`${dev.name} / ${state}: header clears the status bar band`, async () => {
      mock.state = state;
      mock.shortcuts = SIX_SHORTCUTS;
      const { ctx, page } = await open(dev);
      try {
        const minTop = minTopFor(dev);
        for (const r of await visibleRects(page, '#topbar #statusline, #topbar button, #pair')) {
          assert.ok(r.top >= minTop,
            `${r.id} starts at y=${r.top.toFixed(1)}, inside the status-bar band (needs >= ${minTop})`);
        }
        const m = await pageMetrics(page);
        assert.ok(m.scrollWidth <= m.innerWidth, `horizontal overflow: ${m.scrollWidth} > ${m.innerWidth}`);
      } finally {
        await ctx.close();
      }
    });
  }

  test(`${dev.name}: remote with 6 shortcuts fits one screen`, async () => {
    mock.state = 'connected';
    mock.shortcuts = SIX_SHORTCUTS;
    const { ctx, page } = await open(dev);
    try {
      const m = await pageMetrics(page);
      assert.ok(m.scrollHeight <= m.innerHeight,
        `page scrolls: content ${m.scrollHeight}px tall in a ${m.innerHeight}px viewport`);
      const maxBottom = dev.height - dev.bottom;
      for (const r of await visibleRects(page, '#controls button')) {
        assert.ok(r.bottom <= maxBottom, `${r.id} ends at y=${r.bottom.toFixed(1)}, below ${maxBottom}`);
      }
    } finally {
      await ctx.close();
    }
  });

  test(`${dev.name}: 10 shortcuts scroll without the header riding under the status bar`, async () => {
    mock.state = 'connected';
    mock.shortcuts = TEN_SHORTCUTS;
    const { ctx, page } = await open(dev);
    try {
      const m = await pageMetrics(page);
      assert.ok(m.scrollWidth <= m.innerWidth, `horizontal overflow: ${m.scrollWidth} > ${m.innerWidth}`);
      const minTop = minTopFor(dev);
      const atTop = await visibleRects(page, '#topbar #statusline, #topbar button');
      for (const r of atTop) {
        assert.ok(r.top >= minTop, `${r.id} starts at y=${r.top.toFixed(1)} (needs >= ${minTop})`);
      }
      // The header must scroll away with the page, not stay pinned near
      // y=0 (sticky/fixed), where it would sit under the status bar.
      const scrolled = await page.evaluate(() => { window.scrollTo(0, 99999); return scrollY; });
      const after = await visibleRects(page, '#topbar #statusline, #topbar button');
      after.forEach((r, i) => {
        assert.ok(Math.abs(r.top - (atTop[i].top - scrolled)) < 1,
          `${r.id} didn't scroll with the page (y=${r.top.toFixed(1)} after scrolling ${scrolled}px)`);
      });
    } finally {
      await ctx.close();
    }
  });
}

// The full-screen panels (shortcut editor, log viewer) have their own top
// padding; #23 fixed only the remote and left them in the status-bar band.
for (const dev of DEVICES) {
  for (const [opener, header] of [['#editapps', '#editheader'], ['#logsbtn', '#logheader']]) {
    test(`${dev.name}: ${header} clears the status bar band`, async () => {
      mock.state = 'connected';
      mock.shortcuts = TEN_SHORTCUTS;
      const { ctx, page } = await open(dev);
      try {
        await page.click(opener);
        const minTop = minTopFor(dev);
        const sel = `${header} span, ${header} button`;
        const check = async when => {
          const rects = await visibleRects(page, sel);
          assert.ok(rects.length > 0, `${header} not visible`);
          for (const r of rects) {
            assert.ok(r.top >= minTop, `${when}: ${r.id} starts at y=${r.top.toFixed(1)} (needs >= ${minTop})`);
          }
        };
        await check('opened');
        // the editor scrolls with a sticky header; it must stay clear too
        await page.evaluate(() => document.querySelector('#editpanel').scrollTo(0, 99999));
        await check('scrolled');
      } finally {
        await ctx.close();
      }
    });
  }
}

test('button colors come from the device and Save sends them back', async () => {
  mock.state = 'connected';
  mock.posted = null;
  mock.shortcuts = [
    { label: 'Netflix', app_id: 'netflix://home', color: '#123456' },  // saved color beats the brand color
    { label: 'Old', app_id: 'old://' },                                // color only in this browser (older version)
    { label: 'SVT Play', app_id: 'market://launch?id=se.svt.android.svtplay' },  // brand color
    { label: 'Plain', app_id: 'plain://' },
  ];
  const { ctx, page } = await open(DEVICES[2]);
  try {
    await page.evaluate(() => localStorage.setItem('shortcutColors', JSON.stringify({ 'old://': '#abcdef', 'netflix://home': '#ffffff' })));
    await page.reload();
    await page.waitForFunction(() => document.querySelectorAll('#apps button').length === 4);
    const shown = await page.evaluate(() =>
      [...document.querySelectorAll('#apps button')].map(b => b.style.getPropertyValue('--btncolor')));
    assert.deepEqual(shown, ['#123456', '#abcdef', '#00862f', '']);

    await page.click('#editapps');
    await page.locator('#editlist input[type=color]').first().fill('#654321');
    await page.click('#editsave');
    await page.waitForFunction(() => !document.querySelector('#editpanel').classList.contains('visible'));
    assert.deepEqual(mock.posted.items.map(i => i.color), ['#654321', '#abcdef', '#00862f', undefined]);
    assert.equal(await page.evaluate(() => localStorage.getItem('shortcutColors')), null);
  } finally {
    await ctx.close();
  }
});

test('Samsung app picker adds a samsung:<id> shortcut', async () => {
  mock.state = 'connected';
  mock.shortcuts = [{ label: 'Netflix', app_id: 'samsung:3201907018807' }];
  mock.posted = null;
  const { ctx, page } = await open(DEVICES[2]);
  try {
    await page.click('#editapps');
    await page.click('#editsamsung');
    // Netflix is already a shortcut, so only YouTube can be added
    assert.equal(await page.isDisabled('button[aria-label="Added Netflix"]'), true);
    await page.click('button[aria-label="Add YouTube"]');
    assert.equal(await page.isDisabled('button[aria-label="Added YouTube"]'), true);
    await page.click('#editsave');
    await page.waitForFunction(() => !document.getElementById('editpanel').classList.contains('visible'));
    assert.deepEqual(mock.posted.items.map(i => i.app_id), ['samsung:3201907018807', 'samsung:111299001912']);
  } finally {
    await ctx.close();
  }
});

test('Samsung app picker asks to allow the remote on the TV when it gets 504', async () => {
  mock.state = 'connected';
  mock.shortcuts = SIX_SHORTCUTS;
  mock.appsStatus = 504;
  const { ctx, page } = await open(DEVICES[2]);
  try {
    await page.click('#editapps');
    await page.click('#editsamsung');
    await page.waitForFunction(() => document.getElementById('editsamsung').textContent === 'Try again');
    assert.match(await page.textContent('#samsungpick'), /Choose Allow on the TV/);
  } finally {
    mock.appsStatus = 0;
    await ctx.close();
  }
});
