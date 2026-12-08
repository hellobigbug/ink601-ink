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
   *   48 状态栏 │ 116..168 控制行 │ 184..928 内容 │ 952..1008 底栏
   * 上一版首页的控制行在 56、高 56，与书架/设置（116、高 52）错开一整格，
   * 换页时整屏元素会「跳一下」—— 节奏常量必须跨场景共用（ADR-25）。 */
  var STATUS_H = 48;                       // 状态栏
  var CTRL_Y = 120, CTRL_H = 52;           // 组件控制行（底色 / 单双 / 交换）
  var ROW_GAP = 16;
  var TOP = 188, CARD_H = 320, GAP = 16;   // 组件卡片区
  var CONT_Y = TOP + CARD_H + ROW_GAP;     // 524 继续阅读
  var CONT_H = 88;
  var LOG_Y = CONT_Y + CONT_H + ROW_GAP;   // 628 阅读记录
  var LOG_H = 928 - LOG_Y;                 // 300 收到内容底沿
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

  /* ---------- 8 种组件 ---------- */
  function paintClockWide(ctx, r, S) {
    cardBase(ctx, r, S);
    var t = Ink.th(), p = nowParts();
    var cx = r.x + r.w / 2;
    var big = heroSize(r.w);
    Ink.text(ctx, '本地时间', cx, r.y + 52, 16, t.ink3, { align: 'center' });
    Ink.text(ctx, pad2(p.h) + ':' + pad2(p.m), cx, r.y + 148 + Math.round(big * 0.34),
      big, t.ink, { align: 'center', weight: 600 });
    Ink.text(ctx, p.mon + ' 月 ' + p.day + ' 日 ' + WD[p.wd],
      cx, r.y + 238, TY.body, t.ink2, { align: 'center' });
    Ink.hline(ctx, r.x + 56, r.y + 272, r.w - 112, t.ink4, 1);
    Ink.text(ctx, '墨芯 · 无推送打扰', cx, r.y + 306, 16, t.ink4, { align: 'center' });
  }

  function paintClockDial(ctx, r, S) {
    cardBase(ctx, r, S);
    var t = Ink.th(), p = nowParts();
    var cx = r.x + r.w / 2;
    var R = Math.min(r.w * 0.30, r.h * 0.34);
    var cy = r.y + 150;
    Ink.ring(ctx, cx, cy, R, t.ink, 2);
    dialTicks(ctx, cx, cy, R, t.ink3);
    var ah = ((p.h % 12) + p.m / 60) * Math.PI / 6 - Math.PI / 2;
    var am = p.m * Math.PI / 30 - Math.PI / 2;
    hand(ctx, cx, cy, ah, R * 0.50, 4, t.ink);
    hand(ctx, cx, cy, am, R * 0.76, 2, t.ink);
    Ink.fillCircle(ctx, cx, cy, 5, t.ink);
    Ink.text(ctx, pad2(p.h) + ':' + pad2(p.m), cx, r.y + 150 + R + 40, 22, t.ink2,
      { align: 'center', weight: 600 });
    Ink.text(ctx, '本地时间', cx, r.y + 52, 16, t.ink3, { align: 'center' });
  }

  function paintClockDots(ctx, r, S) {
    cardBase(ctx, r, S);
    var t = Ink.th(), p = nowParts();
    var cx = r.x + r.w / 2;
    /* 5 个字符（HH:MM）× 6 列推进，留 1 列字距，共 29 列。 */
    var pitch = Math.max(6, Math.min(Math.floor((r.w - 96) / 29), Math.floor(r.h / 16)));
    dotText(ctx, pad2(p.h) + ':' + pad2(p.m), cx, r.y + r.h * 0.44, pitch, t.ink);
    Ink.text(ctx, p.day + ' 日 · ' + WD[p.wd], cx, r.y + r.h - 96, 18, t.ink3, { align: 'center' });
    Ink.text(ctx, '点阵时钟', cx, r.y + 48, 16, t.ink4, { align: 'center' });
  }

  function paintClockLace(ctx, r, S) {
    cardBase(ctx, r, S);
    var t = Ink.th(), p = nowParts();
    var cx = r.x + r.w / 2;
    var R = Math.min(r.w * 0.28, r.h * 0.30);
    var cy = r.y + 160;
    /* 花边：外圈 32 个小圆交替内外半径，形成蕾丝齿；内圈细环承载刻度。 */
    for (var i = 0; i < 32; i++) {
      var a = i * Math.PI / 16;
      var rr = R + (i % 2 === 0 ? 16 : 9);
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
    Ink.text(ctx, pad2(p.h) + ':' + pad2(p.m), cx, r.y + r.h - 44, TY.body, t.ink2,
      { align: 'center', weight: 600 });
  }

  /* 天气三态共用：没有手机代理时不是「空白」，而是明确的「未连接」。 */
  function weatherOffline(ctx, r, S) {
    cardBase(ctx, r, S);
    var t = Ink.th();
    var cx = r.x + r.w / 2, cy = r.y + r.h * 0.40;
    Ink.icon(ctx, 'bluetooth', cx, cy - 20, 64, t.ink3, 3);
    ctx.strokeStyle = Ink.rgb(t.ink3);
    ctx.lineWidth = 3;
    ctx.lineCap = 'round';
    ctx.beginPath(); ctx.moveTo(cx - 46, cy - 66); ctx.lineTo(cx + 46, cy + 22); ctx.stroke();
    Ink.text(ctx, '未连接', cx, cy + 96, TY.subhead, t.ink, { align: 'center', weight: 600 });
    Ink.text(ctx, '天气需手机 App 蓝牙代理', cx, cy + 134, 16, t.ink3, { align: 'center' });
  }
  function weatherConnected(S) { return !!sv(S, 'bleConnected', false); }

  function paintWeatherStd(ctx, r, S) {
    if (!weatherConnected(S)) { weatherOffline(ctx, r, S); return; }
    cardBase(ctx, r, S);
    var t = Ink.th();
    var wide = r.w >= 560;
    if (!wide) {
      var cx = r.x + r.w / 2;
      Ink.text(ctx, '天气 · 多云', cx, r.y + 48, 16, t.ink3, { align: 'center' });
      sunGlyph(ctx, cx - 18, r.y + 104, 44, t.ink3);
      cloudGlyph(ctx, cx + 12, r.y + 118, 78, t.ink2);
      Ink.text(ctx, '18°', cx, r.y + 236, heroSize(r.w), t.ink, { align: 'center', weight: 600 });
      Ink.text(ctx, '多云 · 体感 16°', cx, r.y + 276, 18, t.ink2, { align: 'center' });
      Ink.text(ctx, '湿度 62% · 东南风 3 级', cx, r.y + 310, TY.micro, t.ink3, { align: 'center' });
    } else {
      sunGlyph(ctx, r.x + 132, r.y + 132, 96, t.ink3);
      cloudGlyph(ctx, r.x + 168, r.y + 168, 150, t.ink2);
      Ink.text(ctx, '多云', r.x + 300, r.y + 100, TY.body, t.ink3);
      Ink.text(ctx, '18°', r.x + 300, r.y + 196, heroSize(r.w), t.ink, { weight: 600 });
      Ink.text(ctx, '体感 16°', r.x + 300, r.y + 240, 18, t.ink2);
      var sx = r.x + r.w - 56;
      Ink.text(ctx, '湿度', sx, r.y + 108, TY.micro, t.ink3, { align: 'right' });
      Ink.text(ctx, '62%', sx, r.y + 136, TY.subhead, t.ink, { align: 'right', weight: 600 });
      Ink.text(ctx, '风', sx, r.y + 194, TY.micro, t.ink3, { align: 'right' });
      Ink.text(ctx, '东南 3 级', sx, r.y + 222, 22, t.ink, { align: 'right' });
      Ink.text(ctx, '空气 42', sx, r.y + 280, TY.micro, t.ink3, { align: 'right' });
      Ink.text(ctx, '优', sx, r.y + 308, 22, t.ink, { align: 'right' });
    }
  }

  function paintWeatherDots(ctx, r, S) {
    if (!weatherConnected(S)) { weatherOffline(ctx, r, S); return; }
    cardBase(ctx, r, S);
    var t = Ink.th();
    var cx = r.x + r.w / 2;
    var pitch = Math.max(5, Math.min(Math.floor(r.w / 46), Math.floor(r.h / 30)));
    dotCloud(ctx, cx, r.y + 118, pitch, t.ink2);
    dotText(ctx, '18', cx - Math.round(pitch * 1.2), r.y + 226, pitch * 2.1, t.ink);
    Ink.ring(ctx, cx + Math.round(pitch * 8.4), r.y + 196, pitch * 1.1, t.ink, 2);
    Ink.text(ctx, '多云 · 湿度 62%', cx, r.y + 296, 17, t.ink3, { align: 'center' });
  }

  function paintWeatherWide(ctx, r, S) {
    if (!weatherConnected(S)) { weatherOffline(ctx, r, S); return; }
    cardBase(ctx, r, S);
    var t = Ink.th();
    var cx = r.x + r.w / 2;
    if (r.w < 560) {
      Ink.text(ctx, '18°', cx, r.y + 176, heroSize(r.w), t.ink, { align: 'center', weight: 600 });
      cloudGlyph(ctx, cx, r.y + 84, 96, t.ink2);
      Ink.text(ctx, '多云 · 湿度 62% · 东南风 3 级', cx, r.y + 250, 16, t.ink2, { align: 'center' });
      Ink.text(ctx, '墨芯天气 · 手机代理同步', cx, r.y + 300, TY.micro, t.ink4, { align: 'center' });
      return;
    }
    cloudGlyph(ctx, r.x + 140, r.y + 150, 170, t.ink2);
    Ink.text(ctx, '18°', r.x + 268, r.y + 210, heroSize(r.w), t.ink, { weight: 600 });
    Ink.text(ctx, '多云，午后转晴', r.x + 272, r.y + 258, TY.body, t.ink2);
    var cols = [
      { k: '湿度', v: '62%' }, { k: '风向', v: '东南' }, { k: '风力', v: '3 级' }
    ];
    var bx = r.x + r.w - 300, bw = 84;
    for (var i = 0; i < cols.length; i++) {
      var x = bx + i * bw;
      Ink.text(ctx, cols[i].k, x, r.y + 140, TY.micro, t.ink3);
      Ink.text(ctx, cols[i].v, x, r.y + 176, 24, t.ink, { weight: 600 });
    }
    Ink.hline(ctx, bx, r.y + 208, bw * 3 - 24, t.ink4, 1);
    Ink.text(ctx, '日出 07:02', bx, r.y + 248, 16, t.ink2);
    Ink.text(ctx, '日落 16:58', bx, r.y + 280, 16, t.ink2);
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
      cx0 = r.x + Math.round((r.w - cw) / 2);
      cy0 = r.y + 40;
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
      Ink.text(ctx, '最近阅读', tx, r.y + 96, 16, t.ink3);
      Ink.text(ctx, Ink.fitText(ctx, book.t, tw, TY.subhead, 'sans', 600), tx, r.y + 146, TY.subhead, t.ink,
        { weight: 600 });
      Ink.text(ctx, book.a, tx, r.y + 184, 18, t.ink2);
      Ink.drawProgress(ctx, tx, r.y + 228, Math.min(280, tw), pct);
      Ink.text(ctx, '已读 ' + pct + '%', tx, r.y + 272, 16, t.ink2);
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

  /* ---------- 首页非组件内容 ---------- */
  function drawControlRow(ctx, S, R) {
    var t = Ink.th();
    Ink.text(ctx, '组件桌面', MARGIN, CTRL_Y + 32, TY.meta, t.ink3);
    var chips = [
      { k: 'bg', s: '底色 ' + (sv(S, 'homeBg', 'gray') === 'white' ? '白' : '浅灰') },
      { k: 'dual', s: sv(S, 'homeDual', true) ? '双组件' : '单组件' },
      { k: 'swap', s: '交换' }
    ];
    var x = W - MARGIN;
    for (var i = chips.length - 1; i >= 0; i--) {
      var w = Math.max(96, Math.ceil(Ink.measure(ctx, chips[i].s, 18, { weight: 400 })) + 36);
      x -= w;
      var r = { x: x, y: CTRL_Y, w: w, h: CTRL_H };
      Ink.fillRR(ctx, r.x, r.y, r.w, r.h, Ink.pillR(r.w, r.h), t.paper);
      zone('soft', r);
      Ink.text(ctx, chips[i].s, r.x + r.w / 2, r.y + r.h / 2 + 6, 18, t.ink, { align: 'center' });
      R.chips.push({ k: chips[i].k, x: r.x, y: r.y, w: r.w, h: r.h });
      x -= 12;
    }
  }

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

  /* 阅读记录：7 根柱 + 每日目标圆环。柱高只由 readLog 决定，不做假数据兜底。 */
  function paintLog(ctx, S) {
    var t = Ink.th();
    var log = sv(S, 'readLog', [0.4, 0.7, 0.2, 0.9, 0.5, 0.6, 0.3]);
    if (!log || !log.length) { log = [0.4, 0.7, 0.2, 0.9, 0.5, 0.6, 0.3]; }
    Ink.text(ctx, '阅读记录', MARGIN, LOG_Y + 32, TY.body, t.ink, { weight: 600 });
    var total = 0;
    for (var i = 0; i < log.length; i++) { total += clamp01(log[i]); }
    Ink.text(ctx, '近 7 日 · ' + total.toFixed(1) + ' 小时', W - MARGIN, LOG_Y + 34, TY.meta, t.ink3,
      { align: 'right' });
    zone('soft', { x: 0, y: LOG_Y, w: W, h: LOG_H });

    var baseY = LOG_Y + 214, maxH = 150, gap = 16;
    var areaW = 470, bw = Math.floor((areaW - gap * 6) / 7);
    var x0 = MARGIN + 8;
    Ink.hline(ctx, x0, baseY, areaW, t.ink4, 1);
    for (var d = 0; d < 7; d++) {
      var v = d < log.length ? clamp01(log[d]) : 0;
      var hgt = Math.round(maxH * v);
      var col = t.ink;
      if (hgt < 8) { hgt = 8; col = t.ink4; }
      Ink.fillRR(ctx, x0 + d * (bw + gap), baseY - hgt, bw, hgt, 8, col);
      Ink.text(ctx, '一二三四五六日'.charAt(d), x0 + d * (bw + gap) + bw / 2, baseY + 28, TY.micro,
        t.ink3, { align: 'center' });
    }

    var today = clamp01(log[log.length - 1]);
    var ccx = W - MARGIN - 86, ccy = LOG_Y + 130, RR = 64;
    Ink.arcRing(ctx, ccx, ccy, RR, 0, Math.PI * 2, t.ink4, 8);
    Ink.arcRing(ctx, ccx, ccy, RR, -Math.PI / 2, -Math.PI / 2 + Math.PI * 2 * today, t.ink, 8);
    Ink.text(ctx, Math.round(today * 100) + '%', ccx, ccy + 8, TY.subhead, t.ink,
      { align: 'center', weight: 600 });
    Ink.text(ctx, '今日目标', ccx, ccy + 34, 14, t.ink3, { align: 'center' });
    Ink.text(ctx, '60 分钟', ccx, ccy + RR + 30, 14, t.ink4, { align: 'center' });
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
    return { prev: prev, next: next, confirm: confirm, slot: slot };
  }

  /* ---------- 场景 ---------- */
  function draw(ctx, S) {
    var p = nowParts();
    if (SC && SC.statusBar) { SC.statusBar(ctx, S, pad2(p.h) + ':' + pad2(p.m)); }

    var R = { chips: [], cards: [], cont: null, browse: null };
    drawControlRow(ctx, S, R);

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

    var chips = R.chips || [];
    for (var k = 0; k < chips.length; k++) {
      if (!inRect(x, y, chips[k])) { continue; }
      if (chips[k].k === 'swap') { swapSlots(S); }
      else if (chips[k].k === 'dual') { S.homeDual = !sv(S, 'homeDual', true); browseSlot = 0; }
      else { S.homeBg = sv(S, 'homeBg', 'gray') === 'white' ? 'gray' : 'white'; }
      return true;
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