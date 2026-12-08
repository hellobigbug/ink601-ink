/* ink-scenes.js —— 场景（一）：书架 / 阅读 / 目录 / 书签 / 设置 / 前光 / 待机（锁屏）
 *
 * 场景契约（与 ink-app.js 一致）：
 *   draw(ctx, S)   把当前状态画成 16 灰阶像素
 *   tap(x, y, S)   命中处理；返回 true 表示已消费（宿主据此重绘）
 *   fullOnEnter    进入场景时是否强制整屏全刷（黑闪 = 场景切换的视觉表达）
 *
 * 本文件把 ADR-11（修订版）落到场景层：
 *  - 层级靠底色深浅（surface / card / paper）而不是描边 —— 描边在 16 灰阶上显脏且占刷新面积；
 *  - 形状只有三档：主卡片 64 / 小卡片 24 / 胶囊；封面与缩略图保持直角（书是矩形物）；
 *  - 没有任何 transition / animation：按压反馈用「填充变化」表达，宿主在松手时才执行；
 *  - 模糊与投影只出现在封面与隔板，用离散灰度抖动落在 GRAY[] 上，绝不用 globalAlpha。
 * 同时实现 ADR-18（书架四种外观 + 收藏语义 + 跨页多选）与 ADR-19（锁屏六种样式）。
 */
