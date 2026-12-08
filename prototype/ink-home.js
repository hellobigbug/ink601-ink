/* ink-home.js —— 首页组件桌面（ADR-17）
 *
 * 为什么这样写：
 *  - 首页不是「固定布局的一张图」，而是**组件位**：单/双、左右可换、底色可换。
 *    所以这里先算槽位矩形，再按当前类型分派绘制，布局与组件互不耦合。
 *  - 时钟/天气是两组互不相通的样式族：时钟只在自己 4 个变体里循环，天气只在自己 3 个
 *    变体里循环。串族会让「换个时钟样子」变成「时钟变没了」，属于交互事故。
 *  - 天气数据要靠手机 BLE 代理（BC-601 无 WiFi）。没有代理时**必须有「未连接」态**：
 *    空白组件位会被误读成加载失败，而真相是「缺数据源」，两种语义完全不同。
 *  - 组件卡片是图形/封面区，按 ADR-21 登记为**强整理**；状态栏、控制行、继续阅读、
 *    记录区是文字/列表性质，登记为**柔和**。
 *  - 状态字段一律取安全默认值：本文件要能独立跑通，集成时 ink-app.js 才补齐 S。
 */
(function (global) {
  'use strict';

  var Ink = global.Ink, SC = global.InkScenes;
  var W = Ink.W, G = Ink.GRAY;
  var TY = Ink.TYPE, SP = Ink.SPACE
  var R_LG = Ink.R_LG, R_MD = Ink.R_MD, R_XS = Ink.R_XS;
  var R_MAIN = Ink.R_MAIN, R_SMALL = Ink.R_SMALL, MARGIN = Ink.MARGIN;

/* ---------- 布局（全部落在 8 px 网格上，且与其它页面共用同一条竖直节奏） ----------
   *   48 状态栏 │ 120..928 内容 │ 952..1008 底栏
   * 首页只保留三段：组件卡 / 继续阅读 / 阅读记录，**两处段间距都等于 GAP**。
   * 上一版顶部还有一行「底色 / 双组件 / 交换」配置胶囊——那是设置项，不是首页内容，
   * 占了整整一行还把内容顶到 188，首页因此头重脚轻。现在这些开关只在调试面板与
   * 长按浏览态里，首页画布上不再出现任何控件。
   * 卡片高度由「剩余空间 − 两段 − 两间隙」反推，改任何一段，间距仍相等。 */
  var STATUS_H = 48;                       // 状态栏
  var TOP = 120;                           // 卡片顶（= 其它页控制行所在的那条线）
  var GAP = 20;                            // 段间距（两处相等）
  var CONT_H = 88;                         // 继续阅读
  var LOG_H = 240;                         // 阅读记录
  var CARD_H = 928 - TOP - CONT_H - LOG_H - GAP * 2;   // 440
  var CONT_Y = TOP + CARD_H + GAP;         // 580
  var LOG_Y = CONT_Y + CONT_H + GAP;       // 688
  var BROWSE_Y = CONT_Y, BROWSE_H = 928 - CONT_Y;   // 样式浏览面板（浏览态占下半屏）

  /* Hero 数字：组件卡片里唯一允许「超大字号」的地方。
   * 它不参与六级字号阶，而是按卡宽取 8 px 阶梯（64/72/…/104）——
   * 单组件卡得 104、双组件卡得 88，同一套公式出两种结果，
   * 换布局时数字自己跟着缩放，不需要为每种组件各写一个字号。 */
  function heroSize(w) {
    return Math.round(Math.min(104, Math.max(64, w * 0.26)) / 8) * 8;
  }
  /* ---------- 组件类型与族 ---------- */
  var CLOCK_TYPES = ['clock_wide', 'clock_dial', 'clock_dots', 'clock_lace'];
  var WEATHER_TYPES = ['weather_std', 'weather_dots', 'weather_wide'];
  var COVER_TYPES = ['cover'];
  var WIDGET_TYPES = CLOCK_TYPES.concat(WEATHER_TYPES).concat(COVER_TYPES);

  var WIDGET_NAMES = {
    clock_wide: '时钟 · 宽版', clock_dial: '时钟 · 圆盘',
    clock_dots: '时钟 · 点阵', clock_lace: '时钟 · 花边',
    weather_std: '天气 · 标准', weather_dots: '天气 · 点阵',
    weather_wide: '天气 · 宽版',
    cover: '书籍封面'
  };

  /* 浏览态当前槽位：临时 UI 状态，不进 NVM，也不塞进 S（S 只存最终结果）。 */
  var browseSlot = 0;

  /* ---------- 小工具 ---------- */
  function sv(S, k, d) { var v = S[k]; return (v === undefined || v === null) ? d : v; }
  function inRect(x, y, r) { return !!r && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
  function clamp01(v) { v = +v || 0; return v < 0 ? 0 : (v > 1 ? 1 : v); }
  function pad2(n) { return (n < 10 ? '0' : '') + n; }
  function nowParts() {
    var d = new Date();
    return { h: d.getHours(), m: d.getMinutes(), wd: d.getDay(), day: d.getDate(), mon: d.getMonth() + 1 };
  }
  var WD = ['星期日', '星期一', '星期二', '星期三', '星期四', '星期五', '星期六'];

  /* 分区登记：宿主每帧会清空 ZONES，这里只做一次防御，避免单独调用时无限增长。 */
  function zone(kind, r) {
    if (Ink.zones().length > 4096) { Ink.zoneReset(); }
    Ink.zone(kind, r);
  }

  function familyOf(t) {
    if (CLOCK_TYPES.indexOf(t) >= 0) { return CLOCK_TYPES; }
    if (WEATHER_TYPES.indexOf(t) >= 0) { return WEATHER_TYPES; }
    if (COVER_TYPES.indexOf(t) >= 0) { return COVER_TYPES; }
    return null;
  }
  function normType(t, fallback) { return familyOf(t) ? t : fallback; }

  /* ---------- 槽位 ---------- */
  function slotRects(S) {
    if (sv(S, 'homeDual', true) === false) {
      return [{ x: MARGIN, y: TOP, w: W - 2 * MARGIN, h: CARD_H }];
    }
    var w = Math.floor((W - 2 * MARGIN - GAP) / 2);
    return [
      { x: MARGIN, y: TOP, w: w, h: CARD_H },
      { x: MARGIN + w + GAP, y: TOP, w: w, h: CARD_H }
    ];
  }

  /* 左槽显示 homeLeft、右槽显示 homeRight；homeSwap 只交换「内容」不交换槽位坐标，
   * 这样点击命中与视觉位置永远一致。 */
  function slotType(S, i) {
    var left = normType(sv(S, 'homeLeft', 'clock_wide'), 'clock_wide');
    var right = normType(sv(S, 'homeRight', 'weather_std'), 'weather_std');
    if (slotRects(S).length === 1) { return left; }
    var swapped = !!sv(S, 'homeSwap', false);
    if (i === 0) { return swapped ? right : left; }
    return swapped ? left : right;
  }
  function slotKey(S, i) {
    if (slotRects(S).length === 1) { return 'homeLeft'; }
    var swapped = !!sv(S, 'homeSwap', false);
    return ((i === 0) !== swapped) ? 'homeLeft' : 'homeRight';
  }

  /* 同族循环：始终在 familyOf 里取下一个，绝不跨族。 */
  function cycleStyle(slot, dir, S) {
    S = S || (global.__INK__ && global.__INK__.S);
    if (!S) { return null; }
    var key = slotKey(S, slot | 0);
    var fallback = key === 'homeRight' ? 'weather_std' : 'clock_wide';
    var cur = normType(sv(S, key, fallback), fallback);
    var fam = familyOf(cur) || COVER_TYPES;
    var i = fam.indexOf(cur);
    if (i < 0) { i = 0; }
    var n = fam.length;
    var step = dir < 0 ? -1 : 1;
    var next = fam[((i + step) % n + n) % n];
    S[key] = next;
    return next;
  }

  function swapSlots(S) {
    S = S || (global.__INK__ && global.__INK__.S);
    if (!S) { return false; }
    S.homeSwap = !sv(S, 'homeSwap', false);
    return S.homeSwap;
  }

  /* ---------- 通用图形 ---------- */
  function cardBase(ctx, r, S) {
    var t = Ink.th();
    /* 底色只有两档：浅灰（--card）/ 白（--paper）。层级靠底色，不描边。 */
    var fill = (sv(S, 'homeBg', 'gray') === 'white') ? t.paper : t.card;
    Ink.fillRR(ctx, r.x, r.y, r.w, r.h, R_MAIN, fill);
    zone('strong', r);
    return fill;
  }
  function hand(ctx, cx, cy, ang, len, w, v) {
    ctx.strokeStyle = Ink.rgb(v);
    ctx.lineWidth = w;
    ctx.lineCap = 'round';
    ctx.beginPath();
    ctx.moveTo(cx, cy);
    ctx.lineTo(cx + Math.cos(ang) * len, cy + Math.sin(ang) * len);
    ctx.stroke();
  }
  function dialTicks(ctx, cx, cy, R, v) {
    ctx.strokeStyle = Ink.rgb(v);
    ctx.lineWidth = 2;
    ctx.beginPath();
    for (var i = 0; i < 12; i++) {
      var a = -Math.PI / 2 + i * Math.PI / 6;
      var r0 = R - (i % 3 === 0 ? 18 : 10);
      ctx.moveTo(cx + Math.cos(a) * r0, cy + Math.sin(a) * r0);
      ctx.lineTo(cx + Math.cos(a) * (R - 4), cy + Math.sin(a) * (R - 4));
    }
    ctx.stroke();
  }
  function sunGlyph(ctx, cx, cy, R, v) {
    Ink.ring(ctx, cx, cy, R * 0.46, v, 3);
    ctx.strokeStyle = Ink.rgb(v);
    ctx.lineWidth = 3;
    ctx.lineCap = 'round';
    ctx.beginPath();
    for (var i = 0; i < 8; i++) {
      var a = i * Math.PI / 4;
      ctx.moveTo(cx + Math.cos(a) * R * 0.66, cy + Math.sin(a) * R * 0.66);
      ctx.lineTo(cx + Math.cos(a) * R * 0.94, cy + Math.sin(a) * R * 0.94);
    }
    ctx.stroke();
  }
  /* 云：三段实心圆 + 一条胶囊底座。同色不透明叠画，避免 alpha 产生面板上没有的灰度。 */
  function cloudGlyph(ctx, cx, cy, w, v) {
    Ink.fillCircle(ctx, cx - w * 0.26, cy + w * 0.04, w * 0.22, v);
    Ink.fillCircle(ctx, cx + w * 0.02, cy - w * 0.08, w * 0.30, v);
    Ink.fillCircle(ctx, cx + w * 0.30, cy + w * 0.06, w * 0.20, v);
    Ink.fillPill(ctx, cx - w * 0.44, cy + w * 0.04, w * 0.88, w * 0.40, v);
  }

  /* 5×7 点阵数字：墨水屏上点阵比细线字更「稳」（不依赖字体栅格化）。 */
  var DIGIT_DOTS = {
    '0': ['01110', '10001', '10011', '10101', '11001', '10001', '01110'],
    '1': ['00100', '01100', '00100', '00100', '00100', '00100', '01110'],
    '2': ['01110', '10001', '00001', '00010', '00100', '01000', '11111'],
    '3': ['11110', '00001', '00001', '01110', '00001', '00001', '11110'],
    '4': ['00010', '00110', '01010', '10010', '11111', '00010', '00010'],
    '5': ['11111', '10000', '11110', '00001', '00001', '10001', '01110'],
    '6': ['00110', '01000', '10000', '11110', '10001', '10001', '01110'],
    '7': ['11111', '00001', '00010', '00100', '01000', '01000', '01000'],
    '8': ['01110', '10001', '10001', '01110', '10001', '10001', '01110'],
    '9': ['01110', '10001', '10001', '01111', '00001', '00010', '01100'],
    ':': ['00000', '00100', '00100', '00000', '00100', '00100', '00000']
  };
  var CLOUD_DOTS = [
    '00011110000',
    '00111111000',
    '01111111100',
    '11111111110',
    '11111111111',
    '01111111110'
  ];
  function dotText(ctx, s, cx, cy, pitch, v) {
    var adv = pitch * 6;
    var total = s.length * adv - pitch;
    var x0 = cx - total / 2, y0 = cy - 3.5 * pitch;
    for (var i = 0; i < s.length; i++) {
      var mask = DIGIT_DOTS[s.charAt(i)];
      if (!mask) { continue; }
      for (var row = 0; row < 7; row++) {
        for (var col = 0; col < 5; col++) {
          if (mask[row].charAt(col) === '1') {
            Ink.fillCircle(ctx, x0 + i * adv + col * pitch + pitch / 2,
              y0 + row * pitch + pitch / 2, pitch * 0.34, v);
          }
        }
      }
    }
  }
  function dotCloud(ctx, cx, cy, pitch, v) {
    var rows = CLOUD_DOTS.length, cols = CLOUD_DOTS[0].length;
    var x0 = cx - cols * pitch / 2, y0 = cy - rows * pitch / 2;
    for (var r = 0; r < rows; r++) {
      for (var c = 0; c < cols; c++) {
        if (CLOUD_DOTS[r].charAt(c) === '1') {
          Ink.fillCircle(ctx, x0 + c * pitch + pitch / 2, y0 + r * pitch + pitch / 2,
            pitch * 0.36, v);
        }
      }
    }
  }

/* 天气族与封面按「设计高度 320 的整块」整体下移/上移到位——
   * 它们的内部是固定偏移的相对排版，用设计高度做参照最省事，也不会改变相互间距。 */
  var DESIGN_H = 320;
  function designTop(r) { return r.y + Math.round((r.h - DESIGN_H) / 2); }

  /* ---------- 8 种组件 ---------- */
  function paintClockWide(ctx, r, S) {
    cardBase(ctx, r, S);
    var t = Ink.th(), p = nowParts();
    var cx = r.x + r.w / 2;
    var big = heroSize(r.w);
    /* 三段（标签 / 时间 / 日期）先算出总高，整块落在卡片中线。
     * 上一版全是 r.y + 固定偏移，卡片一变高内容就全堆在上半部；那条 1 px 分隔线
     * 与「墨芯 · 无推送打扰」也一并去掉——首页不需要标语。 */
    var hLabel = 16, hTime = Math.round(big * 0.76), hDate = 26;
    var gapA = 18, gapB = 26;
    var DH = hLabel + gapA + hTime + gapB + hDate;
    var y0 = r.y + Math.round((r.h - DH) / 2);
    Ink.text(ctx, '本地时间', cx, y0 + hLabel, 16, t.ink3, { align: 'center' });
    Ink.text(ctx, pad2(p.h) + ':' + pad2(p.m), cx, y0 + hLabel + gapA + hTime,
      big, t.ink, { align: 'center', weight: 600 });
    Ink.text(ctx, p.mon + ' 月 ' + p.day + ' 日 ' + WD[p.wd],
      cx, y0 + DH - 4, TY.body, t.ink2, { align: 'center' });
  }

  function paintClockDial(ctx, r, S) {
    cardBase(ctx, r, S);
    var t = Ink.th(), p = nowParts();
    var cx = r.x + r.w / 2;
    var R = Math.min(r.w * 0.30, r.h * 0.28);
    var hLabel = 16, hTime = 26, gapA = 20, gapB = 28;
    var DH = hLabel + gapA + 2 * R + gapB + hTime;
    var y0 = r.y + Math.round((r.h - DH) / 2);
    var cy = y0 + hLabel + gapA + R;
    Ink.text(ctx, '本地时间', cx, y0 + hLabel, 16, t.ink3, { align: 'center' });
    Ink.ring(ctx, cx, cy, R, t.ink, 2);
    dialTicks(ctx, cx, cy, R, t.ink3);
    var ah = ((p.h % 12) + p.m / 60) * Math.PI / 6 - Math.PI / 2;
    var am = p.m * Math.PI / 30 - Math.PI / 2;
    hand(ctx, cx, cy, ah, R * 0.50, 4, t.ink);
    hand(ctx, cx, cy, am, R * 0.76, 2, t.ink);
    Ink.fillCircle(ctx, cx, cy, 5, t.ink);
    Ink.text(ctx, pad2(p.h) + ':' + pad2(p.m), cx, y0 + DH - 4, 22, t.ink2,
      { align: 'center', weight: 600 });
  }

  function paintClockDots(ctx, r, S) {
    cardBase(ctx, r, S);
    var t = Ink.th(), p = nowParts();
    var cx = r.x + r.w / 2;
    /* 5 个字符（HH:MM）× 6 列推进，留 1 列字距，共 29 列。pitch 只由宽度决定上限，
     * 不再吃 r.h —— 否则卡片一变高点阵会跟着变大，字号阶失控。 */
    var pitch = Math.max(6, Math.min(Math.floor((r.w - 96) / 29), 12));
    var hDots = 7 * pitch, hDate = 26, gapB = 40;
    var DH = hDots + gapB + hDate;
    var y0 = r.y + Math.round((r.h - DH) / 2);
    dotText(ctx, pad2(p.h) + ':' + pad2(p.m), cx, y0 + hDots / 2, pitch, t.ink);
    Ink.text(ctx, p.day + ' 日 · ' + WD[p.wd], cx, y0 + DH - 4, 18, t.ink3, { align: 'center' });
  }

  function paintClockLace(ctx, r, S) {
    cardBase(ctx, r, S);
    var t = Ink.th(), p = nowParts();
    var cx = r.x + r.w / 2;
    var R = Math.min(r.w * 0.26, r.h * 0.24);
    var teeth = 16;
    var hTime = 26, gapB = 30;
    var DH = 2 * (R + teeth) + gapB + hTime;
    var y0 = r.y + Math.round((r.h - DH) / 2);
    var cy = y0 + R + teeth;
    /* 花边：外圈 32 个小圆交替内外半径，形成蕾丝齿；内圈细环承载刻度。 */
    for (var i = 0; i < 32; i++) {
      var a = i * Math.PI / 16;
      var rr = R + (i % 2 === 0 ? teeth : 9);
      Ink.fillCircle(ctx, cx + Math.cos(a) * rr, cy + Math.sin(a) * rr, i % 2 === 0 ? 3 : 2,
        i % 2 === 0 ? t.ink2 : t.ink4);
    }
    Ink.ring(ctx, cx, cy, R, t.ink, 1);
    dialTicks(ctx, cx, cy, R, t.ink3);
    var ah = ((p.h % 12) + p.m / 60) * Math.PI / 6 - Math.PI / 2;
    var am = p.m * Math.PI / 30 - Math.PI / 2;
    hand(ctx, cx, cy, ah, R * 0.48, 4, t.ink);
    hand(ctx, cx, cy, am, R * 0.72, 2, t.ink);
    Ink.fillCircle(ctx, cx, cy, 4, t.ink);
    Ink.text(ctx, pad2(p.h) + ':' + pad2(p.m), cx, y0 + DH - 4, TY.body, t.ink2,
      { align: 'center', weight: 600 });
  }

  /* 天气三态共用：没有手机代理时不是「空白」，而是明确的「未连接」。 */
  function weatherOffline(ctx, r, S) {
    cardBase(ctx, r, S);
    var t = Ink.th();
    var cx = r.x + r.w / 2;
    var iconH = 64, hTitle = 28, hSub = 20, gapA = 44, gapB = 20;
    var DH = iconH + gapA + hTitle + gapB + hSub;
    var y0 = r.y + Math.round((r.h - DH) / 2);
    var icy = y0 + iconH / 2;
    Ink.icon(ctx, 'bluetooth', cx, icy, iconH, t.ink3, 3);
    ctx.strokeStyle = Ink.rgb(t.ink3);
    ctx.lineWidth = 3;
    ctx.lineCap = 'round';
    ctx.beginPath();
    ctx.moveTo(cx - 46, icy - 44);
    ctx.lineTo(cx + 46, icy + 44);
    ctx.stroke();
    Ink.text(ctx, '未连接', cx, y0 + iconH + gapA + hTitle - 6, TY.subhead, t.ink,
      { align: 'center', weight: 600 });
    Ink.text(ctx, '天气需手机蓝牙代理', cx, y0 + DH - 2, 16, t.ink3, { align: 'center' });
  }
  function weatherConnected(S) { return !!sv(S, 'bleConnected', false); }

function paintWeatherStd(ctx, r, S) {
    if (!weatherConnected(S)) { weatherOffline(ctx, r, S); return; }
    cardBase(ctx, r, S);
    var t = Ink.th();
    var wide = r.w >= 560;
    var y0 = designTop(r);
    if (!wide) {
      var cx = r.x + r.w / 2;
      Ink.text(ctx, '天气 · 多云', cx, y0 + 48, 16, t.ink3, { align: 'center' });
      sunGlyph(ctx, cx - 18, y0 + 104, 44, t.ink3);
      cloudGlyph(ctx, cx + 12, y0 + 118, 78, t.ink2);
      Ink.text(ctx, '18°', cx, y0 + 236, heroSize(r.w), t.ink, { align: 'center', weight: 600 });
      Ink.text(ctx, '多云 · 体感 16°', cx, y0 + 276, 18, t.ink2, { align: 'center' });
      Ink.text(ctx, '湿度 62% · 东南风 3 级', cx, y0 + 310, TY.micro, t.ink3, { align: 'center' });
    } else {
      sunGlyph(ctx, r.x + 132, y0 + 132, 96, t.ink3);
      cloudGlyph(ctx, r.x + 168, y0 + 168, 150, t.ink2);
      Ink.text(ctx, '多云', r.x + 300, y0 + 100, TY.body, t.ink3);
      Ink.text(ctx, '18°', r.x + 300, y0 + 196, heroSize(r.w), t.ink, { weight: 600 });
      Ink.text(ctx, '体感 16°', r.x + 300, y0 + 240, 18, t.ink2);
      var sx = r.x + r.w - 56;
      Ink.text(ctx, '湿度', sx, y0 + 108, TY.micro, t.ink3, { align: 'right' });
      Ink.text(ctx, '62%', sx, y0 + 136, TY.subhead, t.ink, { align: 'right', weight: 600 });
      Ink.text(ctx, '风', sx, y0 + 194, TY.micro, t.ink3, { align: 'right' });
      Ink.text(ctx, '东南 3 级', sx, y0 + 222, 22, t.ink, { align: 'right' });
      Ink.text(ctx, '空气 42', sx, y0 + 280, TY.micro, t.ink3, { align: 'right' });
      Ink.text(ctx, '优', sx, y0 + 308, 22, t.ink, { align: 'right' });
    }
  }

  function paintWeatherDots(ctx, r, S) {
    if (!weatherConnected(S)) { weatherOffline(ctx, r, S); return; }
    cardBase(ctx, r, S);
    var t = Ink.th();
    var cx = r.x + r.w / 2;
    var y0 = designTop(r);
    var pitch = Math.max(5, Math.min(Math.floor(r.w / 46), Math.floor(DESIGN_H / 30)));
    dotCloud(ctx, cx, y0 + 118, pitch, t.ink2);
    dotText(ctx, '18', cx - Math.round(pitch * 1.2), y0 + 226, pitch * 2.1, t.ink);
    Ink.ring(ctx, cx + Math.round(pitch * 8.4), y0 + 196, pitch * 1.1, t.ink, 2);
    Ink.text(ctx, '多云 · 湿度 62%', cx, y0 + 296, 17, t.ink3, { align: 'center' });
  }

  function paintWeatherWide(ctx, r, S) {
    if (!weatherConnected(S)) { weatherOffline(ctx, r, S); return; }
    cardBase(ctx, r, S);
    var t = Ink.th();
    var cx = r.x + r.w / 2;
    var y0 = designTop(r);
    if (r.w < 560) {
      Ink.text(ctx, '18°', cx, y0 + 176, heroSize(r.w), t.ink, { align: 'center', weight: 600 });
      cloudGlyph(ctx, cx, y0 + 84, 96, t.ink2);
      Ink.text(ctx, '多云 · 湿度 62% · 东南风 3 级', cx, y0 + 250, 16, t.ink2, { align: 'center' });
      Ink.text(ctx, '墨芯天气 · 手机代理同步', cx, y0 + 300, TY.micro, t.ink4, { align: 'center' });
      return;
    }
    cloudGlyph(ctx, r.x + 140, y0 + 150, 170, t.ink2);
    Ink.text(ctx, '18°', r.x + 268, y0 + 210, heroSize(r.w), t.ink, { weight: 600 });
    Ink.text(ctx, '多云，午后转晴', r.x + 272, y0 + 258, TY.body, t.ink2);
    var cols = [
      { k: '湿度', v: '62%' }, { k: '风向', v: '东南' }, { k: '风力', v: '3 级' }
    ];
    var bx = r.x + r.w - 300, bw = 84;
    for (var i = 0; i < cols.length; i++) {
      var x = bx + i * bw;
      Ink.text(ctx, cols[i].k, x, y0 + 140, TY.micro, t.ink3);
      Ink.text(ctx, cols[i].v, x, y0 + 176, 24, t.ink, { weight: 600 });
    }
    Ink.hline(ctx, bx, y0 + 208, bw * 3 - 24, t.ink4, 1);
    Ink.text(ctx, '日出 07:02', bx, y0 + 248, 16, t.ink2);
    Ink.text(ctx, '日落 16:58', bx, y0 + 280, 16, t.ink2);
  }

  function paintCover(ctx, r, S) {
    cardBase(ctx, r, S);
    var t = Ink.th();
    var book = S.book || (SC && SC.BOOKS ? SC.BOOKS[0] : { t: '潮汐与账本', a: '老周', prog: 0.62 });
    var idx = (S.books && S.books.indexOf(book)) || 0;
    var pct = Math.round(clamp01(book.prog) * 100);
var wide = r.w >= 560;
    var ch = Math.round(r.h * (wide ? 0.64 : 0.52));
    var cw = Math.round(ch * 0.70);
    var cx0, cy0;
    if (wide) {
      cx0 = r.x + 56;
      cy0 = r.y + Math.round((r.h - ch) / 2);
    } else {
      /* 竖排（封面在上、书名进度在下）整块居中，不再固定贴 r.y + 40：
       * 卡片变高时那 40 px 会让整组内容浮在上半部。 */
      var blockH = ch + 142;
      cx0 = r.x + Math.round((r.w - cw) / 2);
      cy0 = r.y + Math.round((r.h - blockH) / 2);
    }
    if (SC && SC.drawCover) {
      SC.drawCover(ctx, cx0, cy0, cw, ch, book, idx,
        { night: !!S.night, shadow: true, shadowBase: G[13], shadowV: G[9], spread: 8, steps: 3 });
    } else {
      Ink.fillRect(ctx, cx0, cy0, cw, ch, t.paper);
    }
    zone('strong', { x: cx0, y: cy0, w: cw, h: ch });
if (wide) {
      var tx = cx0 + cw + 40;
      var tw = r.x + r.w - tx - 40;
      /* 右栏文字以封面顶端为基准，随封面上下一同移动，两栏的顶边才对得齐。 */
      Ink.text(ctx, '最近阅读', tx, cy0 + 8, 16, t.ink3);
      Ink.text(ctx, Ink.fitText(ctx, book.t, tw, TY.subhead, 'sans', 600), tx, cy0 + 58, TY.subhead, t.ink,
        { weight: 600 });
      Ink.text(ctx, book.a, tx, cy0 + 96, 18, t.ink2);
      Ink.drawProgress(ctx, tx, cy0 + 150, Math.min(280, tw), pct);
      Ink.text(ctx, '已读 ' + pct + '%', tx, cy0 + 194, 16, t.ink2);
    } else {
      var cx1 = r.x + r.w / 2;
      Ink.text(ctx, Ink.fitText(ctx, book.t, r.w - 64, TY.body, 'sans', 600), cx1, cy0 + ch + 40,
        20, t.ink, { align: 'center', weight: 600 });
      Ink.text(ctx, book.a, cx1, cy0 + ch + 68, 16, t.ink2, { align: 'center' });
      var bw = r.w - 96;
      Ink.drawProgress(ctx, r.x + 48, cy0 + ch + 92, bw, pct);
      Ink.text(ctx, pct + '%', cx1, cy0 + ch + 128, TY.micro, t.ink2, { align: 'center' });
    }
  }

  var PAINT = {
    clock_wide: paintClockWide, clock_dial: paintClockDial,
    clock_dots: paintClockDots, clock_lace: paintClockLace,
    weather_std: paintWeatherStd, weather_dots: paintWeatherDots,
    weather_wide: paintWeatherWide,
    cover: paintCover
  };
  function paintWidget(ctx, type, r, S) {
    var fn = PAINT[type] || PAINT.clock_wide;
    fn(ctx, r, S);
  }

/* ---------- 首页非组件内容 ----------
   * 首页画布上**不再有任何配置控件**：底色 / 单双 / 交换都是设置项，
   * 放在调试面板与长按浏览态里；画布上只留「看的东西」。 */

/* 继续阅读：深色圆形播放钮 + 右侧浅色长条，整块可点（不是只有字可点）。
   * 长条与行同高（不再上下各缩 6 px）—— 缩进会让这一行的「视觉边界」比卡片窄 6 px，
   * 于是上下留白看起来比别处大，整页节奏在这里断掉。 */
  function paintContinue(ctx, S) {
    var t = Ink.th();
    var book = S.book || (SC && SC.BOOKS ? SC.BOOKS[0] : { t: '潮汐与账本', prog: 0.62 });
    var r = { x: MARGIN, y: CONT_Y, w: W - 2 * MARGIN, h: CONT_H };
    var pill = { x: r.x + 44, y: r.y, w: r.w - 44, h: r.h };
    Ink.fillPill(ctx, pill.x, pill.y, pill.w, pill.h, t.paper);
    zone('soft', pill);
    var cy = r.y + r.h / 2, ccx = r.x + 44;
    Ink.fillCircle(ctx, ccx, cy, 40, t.ink);
    ctx.fillStyle = Ink.rgb(t.on);
    ctx.beginPath();
    ctx.moveTo(ccx - 9, cy - 15);
    ctx.lineTo(ccx + 17, cy);
    ctx.lineTo(ccx - 9, cy + 15);
    ctx.closePath();
    ctx.fill();
    var tx = ccx + 44;
    Ink.text(ctx, '继续阅读', tx, cy - 5, TY.micro, t.ink3);
    Ink.text(ctx, Ink.fitText(ctx, book.t, r.w - (tx - r.x) - 96, TY.body, 'sans', 600),
      tx, cy + 24, TY.body, t.ink, { weight: 600 });
    Ink.text(ctx, Math.round(clamp01(book.prog) * 100) + '%', r.x + r.w - 32, cy + 7, TY.body,
      t.ink2, { align: 'right' });
    return r;
  }

/* 阅读记录：7 根柱**通栏等分**，不再在右侧挂一个今日目标环。
   * 柱子占固定 470 px + 右边一个 128 px 的环，是这一页「左密右疏」的来源：
   * 左边七段，右边一个大空环，重心被拽到左下。现在整行只用一种元素一种节奏。
   * 柱宽与缝用整数解：694 = 7×82 + 6×20，最后一根正好落在 726 的内容右边界上。 */
  function paintLog(ctx, S) {
    var t = Ink.th();
    var log = sv(S, 'readLog', [0.4, 0.7, 0.2, 0.9, 0.5, 0.6, 0.3]);
    if (!log || !log.length) { log = [0.4, 0.7, 0.2, 0.9, 0.5, 0.6, 0.3]; }
    Ink.text(ctx, '阅读记录', MARGIN, LOG_Y + 34, TY.body, t.ink, { weight: 600 });
    var total = 0;
    for (var i = 0; i < log.length; i++) { total += clamp01(log[i]); }
    Ink.text(ctx, '近 7 日 ' + total.toFixed(1) + ' 小时', W - MARGIN, LOG_Y + 36, TY.meta, t.ink3,
      { align: 'right' });
    zone('soft', { x: 0, y: LOG_Y, w: W, h: LOG_H });

    var baseY = LOG_Y + LOG_H - 52;
    var maxH = baseY - (LOG_Y + 76);
    var gap = 20, bw = Math.floor((W - 2 * MARGIN - gap * 6) / 7);   // 82
    Ink.hline(ctx, MARGIN, baseY, W - 2 * MARGIN, t.ink4, 1);
    var days = '一二三四五六日';
    for (var d = 0; d < 7; d++) {
      var v = d < log.length ? clamp01(log[d]) : 0;
      var hgt = Math.round(maxH * v);
      var col = t.ink;
      if (hgt < 8) { hgt = 8; col = t.ink4; }
      var bx = MARGIN + d * (bw + gap);
      Ink.fillRR(ctx, bx, baseY - hgt, bw, hgt, 8, col);
      Ink.text(ctx, days.charAt(d), bx + bw / 2, baseY + 30, TY.micro, t.ink3, { align: 'center' });
    }
  }

  /* 样式浏览面板：确认键与箭头都放在下半屏，避免盖住正在预览的组件内容。 */
  function drawBrowse(ctx, S, cards) {
    var t = Ink.th();
    var slot = browseSlot % cards.length;
    var card = cards[slot];
    var fam = familyOf(card.type) || COVER_TYPES;
    var idx = fam.indexOf(card.type);
    if (idx < 0) { idx = 0; }
    var r = { x: MARGIN, y: BROWSE_Y, w: W - 2 * MARGIN, h: BROWSE_H };
    Ink.fillRR(ctx, r.x, r.y, r.w, r.h, R_MAIN, t.paper);
    Ink.strokeRR(ctx, r.x, r.y, r.w, r.h, R_MAIN, t.ink, 2);
    zone('soft', r);
var cx = W / 2;
    Ink.text(ctx, '样式浏览 · ' + (cards.length > 1 ? (slot === 0 ? '左槽' : '右槽') : '单组件'),
      cx, r.y + 40, 18, t.ink3, { align: 'center' });
    /* 「交换」只在浏览态出现一次（双组件时）：它是编辑动作，不该常驻首页。 */
    var swap = null;
    if (cards.length > 1) {
      swap = { x: r.x + r.w - 24 - 96, y: r.y + 16, w: 96, h: 44 };
      Ink.fillPill(ctx, swap.x, swap.y, swap.w, swap.h, t.card);
      Ink.text(ctx, '交换', swap.x + swap.w / 2, swap.y + 29, 18, t.ink, { align: 'center' });
      zone('soft', swap);
    }
    Ink.text(ctx, WIDGET_NAMES[card.type] || card.type, cx, r.y + 96, 34, t.ink,
      { align: 'center', weight: 600 });
    var dotW = fam.length * 18;
    for (var i = 0; i < fam.length; i++) {
      Ink.fillCircle(ctx, cx - dotW / 2 + 9 + i * 18, r.y + 128, i === idx ? 6 : 4,
        i === idx ? t.ink : t.ink4);
    }
    var cy = r.y + 212;
    var prev = { x: r.x + 44, y: cy - 44, w: 88, h: 88 };
    var next = { x: r.x + r.w - 44 - 88, y: cy - 44, w: 88, h: 88 };
    Ink.fillCircle(ctx, prev.x + 44, cy, 40, t.card);
    Ink.fillCircle(ctx, next.x + 44, cy, 40, t.card);
    Ink.icon(ctx, 'chevL', prev.x + 44, cy, 36, t.ink, 2);
    Ink.icon(ctx, 'chevR', next.x + 44, cy, 36, t.ink, 2);
    var confirm = { x: cx - 120, y: r.y + r.h - 120, w: 240, h: 64 };
    Ink.fillRR(ctx, confirm.x, confirm.y, confirm.w, confirm.h, R_MD, t.ink);
    Ink.text(ctx, '确认应用', cx, confirm.y + 42, 24, t.on, { align: 'center', weight: 600 });
Ink.text(ctx, '左右浏览同族样式 · 点组件也能换', cx, r.y + r.h - 36, 16, t.ink3, { align: 'center' });
    return { prev: prev, next: next, confirm: confirm, swap: swap, slot: slot };
  }

  /* ---------- 场景 ---------- */
  function draw(ctx, S) {
    var p = nowParts();
    if (SC && SC.statusBar) { SC.statusBar(ctx, S, pad2(p.h) + ':' + pad2(p.m)); }

var R = { cards: [], cont: null, browse: null };

    var rects = slotRects(S);
    var browsing = !!sv(S, 'homeBrowse', false);
    for (var i = 0; i < rects.length; i++) {
      var type = slotType(S, i);
      paintWidget(ctx, type, rects[i], S);
      if (browsing && i === (browseSlot % rects.length)) {
        /* 2 px 描边：ADR-11 只允许「焦点/接管态」加粗，浏览态正是接管态。 */
        Ink.strokeRR(ctx, rects[i].x, rects[i].y, rects[i].w, rects[i].h, R_MAIN, Ink.th().ink, 2);
      }
      R.cards.push({
        slot: i, key: slotKey(S, i), type: type,
        x: rects[i].x, y: rects[i].y, w: rects[i].w, h: rects[i].h
      });
    }

    if (browsing) {
      R.browse = drawBrowse(ctx, S, R.cards);
    } else {
      R.cont = paintContinue(ctx, S);
      paintLog(ctx, S);
    }
    if (SC && SC.bottomBar) { SC.bottomBar(ctx, S); }
    S.homeRects = R;
  }

  function tap(x, y, S) {
    var R = S.homeRects || {};
    var navs = S.navRects;
    if (navs) {
      for (var n = 0; n < navs.length; n++) {
        if (inRect(x, y, navs[n])) { S.go(navs[n].k); return true; }
      }
    }
    /* 顶边下滑呼出快捷面板（ADR-22）。骨架阶段用「点状态栏」代替手势。 */
    if (y < STATUS_H) { S.go('quick'); return true; }

    if (sv(S, 'homeBrowse', false)) {
      var B = R.browse;
      if (B) {
if (inRect(x, y, B.prev)) { cycleStyle(browseSlot, -1, S); return true; }
        if (inRect(x, y, B.next)) { cycleStyle(browseSlot, 1, S); return true; }
        if (B.swap && inRect(x, y, B.swap)) { swapSlots(S); return true; }
        if (inRect(x, y, B.confirm)) { S.homeBrowse = false; return true; }
      }
      var cs = R.cards || [];
      for (var c = 0; c < cs.length; c++) {
        if (inRect(x, y, cs[c])) {
          if (c === (browseSlot % cs.length)) { cycleStyle(c, 1, S); } else { browseSlot = c; }
          return true;
        }
      }
      return false;
    }

var cards = R.cards || [];
    for (var j = 0; j < cards.length; j++) {
      /* 骨架阶段：长按不可得，单击进入浏览态；真实固件用长按 + 左右滑动。 */
      if (inRect(x, y, cards[j])) { browseSlot = j; S.homeBrowse = true; return true; }
    }
    if (inRect(x, y, R.cont)) { S.go('reader'); return true; }
    return false;
  }

  global.InkHome = {
    home: { title: '首页', fullOnEnter: true, draw: draw, tap: tap },
    WIDGET_TYPES: WIDGET_TYPES, CLOCK_TYPES: CLOCK_TYPES, WEATHER_TYPES: WEATHER_TYPES,
    WIDGET_NAMES: WIDGET_NAMES, slotRects: slotRects, slotType: slotType, slotKey: slotKey,
    cycleStyle: cycleStyle, swapSlots: swapSlots
  };
})(window);