/* ink-app.js —— 应用状态、渲染循环、刷新提交、输入、控制面板
 *
 * 刷新提交是本原型的核心：每帧先画到「待提交」画布，再按残影预算决定刷新方式，
 * 然后模拟墨水屏的物理表现（局刷留残影、全刷黑闪清残影）。
 */
(function () {
  'use strict';
  var Ink = window.Ink, T = window.InkText, SC = window.InkScenes, AP = window.InkApps;
  var HOME = window.InkHome, QK = window.InkQuick;
  var W = Ink.W, H = Ink.H, TK = Ink.TOKEN;

  var screen = document.getElementById('screen');
  var sctx = screen.getContext('2d');
  var cur = Ink.makeCanvas(W, H), cctx = cur.getContext('2d');
  var prev = Ink.makeCanvas(W, H), pctx = prev.getContext('2d');
  var ghost = Ink.ghostCreate();
  var fullRect = { x: 0, y: 0, w: W, h: H };

  /* ADR-17：开机/返回根场景先到首页（不是直接进书架）；ADR-22：快捷面板紧跟待机，
   * 因为它就是在任意场景之上呼出的浮层，排在锁屏之后便于逐屏对照。 */
  var ORDER = ['home', 'library', 'reader', 'toc', 'bookmarks', 'settings', 'frontlight',
               'standby', 'quick', 'calendar', 'calculator', 'stats', 'viewer', 'files',
               'ota', 'edge'];
  var TITLES = {
    home: '首页', quick: '快捷面板',
    library: '书架', reader: '阅读', toc: '目录', bookmarks: '书签', settings: '设置',
    frontlight: '前光', standby: '待机', calendar: '日历', calculator: '计算器',
    stats: '统计', viewer: '看图', files: '文件导入', browser: '文件管理',
    ota: 'OTA', edge: '异常态'
  };
  /* 新模块单独缺失时也要能启动：用状态页说明缺口，而不是白屏或抛异常。 */
  function missingScene(name) {
    return {
      title: name, fullOnEnter: true,
      draw: function (ctx) {
        Ink.drawStatePage(ctx, 'error', name + ' 模块未载入', '请检查 index.html 的脚本顺序');
      },
      tap: function () { return false; }
    };
  }
  var SCENES = {
    home: (HOME && HOME.home) || missingScene('首页'),
    quick: (QK && QK.quick) || missingScene('快捷面板'),
    library: SC.library, reader: SC.reader, toc: SC.toc, bookmarks: SC.bookmarks,
    settings: SC.settings, frontlight: SC.frontlight, standby: SC.standby,
    calendar: AP.calendar, calculator: AP.calculator, stats: AP.stats,
    viewer: AP.viewer, files: AP.files, browser: AP.browser, ota: AP.ota, edge: AP.edge
  };

  var S = {
    scene: 'home', night: false,
    fontSize: 24, lineHeight: 38, margin: 32, family: 'sans', justify: true,
    autoPage: false, longText: false,
    /* 前光两个通道各自独立：冷光和暖光都能单独调，不做「亮度 + 色温」的耦合换算。 */
    blCold: 0, blWarm: 0,
    books: SC.BOOKS.slice(), trash: [], book: SC.BOOKS[0],
    libSort: 'recent', libFilter: 'all', libQuery: '', libScroll: 0, libList: [], libMenu: null,
    /* ADR-18 / ADR-19 的场景层状态：ink-scenes.js 用安全默认值读取，这里落成实际字段，
     * 评审时才能在右侧面板与点击路径之间来回切。 */
    statusSignature: '', libSource: 'all', libSel: [], shelfStyle: 'plain',
    lockStyle: 'ticket', lockWallpaper: 0, prevScene: 'library',
    /* ADR-17 首页组件桌面 */
    homeDual: true, homeSwap: false, homeBg: 'flat', homeBrowse: false,
    homeLeft: 'clock_wide', homeRight: 'weather_std',
    readLog: [0.4, 0.7, 0.2, 0.9, 0.5, 0.6, 0.3],
    /* ADR-22 快捷面板状态机 */
    qp: { open: false, pressed: -1, done: -1 },
    bleBonded: false,
    powerLong: false,
    page: 0, chapter: 0, readerMenu: false, lay: null,
    bookmarks: [{ page: 0, note: '盐场开工的四个时辰', time: '12-01 21:14' },
                { page: 2, note: '账要写得慢', time: '12-03 08:02' }],
    setTab: 0, touchWake: false,
    calY: 2026, calM: 12,
    calcExpr: '', calcResult: '', calcErr: '', keyRects: [],
    imgIdx: 0, imgZoom: 1, imgPanX: 0, imgPanY: 0, imgCache: [],
    bleConnected: false, transferPct: -1,
    otaStage: 0, edgeIdx: 0,
    forceFull: false, forceMode: 'auto', ghostViz: true, dirtyViz: false,
    go: go, nextPage: nextPage, prevPage: prevPage, openBook: openBook,
    cycleFilter: cycleFilter, cycleSort: cycleSort, toggleBookmark: toggleBookmark
  };

  /* ---------- 状态迁移 ---------- */
  function go(name) {
    if (!SCENES[name]) { return; }
    var from = S.scene;
    /* 先记 prevScene 再切场景：锁屏唤醒要回到「锁屏前」的页面。
     * 但快捷面板只是一个浮层，从面板直接锁屏时 prevScene 必须仍是面板之下的场景，
     * 否则唤醒会又弹回面板。 */
    if (name === 'standby' && from === 'quick') {
      /* 保留面板之下的场景 */
    } else {
      S.prevScene = from;
    }
    S.scene = name;
    if (name === 'quick') {
      /* 面板是浮层：进入时展开并复位按钮状态（骨架阶段用独立场景演示） */
      S.qp = S.qp || { open: false, pressed: -1, done: -1 };
      S.qp.open = true; S.qp.pressed = -1; S.qp.done = -1;
      S.qp.hint = '';
    }
    S.readerMenu = false;
    /* 场景切换 = 整屏全刷（黑闪），这是墨水屏上唯一的「转场」表达 */
    if (SCENES[name].fullOnEnter || from !== name) { S.forceFull = true; }
    render();
  }
  function nextPage() {
    var n = S.lay ? S.lay.pages.length : 1;
    if (S.page < n - 1) { S.page++; ghost.pagesSinceFull++; render(); }
  }
  function prevPage() {
    if (S.page > 0) { S.page--; ghost.pagesSinceFull++; render(); }
  }
  function openBook(b) { S.book = b; S.page = 0; go('reader'); }
  function cycleFilter() {
    var f = ['all', 'reading', 'unread', 'fav'];
    S.libFilter = f[(f.indexOf(S.libFilter) + 1) % f.length];
    S.libScroll = 0;
    render();
  }
  function cycleSort() {
    var s = ['recent', 'title', 'author'];
    S.libSort = s[(s.indexOf(S.libSort) + 1) % s.length];
    if (S.libSort === 'title') { S.books.sort(function (a, b) { return a.t.localeCompare(b.t, 'zh'); }); }
    else if (S.libSort === 'author') { S.books.sort(function (a, b) { return a.a.localeCompare(b.a, 'zh'); }); }
    else { S.books.sort(function (a, b) { return b.prog - a.prog; }); }
    render();
  }
  function toggleBookmark() {
    for (var i = 0; i < S.bookmarks.length; i++) {
      if (S.bookmarks[i].page === S.page) { S.bookmarks.splice(i, 1); return; }
    }
    /* 页数会随字号/行距变化而收缩，切换字号后 S.page 可能已经越界。
     * 摘要取不到就留空，而不是让书签操作直接抛异常。 */
    var note = '';
    if (S.lay && S.page < S.lay.pages.length) {
      var line = S.lay.lines[S.lay.pages[S.page].first];
      if (line) {
        note = S.lay.chars.slice(line.start, Math.min(line.end, line.start + 14)).join('');
      }
    }
    S.bookmarks.push({ page: S.page, note: note ? note + '…' : '（无摘要）', time: '12-08 20:41' });
  }

  /* ---------- 渲染 + 刷新提交 ---------- */
  var busy = false;
  var pending = false;
  var lastMode = 'PARTIAL';
  var lastStats = { max: 0, mean: 0, blocks: 0 };
  var prevData = null, curData = null;

  function render() {
    if (busy) {
      /* 全刷闪屏期间不能中途改屏，但也不能丢掉最新状态：
       * 记一个挂起标记，闪屏结束后按最新状态重绘一次。 */
      pending = true;
      return;
    }
    var scene = SCENES[S.scene];
    Ink.setNight(S.night);
    /* 分区表按帧重建：ADR-21 的强弱区统计必须是「这一帧画了什么」，
     * 累积多帧会让分区数字失去意义（也解释了为什么不在场景里清理）。 */
    if (Ink.zoneReset) { Ink.zoneReset(); }
    cctx.fillStyle = Ink.rgb(Ink.bg());
    cctx.fillRect(0, 0, W, H);
    scene.draw(cctx, S);

    var dirty = fullRect;
    var mode = S.forceMode !== 'auto' ? S.forceMode :
      Ink.ghostDecide(ghost, dirty, S.forceFull);
    lastStats = Ink.ghostStats(ghost, dirty);

    if (mode === 'FULL') { flashThenDraw(dirty, mode); }
    else { drawToScreen(dirty, mode); commit(mode, dirty); }
    S.forceFull = false;
    syncPanel();
    markSceneButtons();
  }

  function drawToScreen(dirty, mode) {
    sctx.drawImage(cur, 0, 0);
    if (S.ghostViz && mode !== 'FULL') {
      /* 残影可视化：把上一帧按残影强度半透明叠回来。
       * 真实墨水屏的残影正是「上一帧没擦干净的痕迹」，这样叠加最接近观感。 */
      var a = Math.min(0.55, lastStats.max / 255 * 0.9);
      if (a > 0.02) { sctx.globalAlpha = a; sctx.drawImage(prev, 0, 0); sctx.globalAlpha = 1; }
    }
    if (S.dirtyViz) {
      sctx.strokeStyle = Ink.rgb(S.night ? TK.paper : TK.ink);
      sctx.lineWidth = 2;
      sctx.setLineDash([6, 4]);
      sctx.strokeRect(dirty.x + 1, dirty.y + 1, dirty.w - 2, dirty.h - 2);
      sctx.setLineDash([]);
    }
  }

  function commit(mode, dirty) {
    if (mode === 'PARTIAL') {
      curData = cctx.getImageData(dirty.x, dirty.y, dirty.w, dirty.h).data;
      prevData = pctx.getImageData(dirty.x, dirty.y, dirty.w, dirty.h).data;
      Ink.ghostAccumulate(ghost, dirty, function (px, py) {
        var i = ((py - dirty.y) * dirty.w + (px - dirty.x)) * 4;
        return Math.abs(curData[i] - prevData[i]);
      });
    } else if (mode === 'REGION_FULL') {
      Ink.ghostResetRegion(ghost, dirty);
    }
    pctx.drawImage(cur, 0, 0);
    lastMode = mode;
    updateHud();
  }

  /* 全刷：黑 → 白 → 内容，三段分步。不用 CSS 动画，因为墨水屏没有动画。 */
  function flashThenDraw(dirty, mode) {
    busy = true;
    sctx.fillStyle = Ink.rgb(0); sctx.fillRect(0, 0, W, H);
    setTimeout(function () {
      sctx.fillStyle = Ink.rgb(255); sctx.fillRect(0, 0, W, H);
      setTimeout(function () {
        drawToScreen(dirty, mode);
        Ink.ghostResetAll(ghost);
        pctx.drawImage(cur, 0, 0);
        lastMode = mode;
        busy = false;
        updateHud();
        if (pending) { pending = false; render(); }
      }, 90);
    }, 90);
  }

  function updateHud() {
    var names = { PARTIAL: '局刷', REGION_FULL: '区域全刷', FULL: '整屏全刷' };
    document.getElementById('badge').textContent = names[lastMode] +
      ' · G' + lastStats.max + ' · ' + ghost.pagesSinceFull + '页';
    document.getElementById('refreshStats').innerHTML =
      '方式 <b>' + names[lastMode] + '</b><br>' +
      '脏区 max G <b>' + lastStats.max + '</b> / ' + Ink.G_FULL + '<br>' +
      '脏区 mean G <b>' + lastStats.mean + '</b> / ' + Ink.G_MEAN + '<br>' +
      '距上次全刷 <b>' + ghost.pagesSinceFull + '</b> / ' + Ink.N_FULL + ' 页<br>' +
      '残影块 <b>' + ghost.score.length + '</b>（95×128）';
  }

  /* ---------- 输入 ---------- */
  function toDevice(ev) {
    var r = screen.getBoundingClientRect();
    return {
      x: Math.round((ev.clientX - r.left) / r.width * W),
      y: Math.round((ev.clientY - r.top) / r.height * H)
    };
  }
  var down = null;
  screen.addEventListener('pointerdown', function (ev) {
    var p = toDevice(ev);
    down = { x: p.x, y: p.y, t: Date.now() };
    /* 快捷面板要求「按下先给圆内反馈，松手才执行」：按下阶段单独给场景一次机会。 */
    var sc = SCENES[S.scene];
    if (!busy && sc && sc.press && sc.press(p.x, p.y, S)) { render(); }
  });
  screen.addEventListener('pointercancel', function () { down = null; });
  screen.addEventListener('pointerup', function (ev) {
    if (!down) { return; }
    var p = toDevice(ev);
    var dx = p.x - down.x, dy = p.y - down.y;
    var moved = Math.abs(dx) > 40 && Math.abs(dx) > Math.abs(dy);
    down = null;
    if (moved) {
      /* 滑动翻页：只对阅读场景生效，其它场景滑动没有意义 */
      if (S.scene === 'reader' && !S.readerMenu) {
        if (dx < 0) { nextPage(); } else { prevPage(); }
      }
      return;
    }
    if (busy) { return; }
    var scene = SCENES[S.scene];
    /* 按下已被场景接管（pressed 有效）：松手只执行，不再走 tap，避免动作执行两次。 */
    if (scene && scene.release && scene.pressed && scene.pressed(S)) {
      scene.release(S);
      render();
      return;
    }
    if (scene && scene.tap) {
      var handled = scene.tap(p.x, p.y, S);
      if (handled) { render(); }
    }
  });

  document.addEventListener('keydown', function (ev) {
    var k = ev.key;
    /* 重命名是唯一需要打字的地方：真机上会拉起软键盘，原型里用物理键盘代替。 */
    if (S.fsModal) {
      var m = S.fsModal;
      if (k === 'Enter') { if (S.fsModalCommit) { S.fsModalCommit(); } ev.preventDefault(); return; }
      if (k === 'Escape') { S.fsModal = null; render(); ev.preventDefault(); return; }
      if (k === 'Backspace') {
        m.value = m.value.slice(0, -1); render(); ev.preventDefault(); return;
      }
      if (k.length === 1 && k >= ' ') { m.value += k; render(); ev.preventDefault(); return; }
      return;
    }
    if (k === 'ArrowRight' || k === ' ' || k === 'PageDown') { nextPage(); ev.preventDefault(); }
    else if (k === 'ArrowLeft' || k === 'PageUp') { prevPage(); ev.preventDefault(); }
    else if (k === 'm' || k === 'M') { if (S.scene === 'reader') { S.readerMenu = !S.readerMenu; render(); } }
    else if (k === 'n' || k === 'N') { S.night = !S.night; S.forceFull = true; render(); }
    else if (k === 'g' || k === 'G') { S.ghostViz = !S.ghostViz; render(); }
    else if (k === 'b' || k === 'B') { toggleBookmark(); render(); }
    else if (k >= '1' && k <= '9') { go(ORDER[parseInt(k, 10) - 1]); }
  });

  /* ---------- 控制面板 ---------- */
  var box = document.getElementById('sceneButtons');
  ORDER.forEach(function (name) {
    var b = document.createElement('button');
    b.textContent = TITLES[name];
    b.dataset.scene = name;
    b.onclick = function () { go(name); };
    box.appendChild(b);
  });
  function markSceneButtons() {
    var bs = box.querySelectorAll('button');
    for (var i = 0; i < bs.length; i++) {
      bs[i].className = (bs[i].dataset.scene === S.scene) ? 'on' : '';
    }
  }
  function bind(id, fn, valId) {
    var el = document.getElementById(id);
    if (!el) { return; }
    el.addEventListener('input', function () {
      fn(el);
      if (valId) { document.getElementById(valId).textContent = el.value; }
      markSceneButtons();
      render();
    });
  }
  bind('fontSize', function (el) { S.fontSize = +el.value; }, 'fontSizeV');
  bind('lineHeight', function (el) { S.lineHeight = +el.value; }, 'lineHeightV');
  bind('margin', function (el) { S.margin = +el.value; }, 'marginV');
  bind('blCold', function (el) { S.blCold = +el.value; }, 'blColdV');
  bind('blWarm', function (el) { S.blWarm = +el.value; }, 'blWarmV');
  bind('fontFamily', function (el) { S.family = el.value; S.forceFull = true; });
  bind('justify', function (el) { S.justify = el.value === '1'; });
  bind('forceMode', function (el) { S.forceMode = el.value; });
  bind('scale', function () { fit(); });
  ['night', 'autoPage', 'longText', 'ghostViz', 'dirtyViz'].forEach(function (id) {
    var el = document.getElementById(id);
    el.addEventListener('change', function () {
      if (id === 'night') { S.night = el.checked; S.forceFull = true; }
      if (id === 'autoPage') { S.autoPage = el.checked; }
      if (id === 'longText') { S.longText = el.checked; S.page = 0; }
      if (id === 'ghostViz') { S.ghostViz = el.checked; document.getElementById('ghostVizV').textContent = el.checked ? '开' : '关'; }
      if (id === 'dirtyViz') { S.dirtyViz = el.checked; }
      render();
    });
  });

  /* ADR-17 首页布局：面板里只放「双组件 / 底色」两个开关，组件样式本身走首页的
   * 浏览态（长按/点击卡片 → 左右箭头 → 确认），避免同一份状态有两个入口各说各话。 */
  var dualEl = document.getElementById('homeDual');
  if (dualEl) {
    dualEl.checked = S.homeDual;
    dualEl.addEventListener('change', function () {
      S.homeDual = dualEl.checked; S.homeBrowse = false; render();
    });
  }
  var bgEl = document.getElementById('homeBg');
  if (bgEl) {
    bgEl.value = S.homeBg;
    bgEl.addEventListener('change', function () { S.homeBg = bgEl.value; render(); });
  }

  /* 快捷面板的前光档会改两个通道；右侧调试面板的滑条与输出必须跟着走，
   * 否则同屏两个数字互相打脸。只在值真的变化时才动 DOM。 */
  var lastBlSynced = '';
  function syncPanel() {
    var key = S.blCold + '/' + S.blWarm;
    if (key === lastBlSynced) { return; }
    lastBlSynced = key;
    [['blCold', S.blCold], ['blWarm', S.blWarm]].forEach(function (p) {
      var s = document.getElementById(p[0]);
      if (s && +s.value !== p[1]) { s.value = p[1]; }
      var v = document.getElementById(p[0] + 'V');
      if (v) { v.textContent = p[1]; }
    });
    updateBl();
  }

  /* ---------- 缩放 ---------- */
  function fit() {
    var sel = document.getElementById('scale').value;
    var stage = document.getElementById('stage');
    var k = sel === 'auto' ? Math.min((stage.clientWidth - 48) / W,
      (stage.clientHeight - 48) / H, 1) : parseFloat(sel);
    document.getElementById('device').style.transform = 'scale(' + k + ')';
  }
  window.addEventListener('resize', fit);

  /* ---------- 前光输出展示 ---------- */
  function updateBl() {
    var m = SC.blMap(S.blCold, S.blWarm, 6);
    document.getElementById('blOut').innerHTML =
      '冷 ch0 <b>' + m.cold + '</b> · 暖 ch1 <b>' + m.warm + '</b><br>' +
      '两路独立，合成功率 ' + Math.round((S.blCold + S.blWarm) / 2) + '%';
  }
  ['blCold', 'blWarm'].forEach(function (id) {
    document.getElementById(id).addEventListener('input', updateBl);
  });

  /* ---------- 自动翻页 ---------- */
  setInterval(function () {
    if (S.autoPage && S.scene === 'reader' && !S.readerMenu && !busy) { nextPage(); }
  }, 3000);

  /* ---------- 启动 ---------- */
  function boot() {
    fit();
    updateBl();
    markSceneButtons();
    Ink.ghostResetAll(ghost);
    pctx.fillStyle = Ink.rgb(255); pctx.fillRect(0, 0, W, H);
    render();
    /* 暴露给自动化冒烟测试 */
    window.__INK__ = { S: S, go: go, render: render, ghost: ghost, ORDER: ORDER,
      SCENES: SCENES, nextPage: nextPage, prevPage: prevPage };
  }
  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', boot);
  } else { boot(); }
})();