(function (global) {
  'use strict';
  var Ink = global.Ink, T = global.InkText;
  var W = Ink.W, H = Ink.H, TK = Ink.TOKEN, G = Ink.GRAY;
  var R_LG = Ink.R_LG, R_MD = Ink.R_MD, R_XS = Ink.R_XS;
  var R_MAIN = Ink.R_MAIN, R_SMALL = Ink.R_SMALL, MARGIN = Ink.MARGIN;
  var TY = Ink.TYPE, SP = Ink.SPACE, TR = Ink.TRACK;

  var STATUS_H = 48;                 // 状态栏高度
  var HEAD_Y = 52, HEAD_H = 52;      // 题头行（状态栏之下）
  /* 竖直节奏（所有页面共用，不要再逐场景写死数字）：
   *   48 ─ 状态栏 │ 48..104 题头 │ 116..168 控制行 │ 184..928 正文 │ 952..1008 底栏
   * 控制行 = 书架胶囊行 / 设置分段控件；正文上沿 184 = 168 + ROW_GAP。 */
  var CTRL_Y = 120, CTRL_H = 52;
  var ROW_GAP = 16;
  var CONTENT_TOP = CTRL_Y + CTRL_H + ROW_GAP;   // 188
  var CONTENT_TOP_TIGHT = 120;                   // 无控制行的页面（目录）正文起点
  var NAV_Y = H - 72, NAV_H = 56;    // 底栏胶囊：高度取触控目标下限
  var CONTENT_BOTTOM = NAV_Y - 24;               // 928
  var ROW_H = 88;                    // 列表行高：目录 / 设置 / 书签共用（≈11 mm，够点又不空）
  var READER_TOP = 104;              // 阅读正文起点 = 状态栏 + 题头
  var READER_BOTTOM = 76;            // 阅读分页栏

  /* ---------- 小工具 ---------- */
  /* 状态字段一律「安全默认值读取」：集成阶段才会补齐 S 上的新字段，
   * 场景层不能因为字段还没加就崩。 */
  function sv(S, k, d) { var v = S[k]; return (v === undefined || v === null) ? d : v; }
  function inRect(x, y, r) { return !!r && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
  function clampPct(v) { return Math.max(0, Math.min(100, Math.round(v))); }
  /* 夜间不是「整屏反相」而是换一套语义表；材质类灰度直接用 255-v，
   * 因为 255-17n 恰好等于 17(15-n)，反相后仍然落在 GRAY[] 上。 */
  function nv(night, v) { return night ? Ink.invert(v) : v; }

  /* 分区登记（ADR-21）：封面 / 材质 / 图片是强整理区，状态栏 / 题头 / 分页栏 / 列表是柔和区。
   * 宿主若忘记清空分区表，这里做一次防御性清空，避免 ZONES 无限增长。 */
  function zone(kind, r) {
    if (Ink.zones().length > 4096) { Ink.zoneReset(); }
    Ink.zone(kind, r);
  }

  /* 桩 canvas（冒烟测试）没有 clip()，真实浏览器有：按能力降级，
   * 目的只是让「材质叠加层不溢出圆角」在两种环境下都不抛异常。 */
  function clipRound(ctx, x, y, w, h, r) {
    if (typeof ctx.clip !== 'function') { return false; }
    ctx.save(); Ink.clipRR(ctx, x, y, w, h, r); return true;
  }

  var BAYER = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]];
  /* 离散灰度抖动：把「两级灰之间的连续值」摊成 GRAY[] 上的像素。
   * 墨水屏没有 alpha：模糊 / 投影如果用 globalAlpha 会产生面板上不存在的中间灰，
   * 所以这里用 4×4 Bayer 阈值逐格取整 —— 画出来的每个像素都是 16 级灰之一。 */
  function ditherRect(ctx, x, y, w, h, vTop, vBottom, cell) {
    cell = cell || 4;
    for (var cy = 0; cy < h; cy += cell) {
      var t = h > cell ? cy / (h - cell) : 0;
      var target = (vTop + (vBottom - vTop) * t) / 17;
      var base = Math.floor(target), frac = target - base;
      for (var cx = 0; cx < w; cx += cell) {
        var thr = (BAYER[(cy / cell) & 3][(cx / cell) & 3] + 0.5) / 16;
        Ink.fillRect(ctx, x + cx, y + cy, Math.min(cell, w - cx), Math.min(cell, h - cy),
          Ink.g(base + (frac > thr ? 1 : 0)));
      }
    }
  }

  /* ---------- 书籍数据 ---------- */
  /* src 是 ADR-18「来源筛选」用的来源标记：SD 卡导入 vs 机身内置。 */
  var BOOKS = [
    { t: '潮汐与账本', a: '老周', f: 'EPUB', prog: 0.62, read: true, fav: true, src: 'builtin' },
    { t: '灯塔的值守人', a: '陈伯', f: 'EPUB', prog: 0.18, read: true, fav: false, src: 'sd' },
    { t: '修船的规矩', a: '吴师傅', f: 'TXT', prog: 0.0, read: false, fav: false, src: 'sd' },
    { t: '图书馆的旧杂志', a: '林老师', f: 'EPUB', prog: 0.91, read: true, fav: true, src: 'builtin' },
    { t: '停电的那一夜', a: '佚名', f: 'FB2', prog: 0.0, read: false, fav: false, src: 'sd' },
    { t: '离开与回来', a: '佚名', f: 'EPUB', prog: 0.35, read: true, fav: false, src: 'builtin' },
    { t: '海图与季风', a: '沈青', f: 'PDF', prog: 0.0, read: false, fav: false, src: 'sd' },
    { t: '盐的化学', a: '周明远', f: 'EPUB', prog: 0.0, read: false, fav: false, src: 'builtin' },
    { t: '岛上的婚宴', a: '阿福', f: 'TXT', prog: 0.0, read: false, fav: false, src: 'sd' },
    { t: '潮间带图鉴', a: '林老师', f: 'MD', prog: 0.0, read: false, fav: false, src: 'builtin' },
    { t: '一个人的气象站', a: '陈伯', f: 'EPUB', prog: 0.0, read: false, fav: false, src: 'sd' },
    { t: '旧船票', a: '佚名', f: 'TXT', prog: 0.0, read: false, fav: false, src: 'builtin' }
  ];

  /* ---------- 通用部件 ---------- */
  /* 状态栏：左时间 / 中签名 / 右蓝牙 + 电量百分比 + 电池。
   * 不在这里铺底色：宿主 render() 已经铺过页面底，状态栏再铺一层会在阅读页
   * （唯一纯白底场景）与状态栏之间留下一道接缝。
   * 第 3/4 个参数保留给其它场景文件（它们传的是标题与副标题），签名与电池恒定存在。 */
  function statusBar(ctx, S, left, right) {
    var t = Ink.th();
    zone('soft', { x: 0, y: 0, w: W, h: STATUS_H });
    /* 状态栏只有三档信息：时间（主）/ 签名（弱）/ 电量（主）+ 蓝牙（状态）。
     * 全部共基线 31，字号只取 meta 16 与 micro 14 —— 上一版时间 18、签名 16、
     * 电量 16 挤在同一行，三种字号互相抢注意力。 */
    Ink.text(ctx, left || '', MARGIN, 31, TY.meta, t.ink, { weight: 600 });
    var sig = sv(S, 'statusSignature', '');
    if (sig) { Ink.text(ctx, sig, W / 2, 31, TY.micro, t.ink3, { align: 'center' }); }
    var pct = sv(S, 'batteryPct', 76);
    var bx = W - MARGIN - 42;
    Ink.drawBattery(ctx, bx, 15, 38, 20, pct, t.ink);
    Ink.text(ctx, pct + '%', bx - 10, 31, TY.meta, t.ink, { align: 'right' });
    /* 未连接用 G9 而不是 G11：G11 在 G13 页底上几乎看不见，
     * 状态栏是要「一眼确认」的地方，弱化也要留在能读的范围内。 */
    Ink.icon(ctx, 'bluetooth', bx - 74, 25, 22, sv(S, 'bleConnected', false) ? t.ink : t.ink3, 2);
    if (right) { Ink.text(ctx, right, bx - 96, 31, TY.micro, t.ink3, { align: 'right' }); }
  }

var NAV_KEYS = ['home', 'library', 'files', 'settings'];
  var NAV_OF = { library: 'library', files: 'files', settings: 'settings' };
  /* 当前项胶囊：与设置页分段按钮（显示 / 阅读 / 电源 / 关于）同尺寸——同一个槽宽表达式、
   * 同样留 8 px 缝、同样高 CTRL_H。单圆直径 44 在 173 px 的槽位里只占 25%，与两侧留白
   * 不成比例；改成与分段按钮等宽后，两处的「当前项」重量一致，不再一个胖一个瘦。
   * 取整到整数像素：165.5 的右缘会留下 G=134 的半覆盖列，不是 16 级灰的合法值
   * （合法值 0/17/…/255），真机上会被量化成硬边，与相邻灰阶打架。 */
  var NAV_PILL_W = Math.round((W - 2 * MARGIN) / 4 - 8), NAV_PILL_H = CTRL_H;
  /* 底栏 = 胶囊容器 + 4 个线性图标；当前页用「黑色实心胶囊 + 白色图标」表示，不用横条。
   * hint 是给评审看的操作提示，落在胶囊上方一行；本文件自己的场景不传 hint。 */
  function bottomBar(ctx, S, hint, opt) {
    var t = Ink.th();
    opt = opt || {};
    if (hint) { Ink.text(ctx, hint, MARGIN, H - 84, 16, t.ink3); }
    if (opt.nav === false) { S.navRects = null; return null; }
    var x = MARGIN, y = NAV_Y, w = W - 2 * MARGIN, h = NAV_H;
    Ink.fillPill(ctx, x, y, w, h, t.paper);
    zone('soft', { x: x, y: y, w: w, h: h });
    var active = opt.active || NAV_OF[S.scene] || 'home';
    var slot = w / 4, rects = [];
    for (var i = 0; i < 4; i++) {
      var cx = x + slot * i + slot / 2, cy = y + h / 2;
var on = NAV_KEYS[i] === active;
      /* 当前项 = 黑色实心胶囊 + 反白图标。底栏不做「按下态」：
       * 墨水屏上一次按下反馈就是一次局部刷新，为了 100 ms 的视觉反馈多闪一次不划算，
       * 场景切换本身就是最明确的反馈（ADR-25 微交互原则）。 */
      if (on) {
        Ink.fillPill(ctx, Math.round(cx - NAV_PILL_W / 2), Math.round(cy - NAV_PILL_H / 2),
          NAV_PILL_W, NAV_PILL_H, t.ink);
      }
      Ink.icon(ctx, NAV_KEYS[i], cx, cy, 22, on ? t.on : t.ink, 2);
      rects.push({ x: x + slot * i, y: y, w: slot, h: h, k: NAV_KEYS[i] });
    }
    S.navRects = rects;
    return rects;
  }
  /* 底栏命中：首页组件桌面（ADR-17）还没有独立场景，先落回书架。 */
  function navTap(x, y, S) {
    var rs = S.navRects;
    if (!rs) { return false; }
    for (var i = 0; i < rs.length; i++) {
      if (inRect(x, y, rs[i])) {
        S.go(rs[i].k === 'home' ? 'library' : rs[i].k);
        return true;
      }
    }
    return false;
  }

  /* 题头行：返回键（圆圈内左向折角）+ 标题 + 副标题。
   * 所有页面的标题都从这条线起：同一个左边距、同一条基线（96）、同一个字号，
   * reserve 是给右侧「翻页器 / 状态」预留的宽度，避免副标题压上去。 */
  function headerRow(ctx, S, title, sub, opt) {
    var t = Ink.th();
    opt = opt || {};
    var bk = { x: MARGIN, y: HEAD_Y - 2, w: 56, h: 56 };
    var cy = HEAD_Y + 26;
    if (opt.back !== false) { Ink.drawBackKey(ctx, bk.x + 28, cy, 22, t.ink, 2); }
    S.backRect = opt.back === false ? null : bk;
    var tx = opt.back === false ? MARGIN : MARGIN + 72;
    var size = opt.size || TY.title;
    /* 标题开 2 px 字距：32 px 的中文在 758 px 宽上会显得「抱团」，
     * 轻微字距能把字的骨架拉开，读起来更从容；副标题不加。 */
    Ink.text(ctx, title, tx, 96, size, t.ink, { weight: 600, track: TR.title });
    if (sub) {
      var tw = Ink.measure(ctx, title, size, { weight: 600 }) + TR.title * Math.max(0, title.length - 1);
      var avail = W - tx - tw - MARGIN - 24 - (opt.reserve || 0);
      Ink.text(ctx, Ink.fitText(ctx, sub, avail, TY.meta, 'sans'),
        tx + tw + 16, 94, TY.meta, t.ink3);
    }
    zone('soft', { x: 0, y: 0, w: W, h: HEAD_Y + HEAD_H + 8 });
    return bk;
  }

  /* 16 灰阶几何封面。圆角取 R_XS（与卡片同一套四级梯子的最小一级）：
   * 上一版封面是纯直角，放进 R_LG 的大面板里，一个方一个圆，同屏两种转角语言。
   * 图案全用相对坐标：同一本书在 3×3 网格、列表缩略图、锁屏大图里都能复用。 */
  function drawCover(ctx, x, y, w, h, book, idx, opt) {
    opt = opt || {};
    var night = !!opt.night;
    var base = nv(night, opt.base === undefined ? TK.paper : opt.base);
    var ink = nv(night, TK.ink), ink2 = nv(night, TK.ink2);
    var badgeInk = nv(night, TK.ink), badgeOn = nv(night, TK.paper);
    var cr = Math.min(Ink.R_XS, Math.round(Math.min(w, h) / 6));
    if (opt.shadow) {
      Ink.softShadow(ctx, x, y, w, h, cr, nv(night, opt.shadowBase),
        nv(night, opt.shadowV), opt.spread || 8, opt.steps || 3);
    }
    Ink.fillRR(ctx, x, y, w, h, cr, base);
    var clipped = clipRound(ctx, x, y, w, h, cr);
    /* 书脊：封面左侧 7 px 处一条 1 px 的 G11 竖线。
     * 一个圆角矩形 + 几何图案读起来仍然是「贴图」；加一条书脊就变成「一本书」。
     * 只在宽度 ≥ 100 px 时画（缩略图上这条线会糊成脏边）。 */
    if (w >= 100 && opt.spine !== false) {
      Ink.vline(ctx, x + 7, y + 10, h - 20, nv(night, Ink.g(11)), 1);
    }
    var mode = (idx | 0) % 4;
    var cx = x + w / 2, cy = y + h / 2;
    var u = Math.min(w, h) / 100;
    if (mode === 0) {
      for (var i = 0; i < 5; i++) {
        Ink.fillRect(ctx, x + w * 0.12, y + h * 0.12 + i * h * 0.075, w * 0.76,
          Math.max(2, Math.round(h * 0.028)), nv(night, Ink.g(2 + i * 2)));
      }
    } else if (mode === 1) {
      Ink.fillRect(ctx, x + w * 0.16, y + h * 0.10, w * 0.68, h * 0.22, nv(night, Ink.g(6)));
      Ink.fillRect(ctx, x + w * 0.16, y + h * 0.36, w * 0.68, Math.max(2, Math.round(h * 0.03)), ink);
      Ink.fillRect(ctx, cx - Math.max(1, w * 0.02), y + h * 0.39,
        Math.max(2, Math.round(w * 0.04)), h * 0.22, ink);
    } else if (mode === 2) {
      ctx.strokeStyle = Ink.rgb(ink); ctx.lineWidth = 2;
      for (var r = u * 10; r < u * 46; r += u * 10) {
        ctx.beginPath(); ctx.arc(cx, cy - h * 0.06, r, 0, Math.PI * 2); ctx.stroke();
      }
    } else {
      Ink.fillRect(ctx, x + w * 0.10, y + h * 0.08, w * 0.80, h * 0.46, nv(night, Ink.g(12)));
      Ink.fillRect(ctx, x + w * 0.18, y + h * 0.14, w * 0.64, h * 0.11, nv(night, Ink.g(4)));
      Ink.fillRect(ctx, x + w * 0.18, y + h * 0.32, w * 0.40, h * 0.05, nv(night, Ink.g(8)));
    }
    var ts = Math.max(TY.micro, Math.min(TY.subhead, Math.round(w / 8.5)));
    var as = Math.max(TY.micro, ts - 4);
    var aBase = y + h - 22, tBase = aBase - as * 1.15;
    Ink.text(ctx, Ink.fitText(ctx, book.t, w - 16, ts, 'sans', 600), cx, tBase, ts, ink,
      { align: 'center', weight: 600 });
    Ink.text(ctx, Ink.fitText(ctx, book.a, w - 16, as, 'sans'), cx, aBase, as, ink2,
      { align: 'center' });
    if (book.prog > 0) {
      Ink.drawProgress(ctx, x + 8, y + h - 10, w - 16, Math.round(book.prog * 100));
    }
    /* 收藏角标：收藏 = 整本书，与书内书签是两套语义，角标只表达前者。 */
    if (book.fav) {
      /* 先冲一圈纸色再压墨色圆：封面顶部有装饰带，直接叠黑圆会读成「一块脏」。
       * 墨水屏没有阴影可用，用「白环隔开」是最省刷新、也最不容易糊的做法。 */
      Ink.fillCircle(ctx, x + w - 18, y + 18, 17, base);
      Ink.fillCircle(ctx, x + w - 18, y + 18, 14, badgeInk);
      Ink.icon(ctx, 'star', x + w - 18, y + 18, 16, badgeOn, 2, true);
    }
    /* 多选勾选圈：未选 = 纸色圆 + 2 px 描边（可点击提示），已选 = 实心 + 反白勾。 */
    if (opt.multi) {
      var sx = x + 18, sy = y + 18;
      if (opt.sel) {
        Ink.fillCircle(ctx, sx, sy, 14, badgeInk);
        Ink.icon(ctx, 'check', sx, sy, 16, badgeOn, 2);
      } else {
        Ink.fillCircle(ctx, sx, sy, 14, badgeOn);
        Ink.ring(ctx, sx, sy, 14, badgeInk, 2);
      }
    }
    /* 描边只允许两种：1 px 可点击提示 / 2 px 焦点接管态（这里是「已选中」）。 */
    if (clipped) { ctx.restore(); }
    if (opt.sel) { Ink.strokeRR(ctx, x, y, w, h, cr, badgeInk, 2); }
    else if (opt.edge !== null) {
      Ink.strokeRR(ctx, x, y, w, h, cr,
        opt.edge === undefined ? nv(night, TK.ink2) : nv(night, opt.edge), opt.edgeW || 1);
    }
  }

  /* ---------- 书架（ADR-18） ---------- */
  var SHELF_STYLES = ['glass', 'acrylic', 'rail', 'list'];
  var SHELF_NAMES = { glass: '玻璃', acrylic: '亚克力', rail: '书轨', list: '列表' };
  var SRC_NAMES = { all: '全部', sd: 'SD 卡', builtin: '内置' };
  var SORT_NAMES = { recent: '最近', title: '标题', author: '作者' };
  /* 书架面板与其它卡片同宽同高：x = MARGIN、上下沿 = CONTENT_TOP / CONTENT_BOTTOM。
   * 上一版面板故意左右各外扩 8 px，结果它比设置卡、目录行都宽，整屏「每块一个尺寸」。
   * 封面靠 PANEL_PAD 内缩，视觉上仍然「摆在隔板上」。 */
  var PANEL_PAD = 10;
  var LIB = { chipY: CTRL_Y, chipH: CTRL_H, gridTop: CONTENT_TOP, gridBottom: CONTENT_BOTTOM,
              gap: ROW_GAP, listGap: ROW_GAP };

  function shelfStyleOf(S) {
    var s = sv(S, 'shelfStyle', 'glass');
    return SHELF_STYLES.indexOf(s) >= 0 ? s : 'glass';
  }
  /* 每页本数：三种材质都是 3×3 = 9 本；列表样式一行一本 = 4 本。 */
  function perPageOf(S) { return shelfStyleOf(S) === 'list' ? 4 : 9; }

  /* 勾选下标指向 S.books（而不是当前筛选后的列表）：跨页、跨外观切换都要保住勾选，
   * 只有「来源 / 排序 / 搜索 / 重新扫描」才让它作废。 */
  function selHas(S, book) {
    var i = S.books.indexOf(book);
    return i >= 0 && sv(S, 'libSel', []).indexOf(i) >= 0;
  }
  function selToggle(S, book) {
    var i = S.books.indexOf(book);
    if (i < 0) { return; }
    if (!S.libSel) { S.libSel = []; }
    var k = S.libSel.indexOf(i);
    if (k >= 0) { S.libSel.splice(k, 1); } else { S.libSel.push(i); }
  }

  function sortBooks(S) {
    var so = sv(S, 'libSort', 'recent');
    if (so === 'title') {
      S.books.sort(function (a, b) { return a.t.localeCompare(b.t, 'zh'); });
    } else if (so === 'author') {
      S.books.sort(function (a, b) { return a.a.localeCompare(b.a, 'zh'); });
    } else {
      S.books.sort(function (a, b) { return b.prog - a.prog; });
    }
  }

  function libList(S) {
    var books = sv(S, 'books', BOOKS);
    var src = sv(S, 'libSource', 'all');
    var f = sv(S, 'libFilter', 'all');
    var q = sv(S, 'libQuery', '');
    var out = books.filter(function (b) {
      if (src === 'sd') { return b.src === 'sd'; }
      if (src === 'builtin') { return b.src !== 'sd'; }
      return true;
    });
    if (f === 'reading') { out = out.filter(function (b) { return b.read && b.prog > 0 && b.prog < 1; }); }
    else if (f === 'unread') { out = out.filter(function (b) { return !b.read; }); }
    else if (f === 'fav') { out = out.filter(function (b) { return b.fav; }); }
    if (q) {
      var k = String(q).toLowerCase();
      out = out.filter(function (b) {
        return b.t.toLowerCase().indexOf(k) >= 0 || b.a.toLowerCase().indexOf(k) >= 0;
      });
    }
    /* 收藏 = 整本书：收藏书整体排在非收藏书之前。稳定分区，不打乱当前排序的结果。 */
    var fav = [], rest = [];
    for (var i = 0; i < out.length; i++) { (out[i].fav ? fav : rest).push(out[i]); }
    return fav.concat(rest);
  }

  /* 规则兜底：来源 / 排序 / 搜索一旦变了（不管是谁改的），勾选都必须作废 ——
   * 否则跨页多选会带着已经失效的下标去执行批量操作。 */
  function syncInvalidate(S) {
    var key = sv(S, 'libSource', 'all') + '|' + sv(S, 'libSort', 'recent') + '|' + sv(S, 'libQuery', '');
    if (S._libKey !== undefined && S._libKey !== key) { S.libSel = []; S.libPage = 0; }
    S._libKey = key;
  }

  function gridGeom(S) {
    var st = shelfStyleOf(S);
    /* 面板内缩 PANEL_PAD 之后再排封面：网格与面板共边会读成「贴死」，
     * 而外扩面板又会破坏与其它卡片的对齐 —— 内缩是唯一两边都成立的做法。 */
    var px = MARGIN + PANEL_PAD, pw = W - 2 * MARGIN - 2 * PANEL_PAD;
    var top = LIB.gridTop + PANEL_PAD, avail = LIB.gridBottom - PANEL_PAD - top;
    if (st === 'list') {
      var rowH = Math.floor((avail - 3 * ROW_GAP) / 4);
      var ch = rowH - 24;
      return { style: st, cols: 1, rows: 4, gap: ROW_GAP, rowH: rowH, boardH: 0,
               coverH: ch, coverW: Math.round(ch / 1.42), x0: px, y0: top,
               colW: pw, panelW: pw };
    }
    var rowH2 = Math.floor((avail - 2 * ROW_GAP) / 3);
    var boardH = 8;
    var coverH = rowH2 - boardH - 6;
    return { style: st, cols: 3, rows: 3, gap: ROW_GAP, rowH: rowH2, boardH: boardH,
             coverH: coverH, coverW: Math.round(coverH / 1.42), x0: px, y0: top,
             colW: Math.floor(pw / 3), panelW: pw };
  }

  /* 书架面板：同一套版式只换隔板 / 底板的材质表现（ADR-18）。 */
  function shelfPanel(ctx, r, style, night) {
    var base = style === 'rail' ? G[3] : (style === 'acrylic' ? G[10] :
      (style === 'list' ? TK.paper : TK.card));
    base = nv(night, base);
    Ink.fillRR(ctx, r.x, r.y, r.w, r.h, R_MAIN, base);
    var clipped = clipRound(ctx, r.x, r.y, r.w, r.h, R_MAIN);
    if (style === 'glass') {
      /* 液态玻璃：高光与投影用「相邻灰阶的窄带」表达，**不用抖动**。
       * 只有 2 级灰差却在 8 px 格子上抖，会摊成肉眼可见的棋盘格 ——
       * 本意是「半透明」，看起来却是「脏」。窄带在局刷下同样稳，且更安静。 */
      Ink.fillRect(ctx, r.x + 8, r.y + 8, r.w - 16, r.h - 16, nv(night, G[14]));
      Ink.fillRect(ctx, r.x + 8, r.y + r.h - 20, r.w - 16, 12, nv(night, G[12]));
      Ink.hline(ctx, r.x + 24, r.y + 3, r.w - 48, nv(night, TK.paper), 1);
    } else if (style === 'acrylic') {
      /* 亚克力：更实的中度灰 + 磨砂感靠「窄带 + 极轻颗粒」表达。
       * 大剂量 mottle 会在整块面板上摊成高频噪点，像屏幕脏了 ——
       * 磨砂是「均匀的哑光」，不是「有颗粒」。 */
      Ink.fillRect(ctx, r.x + 8, r.y + 8, r.w - 16, r.h - 16, nv(night, G[11]));
      Ink.fillRect(ctx, r.x + 8, r.y + r.h - 22, r.w - 16, 14, nv(night, G[10]));
      Ink.hline(ctx, r.x + 24, r.y + 3, r.w - 48, nv(night, G[12]), 1);
    }
    if (clipped) { ctx.restore(); }
    return base;
  }

  /* 隔板：材质区一律按强整理处理（Ink.W_STRONG），所以投影 / 模糊只在这里出现。 */
  function drawBoard(ctx, x, y, w, h, style, night) {
    if (style === 'rail') {
      /* 深色书轨：隔板退化成一条极细纯黑实线，完全扁平，没有投影。 */
      Ink.fillRect(ctx, x, y + Math.round(h / 2) - 1, w, 2, nv(night, TK.ink));
      return;
    }
    if (style === 'glass') {
      /* 隔板同理：12 px 投影带用实色 G12，不用 ditherRect ——
       * 抖动只保留给真正需要「介于两级之间」的大面积（如锁屏背景），
       * 隔板这种细长区域抖出来就是一条毛边。 */
      Ink.fillRect(ctx, x, y, w, h, nv(night, G[12]));
      Ink.fillRect(ctx, x, y + h, w, 6, nv(night, G[12]));
      Ink.hline(ctx, x, y, w, nv(night, TK.paper), 1);
      Ink.hline(ctx, x, y + h - 1, w, nv(night, G[10]), 1);
      return;
    }
    /* acrylic：实色隔板 + 上下各一条窄带做厚度，不用 mottle。
     * 隔板是横贯整行的长条，任何颗粒都会被读成「整屏都脏」。 */
    Ink.fillRect(ctx, x, y + h, w, 6, nv(night, G[10]));
    Ink.fillRect(ctx, x, y, w, h, nv(night, G[9]));
    Ink.hline(ctx, x, y, w, nv(night, G[12]), 1);
    Ink.hline(ctx, x, y + h - 1, w, nv(night, G[7]), 1);
  }

  function coverOpt(S, book, st) {
    var night = !!S.night;
    var o = { night: night, multi: !!S.libMulti, sel: selHas(S, book) };
    if (st === 'glass') {
      o.shadow = true; o.shadowBase = G[12]; o.shadowV = G[9]; o.spread = 8; o.steps = 3;
      /* 有投影就不再描边：投影已经表达了「书是浮在隔板上的」，
       * 两个都上会变成一圈粗边 + 一圈灰边，反而是粗糙感的来源。 */
      o.edge = null;
    } else if (st === 'acrylic') {
      o.shadow = true; o.shadowBase = G[10]; o.shadowV = G[8]; o.spread = 6; o.steps = 2;
      o.edge = null;
    } else if (st === 'rail') {
      o.edge = TK.ink; o.edgeW = 1;
    } else {
      o.edge = TK.ink4; o.edgeW = 1;
    }
    return o;
  }

  function libChips(S) {
    if (S.libMulti) {
      return [
        { k: 'multi', t: '退出多选', on: true },
        { k: 'selPage', t: '本页全选' },
        { k: 'selClear', t: '清除勾选' },
        { k: 'opRemove', t: '移出书架' },
        { k: 'opReset', t: '清进度' },
        { k: 'opDelete', t: S.libConfirm ? '确认删除' : '删除所选', on: !!S.libConfirm }
      ];
    }
    var src = sv(S, 'libSource', 'all');
    var st = shelfStyleOf(S);
    var so = sv(S, 'libSort', 'recent');
    var q = sv(S, 'libQuery', '');
    return [
      { k: 'source', t: '来源 ' + (SRC_NAMES[src] || SRC_NAMES.all) },
      { k: 'style', t: '外观 ' + SHELF_NAMES[st] },
      { k: 'sort', t: '排序 ' + (SORT_NAMES[so] || SORT_NAMES.recent) },
      { k: 'search', t: q ? '搜索 ' + q : '搜索' },
      { k: 'fav', t: sv(S, 'libFilter', 'all') === 'fav' ? '收藏 ✓' : '收藏', on: sv(S, 'libFilter', 'all') === 'fav' },
      { k: 'multi', t: '多选' },
      { k: 'rescan', t: '重新扫描' }
    ];
  }

/* 胶囊行：先降字号，再把剩余宽度均摊到间距（上限 32），让行尾尽量与内容右边界对齐。
   * 「左对齐 + 右侧空一大截」会让这一行看起来没画完；均匀分布是排版里的常规解法。 */
  function layoutChips(ctx, chips, y, h) {
    var n = chips.length;
    function widths(sz) {
      var out = [];
      for (var i = 0; i < n; i++) {
        out.push(Math.ceil(Ink.measure(ctx, chips[i].t, sz, { weight: chips[i].on ? 600 : 400 })) +
          Ink.chipPadX(sz) * 2);
      }
      return out;
    }
    function sum(a) { var s = 0; for (var i = 0; i < a.length; i++) { s += a[i]; } return s; }
    var size = TY.body, ws = widths(size);
    while (size > TY.micro && sum(ws) + (n - 1) * 8 > W - 2 * MARGIN) {
      size -= 1; ws = widths(size);
    }
    var gap = 8;
    if (n > 1) {
      var leftover = (W - 2 * MARGIN) - sum(ws);
      gap = Math.max(8, Math.min(32, leftover / (n - 1)));
    }
    var x = MARGIN, out = [];
    for (var j = 0; j < n; j++) {
      var r = Ink.drawChip(ctx, x, y, chips[j].t, { size: size, h: h, on: !!chips[j].on });
      r.k = chips[j].k;
      out.push(r);
      x += r.w + gap;
    }
    return out;
  }

  var Lib = {
    title: '书架', fullOnEnter: true,
    perPage: function (S) { return perPageOf(S); },
    styleOf: function (S) { return shelfStyleOf(S); },
    /* 以下四个入口都会清除勾选（ADR-18：批量操作必须最后做）。 */
    applyQuery: function (S, q) { S.libQuery = q || ''; S.libSel = []; S.libPage = 0; S.libNote = ''; },
    setSource: function (S, v) { S.libSource = v; S.libSel = []; S.libPage = 0; S.libNote = ''; },
    setSort: function (S, v) { S.libSort = v; sortBooks(S); S.libSel = []; S.libPage = 0; S.libNote = ''; },
    rescan: function (S) {
      S.libSel = []; S.libPage = 0;
      S.libNote = '已重新扫描 user/books/ · ' + S.books.length + ' 本';
    },
    clearSel: function (S) { S.libSel = []; S.libConfirm = false; },

    act: function (S, k) {
      if (!S.libSel) { S.libSel = []; }
      if (k !== 'rescan') { S.libNote = ''; }
      if (k === 'source') {
        var order = ['all', 'sd', 'builtin'];
        Lib.setSource(S, order[(order.indexOf(sv(S, 'libSource', 'all')) + 1) % 3]);
      } else if (k === 'style') {
        /* 外观切换不在「清勾选」名单里：勾选下标指向 S.books，换外观不会让下标失效。 */
        S.shelfStyle = SHELF_STYLES[(SHELF_STYLES.indexOf(shelfStyleOf(S)) + 1) % SHELF_STYLES.length];
        S.libPage = 0;
      } else if (k === 'sort') {
        var ss = ['recent', 'title', 'author'];
        Lib.setSort(S, ss[(ss.indexOf(sv(S, 'libSort', 'recent')) + 1) % 3]);
      } else if (k === 'search') {
        var qs = ['', '潮', '林', '周'];
        Lib.applyQuery(S, qs[(qs.indexOf(sv(S, 'libQuery', '')) + 1) % qs.length]);
      } else if (k === 'fav') {
        S.libFilter = sv(S, 'libFilter', 'all') === 'fav' ? 'all' : 'fav';
        S.libPage = 0;
      } else if (k === 'multi') {
        S.libMulti = !S.libMulti;
        S.libConfirm = false;
        if (!S.libMulti) { S.libSel = []; }
      } else if (k === 'rescan') {
        Lib.rescan(S);
      } else if (k === 'selPage') {
        var cells = S.libCells || [];
        for (var i = 0; i < cells.length; i++) {
          var bi = S.books.indexOf(cells[i].b);
          if (bi >= 0 && S.libSel.indexOf(bi) < 0) { S.libSel.push(bi); }
        }
      } else if (k === 'selClear') {
        Lib.clearSel(S);
      } else if (k === 'opRemove') {
        /* 移出书架：只改书架索引，user/books/ 下的文件一个都不动。 */
        var rm = S.libSel.slice();
        S.books = S.books.filter(function (b, i) { return rm.indexOf(i) < 0; });
        Lib.clearSel(S);
      } else if (k === 'opReset') {
        S.libSel.forEach(function (i) {
          var b = S.books[i];
          if (b) { b.prog = 0; b.read = false; }
        });
        Lib.clearSel(S);
      } else if (k === 'opDelete') {
        /* 删除所选：必须二次确认，第二次点击才真正删文件（进回收站）。 */
        if (!S.libConfirm) { S.libConfirm = true; return; }
        var del = S.libSel.slice();
        S.books.forEach(function (b, i) { if (del.indexOf(i) >= 0) { S.trash.push(b); } });
        S.books = S.books.filter(function (b, i) { return del.indexOf(i) < 0; });
        Lib.clearSel(S);
      }
    },

    draw: function (ctx, S) {
      var t = Ink.th();
      var st = shelfStyleOf(S);
      var per = perPageOf(S);
      syncInvalidate(S);
      var list = libList(S);
      S.libList = list;
      var pages = Math.max(1, Math.ceil(list.length / per));
      S.libPage = Math.max(0, Math.min(pages - 1, sv(S, 'libPage', 0) | 0));
      S.libPages = pages;
      S.libPerPage = per;

      statusBar(ctx, S, sv(S, 'clock', '20:41'), '');
      var note = S.libNote || ('共 ' + list.length + ' 本');
      if (S.libConfirm) { note = '删除会移除文件，不可恢复'; }
      else if (sv(S, 'libSel', []).length) { note = '已选 ' + S.libSel.length + ' 本 · ' + note; }
      /* 题头走 headerRow：标题基线 96、字号 32、左边距 MARGIN，与设置/目录/前光完全一致。
       * reserve=150 把右侧让给翻页器，副标题不会压上去。 */
      headerRow(ctx, S, '书架', note, { back: false, reserve: 150 });
      S.libPager = Ink.drawPager(ctx, W - MARGIN - 132, 84, S.libPage + 1, pages, { r: 18 });
      S.libChips = layoutChips(ctx, libChips(S), LIB.chipY, LIB.chipH);

      var g = gridGeom(S);
      var panel = { x: MARGIN, y: LIB.gridTop, w: W - 2 * MARGIN, h: LIB.gridBottom - LIB.gridTop };
      shelfPanel(ctx, panel, st, S.night);
      zone('strong', panel);
      S.libCells = [];

      if (!list.length) {
        Ink.drawStatePage(ctx, 'empty', S.libQuery ? '没有匹配的书' : '书架是空的',
          S.libQuery ? '换个关键词，或者清空筛选条件' : '用 USB、蓝牙或 SD 卡导入第一本书');
        bottomBar(ctx, S, '');
        return;
      }

      var start = S.libPage * per;
      var shown = Math.min(per, list.length - start);
      if (st !== 'list') {
        var rowsUsed = Math.ceil(shown / g.cols);
        for (var r = 0; r < rowsUsed; r++) {
          drawBoard(ctx, g.x0, g.y0 + r * (g.rowH + g.gap) + g.coverH + 3, g.colW * 3,
            g.boardH, st, S.night);
        }
        for (var k = 0; k < shown; k++) {
          var b = list[start + k];
          var col = k % g.cols, row = Math.floor(k / g.cols);
          var cx = g.x0 + col * g.colW + Math.round((g.colW - g.coverW) / 2);
          var cy = g.y0 + row * (g.rowH + g.gap);
          drawCover(ctx, cx, cy, g.coverW, g.coverH, b, S.books.indexOf(b), coverOpt(S, b, st));
          zone('strong', { x: cx, y: cy, w: g.coverW, h: g.coverH });
          S.libCells.push({ x: cx, y: cy, w: g.coverW, h: g.coverH, b: b });
        }
      } else {
        for (var k2 = 0; k2 < shown; k2++) {
          var b2 = list[start + k2];
          var ry = g.y0 + k2 * (g.rowH + g.gap);
          var rowR = { x: g.x0, y: ry, w: g.panelW, h: g.rowH };
          var cxx = rowR.x + 20, cyy = ry + Math.round((g.rowH - g.coverH) / 2);
          drawCover(ctx, cxx, cyy, g.coverW, g.coverH, b2, S.books.indexOf(b2), coverOpt(S, b2, st));
          zone('strong', { x: cxx, y: cyy, w: g.coverW, h: g.coverH });
          var tx = cxx + g.coverW + 28;
          Ink.text(ctx, Ink.fitText(ctx, b2.t, rowR.w - g.coverW - 130, TY.subhead, 'sans', 600),
            tx, ry + 56, TY.subhead, t.ink, { weight: 600 });
          Ink.text(ctx, Ink.fitText(ctx, b2.a + ' · ' + b2.f + (b2.src === 'sd' ? ' · SD 卡' : ' · 内置'),
            rowR.w - g.coverW - 130, TY.meta, 'sans'), tx, ry + 88, TY.meta, t.ink2);
          Ink.drawProgress(ctx, tx, ry + 112, 240, Math.round(b2.prog * 100));
          Ink.text(ctx, Math.round(b2.prog * 100) + '%', tx + 252, ry + 121, TY.meta, t.ink);
          /* 右侧极细 `>` 箭头：列表行本身就是一次点击，用它提示「可进入」。 */
          Ink.icon(ctx, 'chevR', rowR.x + rowR.w - 32, ry + g.rowH / 2, 20, t.ink3, 2);
          if (k2 < shown - 1) {
            Ink.hline(ctx, rowR.x + 20, ry + g.rowH + Math.round(g.gap / 2), rowR.w - 40, t.ink3, 1);
          }
          S.libCells.push({ x: rowR.x, y: rowR.y, w: rowR.w, h: rowR.h, b: b2 });
        }
      }
      bottomBar(ctx, S, '');
    },

    tap: function (x, y, S) {
      var chips = S.libChips || [];
      for (var i = 0; i < chips.length; i++) {
        if (inRect(x, y, chips[i])) { Lib.act(S, chips[i].k); return true; }
      }
      var pg = S.libPager;
      if (pg && inRect(x, y, pg.prev)) { S.libPage = Math.max(0, S.libPage - 1); return true; }
      if (pg && inRect(x, y, pg.next)) { S.libPage = Math.min(S.libPages - 1, S.libPage + 1); return true; }
      var cells = S.libCells || [];
      for (var c = 0; c < cells.length; c++) {
        if (!inRect(x, y, cells[c])) { continue; }
        var b = cells[c].b;
        /* 点收藏角标 = 取消收藏（角标画出来才有点击区，避免误触打开书）。 */
        if (b.fav && x >= cells[c].x + cells[c].w - 40 && y <= cells[c].y + 40) {
          b.fav = false;
          return true;
        }
        if (S.libMulti) { selToggle(S, b); } else { S.openBook(b); }
        return true;
      }
      if (navTap(x, y, S)) { return true; }
      return false;
    },
    dirty: function () { return null; }
  };

  /* ---------- 阅读 ---------- */
  function readerStyle(S) {
    var top = READER_TOP, bottom = READER_BOTTOM;
    return {
      family: S.family, fontSize: S.fontSize, lineHeight: S.lineHeight,
      marginX: S.margin, marginY: 8,
      contentW: W - 2 * S.margin,
      contentH: H - top - bottom - 16,
      justify: S.justify, tolerance: 20
    };
  }
  function drawLine(ctx, lay, line, x0, y, style) {
    var chars = lay.chars;
    var extra = 0;
    var cnt = line.end - line.start;
    if (style.justify && !line.hard && cnt > 1 && line.width < style.contentW) {
      extra = (style.contentW - line.width) / (cnt - 1);
    }
    var x = x0;
    ctx.font = '400 ' + style.fontSize + 'px ' + Ink.FONT_STACK(style.family);
    ctx.textBaseline = 'alphabetic';
    ctx.textAlign = 'left';
    ctx.fillStyle = Ink.rgb(style.fg);
    for (var i = line.start; i < line.end; i++) {
      var ch = chars[i];
      if (ch === '\n') { continue; }
      ctx.fillText(ch, x, y);
      x += T.adv(ch, style.fontSize, style.family) + extra;
    }
  }

  var READER_TOOLS = [['toc', '目录'], ['bookmark', '书签'], ['bars', '书签列表'],
                       ['settings', '设置'], ['target', '夜间']];
  var Reader = {
    title: '阅读', fullOnEnter: true,
    draw: function (ctx, S) {
      var t = Ink.th();
      var st = readerStyle(S);
      st.fg = t.ink;
      /* 阅读页是唯一允许纯白底的正文场景：沉浸阅读要最大对比，不铺浅灰。 */
      Ink.fillRect(ctx, 0, 0, W, H, t.paper);
      var txt = S.longText ? T.stressText() : T.novelText();
      var lay = T.layout(txt, st);
      S.lay = lay;
      if (S.page >= lay.pages.length) { S.page = lay.pages.length - 1; }
      if (S.page < 0) { S.page = 0; }
      var pg = lay.pages[S.page];
      var book = S.book || BOOKS[0];

      statusBar(ctx, S, sv(S, 'clock', '20:41'), '');
      /* 题头：书名 + 收藏图标。收藏 = 整本书，所以图标是「书签形 / 书签带 +」，
       * 与工具栏里那个「只标记书内位置」的书签按钮是两套语义，UI 上必须能一眼区分。 */
      Ink.text(ctx, Ink.fitText(ctx, book.t, W - 2 * MARGIN - 80, TY.body, 'sans', 600),
        MARGIN, 88, TY.body, t.ink2, { weight: 600 });
      var fv = { x: W - MARGIN - 44, y: HEAD_Y, w: 44, h: 44 };
      Ink.icon(ctx, book.fav ? 'bookmarkPlus' : 'bookmark', fv.x + 22, fv.y + 22, 24,
        book.fav ? t.ink : t.ink3, 2);
      S.favRect = fv;
      zone('soft', { x: 0, y: 0, w: W, h: READER_TOP });
      zone('soft', { x: 0, y: H - READER_BOTTOM, w: W, h: READER_BOTTOM });

      for (var i = 0; i < pg.count; i++) {
        var line = lay.lines[pg.first + i];
        var y = READER_TOP + 16 + (i + 1) * st.lineHeight - st.lineHeight * 0.28;
        drawLine(ctx, lay, line, st.marginX, y, st);
      }

      var pct = lay.pages.length ? Math.round((S.page + 1) / lay.pages.length * 100) : 0;
      S.readerPager = Ink.drawPager(ctx, W / 2 - 40, H - 40, S.page + 1, lay.pages.length, { r: 20 });
      /* 左章节 / 中页码 / 右百分比：三个位置各承担一种信息。
       * 上一版左下角又写了一遍百分比，和中间的页码重复，且左轻右轻、中间重。 */
      Ink.text(ctx, '第 ' + ((S.chapter | 0) + 1) + ' 章', MARGIN, H - 34, TY.meta, t.ink3);
      if (S.autoPage) {
        Ink.text(ctx, '自动翻页', W - MARGIN, H - 34, TY.meta, t.ink3, { align: 'right' });
      } else {
        Ink.text(ctx, pct + '%', W - MARGIN, H - 34, TY.meta, t.ink3, { align: 'right' });
      }

      if (S.readerMenu) {
        /* 悬浮工具栏：浮层用纸色 + 2 px 描边（接管态），内含进度条与 5 个线性图标。 */
        /* 工具栏上移让出底部：分页指示必须始终可见，且与工具栏之间留 ROW_GAP ——
        * 上一版 py 只让出 56 px，菜单底沿（968）正好压到页码圆（967）上，
        * 看起来像「圆被菜单切了一半」。 */
      var ph = 268, py = H - ph - 76;
        var pr = { x: MARGIN, y: py, w: W - 2 * MARGIN, h: ph };
        Ink.fillRR(ctx, pr.x, pr.y, pr.w, pr.h, R_MAIN, t.page);
        Ink.strokeRR(ctx, pr.x, pr.y, pr.w, pr.h, R_MAIN, t.ink, 2);
        Ink.text(ctx, '阅读菜单', pr.x + 32, py + 52, TY.subhead, t.ink, { weight: 600, track: TR.title });
        Ink.text(ctx, '第 ' + (S.page + 1) + ' / ' + lay.pages.length + ' 页 · ' + pct + '%',
          pr.x + pr.w - 32, py + 52, 16, t.ink2, { align: 'right' });
        var sl = { x: pr.x + 32, y: py + 76, w: pr.w - 64, h: 40 };
        Ink.drawSlider(ctx, sl.x, sl.y + 20, sl.w, lay.pages.length > 1 ?
          Math.round(S.page / (lay.pages.length - 1) * 100) : 0);
        S.progressRect = sl;
        var tb = { x: pr.x + 24, y: py + 136, w: pr.w - 48, h: 104 };
        Ink.fillPill(ctx, tb.x, tb.y, tb.w, tb.h, t.card);
        S.menuRects = [];
        for (var b = 0; b < READER_TOOLS.length; b++) {
          var sw = tb.w / READER_TOOLS.length;
          var cx = tb.x + sw * b + sw / 2;
          var on = (b === 4 && S.night);
          if (on) { Ink.fillCircle(ctx, cx, tb.y + 40, 26, t.ink); }
          Ink.icon(ctx, READER_TOOLS[b][0], cx, tb.y + 40, 24, on ? t.on : t.ink, 2);
          Ink.text(ctx, READER_TOOLS[b][1], cx, tb.y + 88, 14, t.ink2, { align: 'center' });
          S.menuRects.push({ x: tb.x + sw * b, y: tb.y, w: sw, h: tb.h, i: b });
        }
      }
    },
    tap: function (x, y, S) {
      if (S.readerMenu) {
        var rs = S.menuRects || [];
        for (var i = 0; i < rs.length; i++) {
          if (!inRect(x, y, rs[i])) { continue; }
          if (i === 0) { S.go('toc'); }
          else if (i === 1) { S.toggleBookmark(); }
          else if (i === 2) { S.go('bookmarks'); }
          else if (i === 3) { S.go('settings'); }
          else { S.night = !S.night; S.forceFull = true; }
          return true;
        }
        var p = S.progressRect;
        if (p && y >= p.y - 12 && y < p.y + p.h + 12) {
          var n = S.lay ? S.lay.pages.length : 1;
          S.page = Math.max(0, Math.min(n - 1, Math.round((x - p.x) / p.w * (n - 1))));
          return true;
        }
        S.readerMenu = false;
        return true;
      }
      if (inRect(x, y, S.favRect)) { (S.book || BOOKS[0]).fav = !(S.book || BOOKS[0]).fav; return true; }
      var pg = S.readerPager;
      if (pg && inRect(x, y, pg.prev)) { S.prevPage(); return true; }
      if (pg && inRect(x, y, pg.next)) { S.nextPage(); return true; }
      /* 三区点击：左 1/3 上一页，右 1/3 下一页，中间与顶部呼出菜单 */
      if (y < H * 0.2) { S.readerMenu = true; return true; }
      if (x < W / 3) { S.prevPage(); return true; }
      if (x > W * 2 / 3) { S.nextPage(); return true; }
      S.readerMenu = true;
      return true;
    },
    dirty: function () { return null; }
  };

  /* ---------- 目录 ---------- */
  var Toc = {
    title: '目录', fullOnEnter: false,
    draw: function (ctx, S) {
      var t = Ink.th();
      statusBar(ctx, S, sv(S, 'clock', '20:41'), '');
      headerRow(ctx, S, '目录', (S.book || BOOKS[0]).t);
      var ch = T.chapters();
      S.tocRects = [];
      for (var i = 0; i < ch.length; i++) {
        var r = { x: MARGIN, y: CONTENT_TOP_TIGHT + i * ROW_H, w: W - 2 * MARGIN, h: ROW_H - ROW_GAP };
        var cur = (i === S.chapter);
        /* 当前章 = 反白（黑底白字）：这是墨水屏上最省刷新、也最不靠描边的选中态。 */
        Ink.fillRR(ctx, r.x, r.y, r.w, r.h, R_MD, cur ? t.ink : t.card);
        Ink.text(ctx, Ink.fitText(ctx, ch[i].title, r.w - 160, 24, 'sans', cur ? 600 : 400),
          r.x + 28, r.y + 50, 24, cur ? t.on : t.ink, { weight: cur ? 600 : 400 });
        Ink.text(ctx, '第 ' + (i + 1) + ' 章', r.x + r.w - 28, r.y + 46, TY.meta,
          cur ? t.on : t.ink3, { align: 'right' });
        S.tocRects.push(r);
      }
      bottomBar(ctx, S, '');
    },
    tap: function (x, y, S) {
      if (inRect(x, y, S.backRect) || y < STATUS_H) { S.go('reader'); return true; }
      var rs = S.tocRects || [];
      for (var i = 0; i < rs.length; i++) {
        if (inRect(x, y, rs[i])) {
          S.chapter = i;
          S.page = Math.round((S.lay ? S.lay.pages.length : 1) * i / rs.length);
          S.go('reader');
          return true;
        }
      }
      if (navTap(x, y, S)) { return true; }
      return false;
    },
    dirty: function () { return null; }
  };

  /* ---------- 书签 ---------- */
  var Marks = {
    title: '书签', fullOnEnter: false,
    draw: function (ctx, S) {
      var t = Ink.th();
      statusBar(ctx, S, sv(S, 'clock', '20:41'), '');
      /* 书签 = 书内某个位置；这里明说，避免和「收藏 = 整本书」混淆。 */
      headerRow(ctx, S, '书签', S.bookmarks.length + ' 条 · 书签只标记书内位置');
      if (!S.bookmarks.length) {
        Ink.drawStatePage(ctx, 'empty', '还没有书签', '阅读时点菜单里的「书签」添加');
        bottomBar(ctx, S, '');
        return;
      }
      S.markRects = [];
      for (var i = 0; i < S.bookmarks.length; i++) {
        var bm = S.bookmarks[i];
        var r = { x: MARGIN, y: CONTENT_TOP_TIGHT + i * ROW_H, w: W - 2 * MARGIN, h: ROW_H - ROW_GAP };
        Ink.fillRR(ctx, r.x, r.y, r.w, r.h, R_MD, t.card);
        Ink.text(ctx, '第 ' + (bm.page + 1) + ' 页', r.x + 28, r.y + 30, TY.body, t.ink, { weight: 600 });
        Ink.text(ctx, bm.time, r.x + r.w - 28, r.y + 30, TY.meta, t.ink3, { align: 'right' });
        Ink.text(ctx, Ink.fitText(ctx, bm.note, r.w - 56, TY.meta, 'sans'), r.x + 28, r.y + 58, TY.meta, t.ink2);
        S.markRects.push(r);
      }
      bottomBar(ctx, S, '');
    },
    tap: function (x, y, S) {
      if (inRect(x, y, S.backRect) || y < STATUS_H) { S.go('reader'); return true; }
      var rs = S.markRects || [];
      for (var i = 0; i < rs.length; i++) {
        if (inRect(x, y, rs[i])) { S.page = S.bookmarks[i].page; S.go('reader'); return true; }
      }
      if (navTap(x, y, S)) { return true; }
      return false;
    },
    dirty: function () { return null; }
  };

  /* ---------- 设置 ---------- */
  var SETTINGS = [
    { k: 'display', title: '显示', sub: '刷新与前光', items: ['刷新方式', '前光亮度', '色温', '待机壁纸', '语言'],
      note: ['分区残影预算按像素灰度差决定刷法，纯文字页多数只做局刷。',
             '前光是冷 / 暖双通道，色温只能偏向一侧，不能真正混色。',
             '待机壁纸与锁屏共用一套版式，长按可循环切换。'] },
    { k: 'reading', title: '阅读', sub: '排版与翻页', items: ['默认字号', '默认字体', '行距', '边距', '翻页方式'],
      note: ['字号 / 行距 / 边距改动后立即重排，页码按进度百分比换算。',
             '抗锯齿只作用于正文，设置面板保持锐利（ADR-20）。',
             '点击分区翻页：左 1/3 上一页、右 1/3 下一页、中间呼出菜单。'] },
    { k: 'power', title: '电源', sub: '休眠与电池', items: ['休眠超时', '触摸唤醒', '自动关机', '电池信息', '恢复出厂'],
      note: ['硬件限制：PA26（触摸）不在 AON 唤醒源内，待机下触摸无法唤醒。',
             '开启「触摸唤醒」后设备停在 deep 档，代价是待机电流更高。',
             '恢复出厂只清 user 分区，A/B 槽与固件不受影响。'] },
    { k: 'about', title: '关于', sub: '版本与存储', items: ['固件版本', 'A/B 槽状态', '防回滚计数', '存储空间', '研墨（全刷）'],
      note: ['A/B 双槽：升级写非活动槽，签名与 CRC 校验通过才切换。',
             '防回滚只拒绝更旧的包，相同版本允许重刷 —— 救砖通道不能断。',
             '「研墨」是一次显式整屏全刷，用于清掉积累的残影。'] }
  ];
  var LOCK_STYLES = ['ticket', 'halftone', 'rings', 'transparent', 'collage', 'wallpaper'];
  var LOCK_NAMES = { ticket: '阅读票根', halftone: '复古波点', rings: '水波环纹',
                     transparent: '透明书封', collage: '书架拼贴', wallpaper: '自选壁纸' };
  function lockStyleOf(S) {
    var s = sv(S, 'lockStyle', 'ticket');
    return LOCK_STYLES.indexOf(s) >= 0 ? s : 'ticket';
  }
  function settingValue(S, name) {
    switch (name) {
      case '刷新方式': return '分区残影预算';
      case '休眠超时': return '2s / 30s / 120s / 3600s';
      case '自动关机': return '关';
      case '电池信息': return sv(S, 'batteryPct', 76) + '% · 3980 mV';
      case '固件版本': return 'INK601 1.0.0';
      case 'A/B 槽状态': return 'APP_A 活动 · SYSRES_A 活动';
      case '防回滚计数': return 'sec=7（只拒绝更旧的包）';
      case '存储空间': return 'user 41.2 / 64 MB';
      case '默认字号': return S.fontSize + ' px';
      case '默认字体': return { sans: '黑体', serif: '宋体', kai: '楷体' }[S.family] || '黑体';
      case '行距': return S.lineHeight + ' px';
      case '边距': return S.margin + ' px';
      case '翻页方式': return '点击 / 滑动';
      case '语言': return '简体中文';
      case '待机壁纸': return LOCK_NAMES[lockStyleOf(S)];
      case '研墨（全刷）': return '手动全刷一次';
      case '恢复出厂': return '需要二次确认';
      default: return '默认';
    }
  }
  var Settings = {
    title: '设置', fullOnEnter: false,
    draw: function (ctx, S) {
      var t = Ink.th();
      statusBar(ctx, S, sv(S, 'clock', '20:41'), '');
      headerRow(ctx, S, '设置', SETTINGS[S.setTab].sub);
      var tabW = (W - 2 * MARGIN) / 4;
      S.tabRects = [];
      for (var i = 0; i < 4; i++) {
        var on = (i === S.setTab);
        var r = { x: MARGIN + i * tabW, y: CTRL_Y, w: tabW - 8, h: CTRL_H };
        Ink.drawButton(ctx, r, SETTINGS[i].title, { size: TY.body, inverse: on, radius: Ink.pillR(r.w, r.h) });
        S.tabRects.push(r);
      }
      var items = SETTINGS[S.setTab].items;
      S.itemRects = [];
      /* 行高固定 96（与目录行、列表书架同一条），容器高度 = 行数 × 96 + 上下内边距。
       * 上一版把 5 行摊满到 740 px，单行 148 px —— 空白全在行里，读起来像漏了内容。
       * 条目少时容器自己收口，剩下的版面交给下面那张「说明」卡，而不是拉大行距。 */
      var PAD_V = 8;
      var listH = items.length * ROW_H + PAD_V * 2;
      var listR = { x: MARGIN, y: CONTENT_TOP, w: W - 2 * MARGIN, h: listH };
      Ink.fillRR(ctx, listR.x, listR.y, listR.w, listR.h, R_LG, t.card);
      for (var k = 0; k < items.length; k++) {
        var name = items[k];
        var rr = { x: listR.x, y: listR.y + PAD_V + k * ROW_H, w: listR.w, h: ROW_H };
        var midY = rr.y + Math.round(ROW_H / 2);
        /* 分隔线只画在行之间，且两端留 28 px 内缩：通到容器边缘会像被切开。 */
        if (k > 0) {
          Ink.hline(ctx, rr.x + 28, rr.y, rr.w - 56, t.ink4, 1);
        }
        Ink.text(ctx, name, rr.x + 28, midY + 6, TY.body, t.ink, { weight: 500 });
        var vx = rr.x + rr.w - 28, vy = midY + 7;
        if (name === '触摸唤醒') {
          Ink.drawSwitch(ctx, vx - 72, midY - 18, !!S.touchWake);
          Ink.text(ctx, S.touchWake ? '开（更耗电）' : '关', vx - 88, vy, TY.meta, t.ink2, { align: 'right' });
        } else if (name === '前光亮度' || name === '色温') {
          var v = name === '前光亮度' ? S.blBright : S.blCt;
          rr.sx = vx - 268; rr.sw = 176;
          Ink.drawSlider(ctx, rr.sx, midY, rr.sw, v);
          Ink.text(ctx, String(v), vx, vy, TY.meta, t.ink, { align: 'right', weight: 600 });
        } else {
          Ink.text(ctx, settingValue(S, name), vx, vy, TY.meta,
            name === '恢复出厂' ? t.ink3 : t.ink2, { align: 'right' });
        }
        S.itemRects.push(rr);
      }
      zone('soft', listR);

      /* 说明卡：R_MD 比容器低一级，层级靠圆角与底色分层，不靠描边。 */
      var noteR = { x: MARGIN, y: listR.y + listR.h + ROW_GAP, w: W - 2 * MARGIN,
                    h: CONTENT_BOTTOM - (listR.y + listR.h + ROW_GAP) };
      var noteLines = SETTINGS[S.setTab].note || [];
      if (noteLines.length && noteR.h >= 120) {
        Ink.fillRR(ctx, noteR.x, noteR.y, noteR.w, noteR.h, R_MD, t.paper);
        /* 文本块在卡内竖直居中：卡片高度由版面决定（不是由行数决定），
         * 固定顶部对齐会在条目少时留下一条明显的空底边。
         * blockH 按「视觉高」算（标题帽高 20 + 间 26 + 行距 + 降部 14），
         * 不是按基线差算 —— 后者会让整块偏下 10 px。 */
        var LH = 30;
        var blockH = 20 + 26 + (noteLines.length - 1) * LH + 14;
        var y0 = noteR.y + Math.max(24, Math.round((noteR.h - blockH) / 2));
        Ink.text(ctx, '说明', noteR.x + 28, y0 + 20, TY.meta, t.ink, { weight: 600 });
        var ly = y0 + 20 + 26;
        for (var q = 0; q < noteLines.length; q++) {
          Ink.text(ctx, Ink.fitText(ctx, noteLines[q], noteR.w - 56, TY.meta, 'sans'),
            noteR.x + 28, ly, TY.meta, t.ink2);
          ly += LH;
        }
        zone('soft', noteR);
      }
      bottomBar(ctx, S, '');
    },
    tap: function (x, y, S) {
      if (inRect(x, y, S.backRect) || y < STATUS_H) { S.go('reader'); return true; }
      var tabs = S.tabRects || [];
      for (var i = 0; i < tabs.length; i++) {
        if (inRect(x, y, tabs[i])) { S.setTab = i; return true; }
      }
      var items = SETTINGS[S.setTab].items;
      var rs = S.itemRects || [];
      for (var k = 0; k < rs.length; k++) {
        if (!inRect(x, y, rs[k])) { continue; }
        var nm = items[k];
        if (nm === '触摸唤醒') { S.touchWake = !S.touchWake; }
        else if (nm === '前光亮度') { S.blBright = clampPct((x - rs[k].sx) / rs[k].sw * 100); }
        else if (nm === '色温') { S.blCt = clampPct((x - rs[k].sx) / rs[k].sw * 100); }
        else if (nm === '待机壁纸') {
          S.lockStyle = LOCK_STYLES[(LOCK_STYLES.indexOf(lockStyleOf(S)) + 1) % LOCK_STYLES.length];
        }
        else if (nm === '研墨（全刷）') { S.forceFull = true; }
        else if (nm === '恢复出厂') { S.go('edge'); }
        return true;
      }
      if (navTap(x, y, S)) { return true; }
      return false;
    },
    dirty: function () { return null; }
  };

  /* ---------- 前光 ---------- */
  function blMap(bright, ct, gammaTenths) {
    var lvl = Math.pow(bright / 100, gammaTenths / 10);
    var cold = Math.round(255 * lvl * ct / 100);
    var warm = Math.round(255 * lvl * (100 - ct) / 100);
    return { cold: Math.min(255, cold), warm: Math.min(255, warm), lvl: lvl };
  }
  var Light = {
    title: '前光', fullOnEnter: false,
    draw: function (ctx, S) {
      var t = Ink.th();
      var m = blMap(S.blBright, S.blCt, 6);
      statusBar(ctx, S, sv(S, 'clock', '20:41'), '');
      headerRow(ctx, S, '前光', 'LM3630A · 冷暖独立');
      /* 预览：亮度改变纸色明度，色温改变冷暖倾向（灰度表达不了色相，
         这里只演示亮度；色温的物理效果需要真机确认）。灰度必须量化回 16 级。 */
      var pv = Ink.quant(Math.round(255 - (255 - 235) * m.lvl));
      var card = { x: MARGIN, y: CONTENT_TOP_TIGHT, w: W - 2 * MARGIN, h: 296 };
      Ink.fillRR(ctx, card.x, card.y, card.w, card.h, R_MAIN, pv);
      zone('strong', card);
      Ink.text(ctx, '前光预览（仅亮度，色温需真机）', W / 2, card.y + 160, TY.body, t.ink, { align: 'center' });

      var info = { x: MARGIN, y: card.y + card.h + ROW_GAP, w: W - 2 * MARGIN, h: 320 };
      Ink.fillRR(ctx, info.x, info.y, info.w, info.h, R_MAIN, t.card);
      Ink.text(ctx, 'cold = 255 × (B/100)^0.6 × CT/100', info.x + 32, info.y + 60, 18, t.ink2);
      Ink.text(ctx, 'warm = 255 × (B/100)^0.6 × (100−CT)/100', info.x + 32, info.y + 92, 18, t.ink2);
      Ink.text(ctx, '冷通道 ch0 = ' + m.cold, info.x + 32, info.y + 148, TY.subhead, t.ink, { weight: 600 });
      Ink.text(ctx, '暖通道 ch1 = ' + m.warm, info.x + 32, info.y + 190, TY.subhead, t.ink, { weight: 600 });
      Ink.text(ctx, '亮度 B = ' + S.blBright + ' · 色温 CT = ' + S.blCt + ' · γ = 0.6',
        info.x + 32, info.y + 234, 18, t.ink2);
      Ink.text(ctx, '前光只影响观感，不改变帧缓冲灰度；锁屏可配合低亮度前光。',
        info.x + 32, info.y + 270, 16, t.ink3);

      var r1 = { x: MARGIN, y: info.y + info.h + 40, w: W - 2 * MARGIN, h: 40 };
      var r2 = { x: MARGIN, y: r1.y + 60, w: W - 2 * MARGIN, h: 40 };
      Ink.text(ctx, '亮度', r1.x, r1.y - 4, 18, t.ink2);
      Ink.drawSlider(ctx, r1.x, r1.y + 20, r1.w, S.blBright);
      Ink.text(ctx, '色温（0 全暖 / 100 全冷）', r2.x, r2.y - 4, 18, t.ink2);
      Ink.drawSlider(ctx, r2.x, r2.y + 20, r2.w, S.blCt);
      S.lightRects = [r1, r2];
      bottomBar(ctx, S, '');
    },
    tap: function (x, y, S) {
      if (inRect(x, y, S.backRect) || y < STATUS_H) { S.go('settings'); return true; }
      var r = S.lightRects;
      if (r && y >= r[0].y - 16 && y < r[0].y + 56) {
        S.blBright = clampPct((x - r[0].x) / r[0].w * 100);
        return true;
      }
      if (r && y >= r[1].y - 16 && y < r[1].y + 56) {
        S.blCt = clampPct((x - r[1].x) / r[1].w * 100);
        return true;
      }
      if (navTap(x, y, S)) { return true; }
      return false;
    },
    dirty: function () { return null; }
  };

  /* ---------- 待机 / 锁屏（ADR-19） ----------
   * 锁屏是内容展示面：把书的内容与封面做成可分享的视觉卡片。
   * 票根装饰白名单（齿孔 / 虚线 / 粗黑+虚线进度 / 背景模糊）只在 ticket 样式里出现。 */
  function ticketPath(ctx, x, y, w, h, r, nr, pitch) {
    ctx.beginPath();
    ctx.moveTo(x + r, y);
    ctx.lineTo(x + w - r, y);
    ctx.arc(x + w - r, y + r, r, -Math.PI / 2, 0);
    ctx.lineTo(x + w, y + h);
    /* 底部邮票齿孔：缺口直接写进路径，而不是「先画再擦」——
     * 擦除会露出背景的斑驳灰，边缘永远对不齐。 */
    var n = Math.floor((w - 2 * nr) / pitch);
    var left = x + (w - n * pitch) / 2;
    for (var i = n - 1; i >= 0; i--) {
      ctx.arc(left + i * pitch + pitch / 2, y + h, nr, 0, Math.PI, true);
    }
    ctx.lineTo(x, y + h);
    ctx.lineTo(x, y + r);
    ctx.arc(x + r, y + r, r, Math.PI, Math.PI * 1.5);
    ctx.closePath();
  }

  function lockHead(ctx, S) {
    var t = Ink.th();
    var r = { x: MARGIN, y: 48, w: W - 2 * MARGIN, h: 150 };
    Ink.fillRR(ctx, r.x, r.y, r.w, r.h, R_MAIN, t.paper);
    Ink.text(ctx, sv(S, 'clock', '20:41'), r.x + 40, r.y + 84, 64, t.ink, { weight: 300 });
    Ink.text(ctx, '12 月 8 日 星期二', r.x + 40, r.y + 120, TY.body, t.ink2);
    var pct = sv(S, 'batteryPct', 76);
    Ink.drawBattery(ctx, r.x + r.w - 100, r.y + 60, 48, 26, pct, t.ink);
    Ink.text(ctx, pct + '%', r.x + r.w - 112, r.y + 82, 22, t.ink2, { align: 'right' });
    return r;
  }

  function lockFooter(ctx, S) {
    var t = Ink.th();
    var st = lockStyleOf(S);
    var rects = [];
    var chip = Ink.drawChip(ctx, MARGIN, H - 72, '样式 ' + LOCK_NAMES[st], { size: 18, h: 56, on: true });
    chip.k = 'style';
    rects.push(chip);
    if (st === 'wallpaper') {
      var c2 = Ink.drawChip(ctx, chip.x + chip.w + 12, H - 72,
        '壁纸 ' + (((sv(S, 'lockWallpaper', 0) | 0) % 3) + 1) + ' / 3', { size: 18, h: 56 });
      c2.k = 'wall';
      rects.push(c2);
    }
    S.lockRects = rects;
    Ink.text(ctx, S.touchWake ? '触摸屏幕唤醒' : '开盖或按电源键唤醒', W - MARGIN, H - 46, 16, t.ink2,
      { align: 'right' });
    if (!S.touchWake) {
      Ink.text(ctx, '待机下触摸不可唤醒：PA26 不在 AON 唤醒源内', W - MARGIN, H - 24, 14, t.ink3,
        { align: 'right' });
    }
  }

  function drawLockTicket(ctx, S, book, pct) {
    var t = Ink.th();
    /* 背景「全局模糊」：16 级灰上没有高斯核。细格随机 = 马赛克，看着像屏幕脏；
     * 改用几块**只差一级灰**的大色斑，远看是「糊掉的一片」，近看仍是 16 级灰。 */
    Ink.fillRect(ctx, 0, 0, W, H, nv(S.night, G[13]));
    var smoke = [[0.02, 0.06, 0.62, 0.30], [0.52, 0.02, 0.46, 0.22],
                 [0.00, 0.52, 0.48, 0.34], [0.46, 0.58, 0.54, 0.36]];
    for (var si = 0; si < smoke.length; si++) {
      var sb = smoke[si];
      Ink.fillRR(ctx, W * sb[0], H * sb[1], W * sb[2], H * sb[3], R_MAIN,
        nv(S.night, G[12]));
    }
    var x = 64, y = 72, w = W - 128, h = 800;
    ticketPath(ctx, x, y, w, h, R_MAIN, 12, 30);
    Ink.setGray(ctx, t.paper);
    ctx.fill();
    /* 上部大图 ≈ 1:1.5 */
    var imgW = 280, imgH = 420, imgX = Math.round((W - imgW) / 2), imgY = y + 32;
    drawCover(ctx, imgX, imgY, imgW, imgH, book, S.books.indexOf(book),
      { night: S.night, edge: TK.ink4, edgeW: 1 });
    zone('strong', { x: imgX, y: imgY, w: imgW, h: imgH });
    /* 中部虚线分割 */
    var dy = imgY + imgH + 28;
    Ink.dashH(ctx, x + 32, dy, w - 64, t.ink, 2, 10, 8);
    /* 下部文本 */
    var ty = dy + 44;
    Ink.text(ctx, Ink.fitText(ctx, book.t, w - 64, TY.title, 'sans', 600), W / 2, ty, TY.title, t.ink,
      { align: 'center', weight: 600, track: TR.title });
    Ink.text(ctx, book.a + ' · ' + book.f, W / 2, ty + 34, TY.meta, t.ink3, { align: 'center' });
    /* 进度条：粗黑实线（已读）+ 虚线（未读）对比 */
    Ink.drawTicketProgress(ctx, x + 64, ty + 78, w - 128, pct);
    Ink.text(ctx, '已读 ' + pct + '%', x + 64, ty + 112, TY.meta, t.ink2);
    Ink.text(ctx, '第 ' + ((S.chapter | 0) + 1) + ' 章', x + w - 64, ty + 112, TY.meta, t.ink2,
      { align: 'right' });
    Ink.text(ctx, sv(S, 'clock', '20:41'), W / 2, ty + 178, TY.display, t.ink,
      { align: 'center', weight: 300, track: TR.display });
    Ink.text(ctx, '12 月 8 日 星期二 · 电量 ' + sv(S, 'batteryPct', 76) + '%', W / 2, ty + 216, TY.body,
      t.ink2, { align: 'center' });
  }

  /* 波点 / 环纹共用的「内容亮度场」：用封面图案的解析近似当内容，值域 0（最黑）..1（最白）。 */
  function contentField(x, y) {
    var u = x / W, v = y / H;
    var lum = 1;
    if (u > 0.12 && u < 0.88 && v > 0.24 && v < 0.40) { lum = 0.35; }
    var dx = u - 0.5, dy = (v - 0.62) * 1.4;
    var d = Math.sqrt(dx * dx + dy * dy);
    if (d < 0.28 && (Math.floor(d * 26) % 2 === 0)) { lum = 0.2; }
    if (v > 0.80 && v < 0.86) { lum = 0.1; }
    return lum;
  }

  function drawLockHalftone(ctx, S) {
    var t = Ink.th();
    Ink.fillRect(ctx, 0, 0, W, H, t.paper);
    /* 复古波点：网点只用两极灰（1-bit 半调），密度（半径）随内容变化。
       这是墨水屏上最省刷新的「图像」做法 —— 整屏只有黑点和白底两种灰。 */
    var cell = 10;
    for (var cy = 0; cy < H; cy += cell) {
      for (var cx = 0; cx < W; cx += cell) {
        var lum = contentField(cx + cell / 2, cy + cell / 2);
        var r = (1 - lum) * cell * 0.62;
        if (r >= 0.8) { Ink.fillCircle(ctx, cx + cell / 2, cy + cell / 2, r, t.ink); }
      }
    }
  }

  function drawLockRings(ctx, S) {
    var t = Ink.th();
    Ink.fillRect(ctx, 0, 0, W, H, t.paper);
    /* 水波环纹：同心环，线宽随半径递减；每隔三圈用三级灰，环纹才有层次。 */
    var cx = W / 2, cy = 470, i = 0;
    for (var r = 12; r < 760; r += 14, i++) {
      var k = r / 760;
      Ink.ring(ctx, cx, cy, r, (i % 3 === 2) ? t.ink3 : t.ink, 2 + Math.round(4 * (1 - k)));
    }
  }

  var ART_W = 360, ART_H = 540, artCache = {}, artCount = 0;
  /* 透明书封的图案：先按普通封面画到离屏画布，再做「白底处理」。
   * 白底处理只去掉与画布边缘相连的白色区域，保留封闭图案内部的白色 ——
   * 做法是从四条边做一次泛洪，命中的白色像素 alpha 归零。 */
  function transparentArt(book, night) {
    var key = book.t + '|' + (night ? 1 : 0);
    if (artCache[key] !== undefined) { return artCache[key]; }
    var out = null;
    try {
      var c = Ink.makeCanvas(ART_W, ART_H);
      var x = c.getContext('2d');
      drawCover(x, 0, 0, ART_W, ART_H, book, 0, { night: night, edge: null });
      var img = x.getImageData(0, 0, ART_W, ART_H);
      var d = img.data;
      var seen = new Uint8Array(ART_W * ART_H);
      var stack = [];
      var i, j;
      for (i = 0; i < ART_W; i++) { stack.push(i); stack.push((ART_H - 1) * ART_W + i); }
      for (j = 0; j < ART_H; j++) { stack.push(j * ART_W); stack.push(j * ART_W + ART_W - 1); }
      while (stack.length) {
        var p = stack.pop();
        if (seen[p]) { continue; }
        seen[p] = 1;
        var q = p * 4;
        if (d[q] < 238 || d[q + 1] < 238 || d[q + 2] < 238) { continue; }
        d[q + 3] = 0;
        var px = p % ART_W, py = (p / ART_W) | 0;
        if (px > 0) { stack.push(p - 1); }
        if (px < ART_W - 1) { stack.push(p + 1); }
        if (py > 0) { stack.push(p - ART_W); }
        if (py < ART_H - 1) { stack.push(p + ART_W); }
      }
      x.putImageData(img, 0, 0);
      out = c;
    } catch (e) { out = null; }
    artCache[key] = out;
    if (++artCount > 8) { artCache = {}; artCount = 0; artCache[key] = out; }
    return out;
  }

  function drawLockTransparent(ctx, S, book) {
    var t = Ink.th();
    /* 透明书封：把图案叠在「锁屏前的那个页面」上，保留整张画布的比例与位置。
       场景缺失 / 画不出来时退化成浅灰底，绝不留黑屏。 */
    var prev = sv(S, 'prevScene', 'library');
    if (prev === 'standby') { prev = 'library'; }
    var sc = global.InkScenes[prev] || (global.InkApps && global.InkApps[prev]);
    var drew = false;
    if (sc && sc.draw) {
      try { sc.draw(ctx, S); drew = true; } catch (e) { drew = false; }
    }
    if (!drew) { Ink.fillRect(ctx, 0, 0, W, H, t.page); }
    var art = transparentArt(book, !!S.night);
    if (art) {
      ctx.drawImage(art, Math.round((W - ART_W) / 2), 230);
      zone('strong', { x: Math.round((W - ART_W) / 2), y: 230, w: ART_W, h: ART_H });
    }
    lockHead(ctx, S);
  }

  function drawLockCollage(ctx, S) {
    var t = Ink.th();
    Ink.fillRect(ctx, 0, 0, W, H, t.page);
    /* 书架拼贴：多本封面平铺。封面是矩形物，所以拼贴也保持直角，只靠投影分层。 */
    var cols = 4, gap = 16;
    var cw = Math.floor((W - 2 * MARGIN - (cols - 1) * gap) / cols);
    var ch = Math.round(cw * 1.42);
    var list = S.books.slice(0, 12);
    for (var i = 0; i < list.length; i++) {
      var c = i % cols, r = Math.floor(i / cols);
      var x = MARGIN + c * (cw + gap), y = 214 + r * (ch + gap);
      drawCover(ctx, x, y, cw, ch, list[i], S.books.indexOf(list[i]),
        { night: S.night, shadow: true, shadowBase: G[13], shadowV: G[9], spread: 8, steps: 3 });
      zone('strong', { x: x, y: y, w: cw, h: ch });
    }
  }

  function drawLockWallpaper(ctx, S) {
    var t = Ink.th();
    var idx = (sv(S, 'lockWallpaper', 0) | 0) % 3;
    Ink.fillRect(ctx, 0, 0, W, H, t.paper);
    if (idx === 0) {
      /* 壁纸 1：几何山脊，1-bit 线条 */
      ctx.strokeStyle = Ink.rgb(t.ink2);
      ctx.lineWidth = 2;
      for (var k = 0; k < 4; k++) {
        ctx.beginPath();
        ctx.moveTo(0, 700 + k * 40);
        for (var x = 0; x <= W; x += 40) {
          ctx.lineTo(x, 700 + k * 40 - Math.sin((x + k * 90) / 90) * 40 - k * 6);
        }
        ctx.stroke();
      }
    } else if (idx === 1) {
      /* 壁纸 2：抖动渐变 + 几块灰阶体块 */
      ditherRect(ctx, 0, 220, W, H - 220, nv(S.night, G[14]), nv(S.night, G[6]), 8);
      Ink.fillRect(ctx, 80, 300, 220, 300, nv(S.night, G[4]));
      Ink.fillRect(ctx, 340, 380, 300, 220, nv(S.night, G[8]));
      Ink.fillRect(ctx, 200, 640, 380, 120, nv(S.night, G[2]));
    } else {
/* 壁纸 3：同心圆角框。原先是直角方框 + 2 px 描边，和全局圆角语言冲突，
       * 也过于「海报」；改成 1 px 发丝 + 与 R_MD 同族的圆角，像刻线而不是边框。 */
      for (var i = 0; i < 9; i++) {
        var inset = 24 + i * 44;
        if (W - inset * 2 <= 0 || H - inset * 2 <= 0) { break; }
        Ink.strokeRR(ctx, inset, inset + 60, W - inset * 2, H - inset * 2 - 120, R_MD,
          nv(S.night, i % 2 ? G[4] : G[9]), 1);
      }
    }
  }

  var Standby = {
    title: '待机', fullOnEnter: true,
    draw: function (ctx, S) {
      var book = S.book || BOOKS[0];
      var pct = Math.round((book.prog || 0) * 100);
      var st = lockStyleOf(S);
      /* 锁屏整屏都是材质 / 图片区，按强整理处理。 */
      zone('strong', { x: 0, y: 0, w: W, h: H });
      if (st === 'ticket') { drawLockTicket(ctx, S, book, pct); }
      else if (st === 'halftone') { drawLockHalftone(ctx, S); lockHead(ctx, S); }
      else if (st === 'rings') { drawLockRings(ctx, S); lockHead(ctx, S); }
      else if (st === 'transparent') { drawLockTransparent(ctx, S, book); }
      else if (st === 'collage') { drawLockCollage(ctx, S); lockHead(ctx, S); }
      else { drawLockWallpaper(ctx, S); lockHead(ctx, S); }
      lockFooter(ctx, S);
    },
    tap: function (x, y, S) {
      var rs = S.lockRects || [];
      for (var i = 0; i < rs.length; i++) {
        if (!inRect(x, y, rs[i])) { continue; }
        if (rs[i].k === 'wall') {
          S.lockWallpaper = ((sv(S, 'lockWallpaper', 0) | 0) + 1) % 3;
        } else {
          S.lockStyle = LOCK_STYLES[(LOCK_STYLES.indexOf(lockStyleOf(S)) + 1) % LOCK_STYLES.length];
        }
        return true;
      }
      /* 锁屏保留画面：唤醒后回到锁屏前的使用状态（无密码时）。 */
      var prev = sv(S, 'prevScene', 'library');
      S.go(prev === 'standby' ? 'library' : prev);
      return true;
    },
    dirty: function () { return null; }
  };

  global.InkScenes = {
    BOOKS: BOOKS, statusBar: statusBar, bottomBar: bottomBar, drawCover: drawCover,
    readerStyle: readerStyle, blMap: blMap,
    library: Lib, reader: Reader, toc: Toc, bookmarks: Marks,
    settings: Settings, frontlight: Light, standby: Standby,
    /* 以下为新增导出：供集成阶段与自动化断言使用 */
    SHELF_STYLES: SHELF_STYLES, LOCK_STYLES: LOCK_STYLES, LOCK_NAMES: LOCK_NAMES,
    perPageOf: perPageOf, shelfStyleOf: shelfStyleOf, lockStyleOf: lockStyleOf,
    ditherRect: ditherRect
  };
})(window);
