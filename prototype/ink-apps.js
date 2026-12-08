/* ink-apps.js —— 场景（二）：日历 / 计算器 / 统计 / 看图 / 文件导入 / OTA / 异常态 */
(function (global) {
  'use strict';
  var Ink = global.Ink, S0 = global.InkScenes;
  var W = Ink.W, H = Ink.H, TK = Ink.TOKEN;
  var TY = Ink.TYPE, R_MD = Ink.R_MD;

  /* ---------- 日历 ---------- */
  function isLeap(y) { return (y % 4 === 0 && y % 100 !== 0) || (y % 400 === 0); }
  function daysIn(y, m) {
    return [31, isLeap(y) ? 29 : 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31][m - 1];
  }
  /* Sakamoto：返回 0=周日 … 6=周六 */
  function weekday(y, m, d) {
    var t = [0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4];
    var yy = m < 3 ? y - 1 : y;
    return (yy + Math.floor(yy / 4) - Math.floor(yy / 100) + Math.floor(yy / 400) +
            t[m - 1] + d) % 7;
  }
  var Cal = {
    title: '日历', fullOnEnter: false,
    draw: function (ctx, S) {
      var y = S.calY, m = S.calM;
      S0.statusBar(ctx, S, y + ' 年 ' + m + ' 月', '今日 8 日');
      var names = ['日', '一', '二', '三', '四', '五', '六'];
      var cw = (W - 64) / 7;
      for (var i = 0; i < 7; i++) {
        Ink.text(ctx, names[i], 32 + cw * i + cw / 2, 108, 18, i === 0 || i === 6 ? TK.ink3 : TK.ink2,
          { align: 'center' });
      }
      Ink.hline(ctx, 32, 124, W - 64, TK.ink, 1);
      var first = weekday(y, m, 1);
      var total = daysIn(y, m);
      for (var d = 1; d <= total; d++) {
        var idx = first + d - 1;
        var col = idx % 7, row = Math.floor(idx / 7);
        var cx = 32 + col * cw, cy = 176 + row * 88;
        var today = (d === 8 && m === 12);
        if (today) { Ink.fillRect(ctx, cx + 8, cy - 36, cw - 16, 64, S.night ? TK.paper : TK.ink); }
        Ink.text(ctx, String(d), cx + cw / 2, cy, TY.subhead,
          today ? (S.night ? TK.ink : TK.paper) : (S.night ? TK.paper : TK.ink),
          { align: 'center', weight: today ? 600 : 400 });
        Ink.hline(ctx, cx + 8, cy + 20, cw - 16, TK.ink4, 1);
      }
      S0.bottomBar(ctx, S, '点击上方切换月份 · 左上角返回');
    },
    tap: function (x, y, S) {
      if (y < 44) { S.go('library'); return true; }
      if (y < 130) {
        S.calM = S.calM === 12 ? 1 : S.calM + 1;
        if (S.calM === 1) { S.calY++; }
        return true;
      }
      return false;
    },
    dirty: function () { return null; }
  };

  /* ---------- 计算器（真求值：调度场 + 定点显示） ---------- */
  function evalExpr(expr) {
    var s = expr.replace(/\s+/g, '');
    if (!s) { return { err: 'empty' }; }
    var pos = 0;
    function peek() { return s[pos]; }
    function parseExpr() {
      var v = parseTerm();
      while (peek() === '+' || peek() === '-') {
        var op = s[pos++];
        var r = parseTerm();
        v = (op === '+') ? v + r : v - r;
      }
      return v;
    }
    function parseTerm() {
      var v = parseFactor();
      while (peek() === '*' || peek() === '/' || peek() === '%') {
        var op = s[pos++];
        var r = parseFactor();
        if (op === '*') { v = v * r; }
        else if (op === '/') {
          if (r === 0) { throw new Error('div0'); }
          v = v / r;
        } else {
          if (r === 0) { throw new Error('div0'); }
          v = v % r;
        }
      }
      return v;
    }
    function parseFactor() {
      if (peek() === '+') { pos++; return parseFactor(); }
      if (peek() === '-') { pos++; return -parseFactor(); }
      if (peek() === '(') {
        pos++;
        var v = parseExpr();
        if (peek() !== ')') { throw new Error('paren'); }
        pos++;
        return v;
      }
      var start = pos;
      while (pos < s.length && /[0-9.]/.test(s[pos])) { pos++; }
      if (start === pos) { throw new Error('syntax'); }
      var num = parseFloat(s.slice(start, pos));
      if (isNaN(num)) { throw new Error('syntax'); }
      return num;
    }
    try {
      var val = parseExpr();
      if (pos !== s.length) { return { err: 'syntax' }; }
      if (!isFinite(val)) { return { err: 'overflow' }; }
      return { value: val };
    } catch (e) {
      return { err: e.message };
    }
  }
  var KEYS = ['7', '8', '9', '/', '4', '5', '6', '*', '1', '2', '3', '-',
              '0', '.', '%', '+', '(', ')', 'C', '='];
  var Calc = {
    title: '计算器', fullOnEnter: false,
    draw: function (ctx, S) {
      S0.statusBar(ctx, S, '计算器', '定点显示');
      /* 显示区与按键同一套圆角（R_MD）：上一版显示区是纯直角 + 2 px 描边，
       * 按键却是圆角，同一屏里两种转角语言。描边也去掉 —— 2 px 是「接管态」语义，
       * 一个静态显示区不该占用它。 */
      Ink.fillRR(ctx, 32, 72, W - 64, 120, R_MD, S.night ? TK.ink : TK.paper);
      Ink.text(ctx, Ink.fitText(ctx, S.calcExpr || '0', W - 96, TY.title, 'sans', 600),
        W - 48, 150, TY.title, S.night ? TK.paper : TK.ink, { align: 'right', weight: 600 });
      if (S.calcErr) {
        Ink.text(ctx, S.calcErr, 48, 176, 18, TK.ink3);
      }
      var cols = 4, rows = 5;
      var kw = (W - 64 - 3 * 12) / cols, kh = 96;
      S.keyRects = [];
      for (var i = 0; i < KEYS.length; i++) {
        var col = i % cols, row = Math.floor(i / cols);
        var r = { x: 32 + col * (kw + 12), y: 216 + row * (kh + 12), w: kw, h: kh };
        var isAct = (KEYS[i] === '=' || KEYS[i] === 'C');
        Ink.drawButton(ctx, r, KEYS[i], { size: TY.subhead, inverse: isAct, weight: 600 });
        S.keyRects.push({ r: r, k: KEYS[i] });
      }
      S0.bottomBar(ctx, S, '点击按键 · 左上角返回');
    },
    tap: function (x, y, S) {
      if (y < 44) { S.go('library'); return true; }
      for (var i = 0; i < S.keyRects.length; i++) {
        var it = S.keyRects[i];
        if (x >= it.r.x && x < it.r.x + it.r.w && y >= it.r.y && y < it.r.y + it.r.h) {
          var k = it.k;
          S.calcErr = '';
          if (k === 'C') { S.calcExpr = ''; S.calcResult = ''; return true; }
          if (k === '=') {
            var out = evalExpr(S.calcExpr);
            if (out.err) {
              S.calcErr = out.err === 'div0' ? '除数不能为 0' :
                (out.err === 'paren' ? '括号不匹配' :
                (out.err === 'overflow' ? '数值溢出' : '表达式有误'));
              return true;
            }
            S.calcExpr = String(Math.round(out.value * 1e6) / 1e6);
            return true;
          }
          S.calcExpr += k;
          return true;
        }
      }
      return false;
    },
    dirty: function () { return null; }
  };

  /* ---------- 阅读统计 ---------- */
  var Stats = {
    title: '阅读统计', fullOnEnter: false,
    draw: function (ctx, S) {
      S0.statusBar(ctx, S, '阅读统计', '本周');
      var days = ['一', '二', '三', '四', '五', '六', '日'];
      var mins = [38, 52, 0, 64, 45, 96, 72];
      var total = mins.reduce(function (a, b) { return a + b; }, 0);
      Ink.text(ctx, '本周共 ' + total + ' 分钟 · ' + Math.round(total / 60 * 10) / 10 + ' 小时',
        32, 108, 24, S.night ? TK.paper : TK.ink, { weight: 600 });
      Ink.text(ctx, '连续阅读 5 天 · 翻页 1,284 次', 32, 142, 18, TK.ink2);
      /* 16 灰条形图：不用彩色，墨水屏上灰度层级本身就是可读的视觉编码 */
      var baseY = 620, maxV = 100, bw = 64, gap = 28;
      var x0 = (W - (7 * bw + 6 * gap)) / 2;
      for (var i = 0; i < 7; i++) {
        var h = Math.round(mins[i] / maxV * 380);
        var x = x0 + i * (bw + gap);
        Ink.fillRect(ctx, x, baseY - h, bw, h, mins[i] ? Ink.g(4) : TK.ink4);
        Ink.strokeRect(ctx, x, baseY - 380, bw, 380, TK.ink4, 1);
        Ink.text(ctx, days[i], x + bw / 2, baseY + 30, 18, TK.ink2, { align: 'center' });
        if (mins[i]) {
          Ink.text(ctx, String(mins[i]), x + bw / 2, baseY - h - 12, 16, TK.ink2, { align: 'center' });
        }
      }
      Ink.hline(ctx, x0, baseY, 7 * bw + 6 * gap, TK.ink, 2);
      Ink.text(ctx, '单位：分钟', x0, baseY + 62, 16, TK.ink3);
      S0.bottomBar(ctx, S, '数据来自 user 分区的阅读日志 · 左上角返回');
    },
    tap: function (x, y, S) { if (y < 44) { S.go('library'); return true; } return false; },
    dirty: function () { return null; }
  };

  /* ---------- 看图 ---------- */
  function genImage(idx) {
    var c = Ink.makeCanvas(600, 800);
    var x = c.getContext('2d');
    if (idx === 0) {
      /* 16 级灰渐变：验证面板灰阶是否连续 */
      for (var i = 0; i < 16; i++) {
        x.fillStyle = Ink.rgb(Ink.g(i));
        x.fillRect(0, i * 50, 600, 50);
      }
    } else if (idx === 1) {
      x.fillStyle = Ink.rgb(TK.paper); x.fillRect(0, 0, 600, 800);
      x.strokeStyle = Ink.rgb(TK.ink); x.lineWidth = 3;
      for (var r = 30; r < 300; r += 30) {
        x.beginPath(); x.arc(300, 400, r, 0, Math.PI * 2); x.stroke();
      }
    } else {
      /* 有序抖动：验证 1-bit 抖动在墨水屏上的观感 */
      var bayer = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]];
      var img = x.createImageData(600, 800);
      for (var py = 0; py < 800; py++) {
        for (var px = 0; px < 600; px++) {
          var v = (px / 600) * 255;
          var thr = (bayer[py & 3][px & 3] + 0.5) / 16 * 255;
          var o = (v > thr) ? 255 : 0;
          var p = (py * 600 + px) * 4;
          img.data[p] = o; img.data[p + 1] = o; img.data[p + 2] = o; img.data[p + 3] = 255;
        }
      }
      x.putImageData(img, 0, 0);
    }
    return c;
  }
  var Viewer = {
    title: '看图', fullOnEnter: false,
    draw: function (ctx, S) {
      S0.statusBar(ctx, S, '看图', '第 ' + (S.imgIdx + 1) + ' / 3 张 · ' +
        ['', '几何', '抖动'][S.imgIdx] + (S.imgIdx === 0 ? '渐变' : ''));
      var src = S.imgCache[S.imgIdx] || (S.imgCache[S.imgIdx] = genImage(S.imgIdx));
      var zoom = S.imgZoom;
      var dw = 600 * zoom, dh = 800 * zoom;
      var dx = (W - dw) / 2 + S.imgPanX, dy = 180 + S.imgPanY;
      ctx.imageSmoothingEnabled = true;
      ctx.drawImage(src, dx, dy, dw, dh);
      /* 图片本身是内容，不加 2 px 描边（那是「接管态」语义）；只要一条 1 px 边提示边界。 */
      Ink.strokeRect(ctx, dx, dy, dw, dh, TK.ink4, 1);
      S.viewRect = { x: dx, y: dy, w: dw, h: dh };
      S0.bottomBar(ctx, S, '点击右侧切换图片 · 双击缩放 · 左上角返回');
    },
    tap: function (x, y, S) {
      if (y < 44) { S.go('library'); return true; }
      if (y > H - 44) { S.imgIdx = (S.imgIdx + 1) % 3; S.imgZoom = 1; S.imgPanX = 0; S.imgPanY = 0; return true; }
      S.imgZoom = S.imgZoom >= 2 ? 1 : S.imgZoom * 1.5;
      if (S.imgZoom === 1) { S.imgPanX = 0; S.imgPanY = 0; }
      return true;
    },
    dirty: function () { return null; }
  };

  /* ---------- 文件与导入 ---------- */
  var Files = {
    title: '文件与导入', fullOnEnter: false,
    draw: function (ctx, S) {
      S0.statusBar(ctx, S, '文件与导入', 'user 分区 41.2 / 64 MB');
      var entries = [
        { t: 'USB 大容量存储', d: '电脑会看到名为 INK601 的盘，把书拖进 books/ 即可', st: '未连接' },
        { t: '蓝牙传书', d: '手机 App 通过 BLE 推送，支持断点续传与 CRC 校验', st: S.bleConnected ? '已连接' : '未连接' },
        { t: 'SD 卡导入', d: '把书放进 /sd0/ink601/books/，插入后自动扫描', st: '未插入' }
      ];
      S.fileRects = [];
      for (var i = 0; i < entries.length; i++) {
        /* 行距 16 与目录 / 设置 / 列表书架同一条节奏；底色分层取代 2 px 描边。 */
        var y = 96 + i * 128;
        Ink.fillRR(ctx, 32, y, W - 64, 112, R_MD, TK.card);
        Ink.text(ctx, entries[i].t, 56, y + 44, TY.subhead, S.night ? TK.paper : TK.ink, { weight: 600 });
        Ink.text(ctx, entries[i].d, 56, y + 80, 18, TK.ink2);
        Ink.text(ctx, entries[i].st, W - 56, y + 44, TY.body,
          entries[i].st === '已连接' ? TK.ink : TK.ink3, { align: 'right', weight: 600 });
        S.fileRects.push({ x: 32, y: y, w: W - 64, h: 112, i: i });
      }
      if (S.transferPct >= 0) {
        Ink.text(ctx, '正在接收《潮汐与账本》', 32, 488, 22, S.night ? TK.paper : TK.ink);
        Ink.drawProgress(ctx, 32, 512, W - 64, S.transferPct);
        Ink.text(ctx, S.transferPct + '% · 2.1 MB / 3.4 MB · CRC32 校验中', 32, 548, 16, TK.ink2);
      }
      S0.bottomBar(ctx, S, '点击入口开始 · 左上角返回');
    },
    tap: function (x, y, S) {
      if (y < 44) { S.go('library'); return true; }
      for (var i = 0; i < S.fileRects.length; i++) {
        var r = S.fileRects[i];
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
          if (i === 1) { S.bleConnected = true; }
          S.transferPct = S.transferPct < 0 ? 0 : -1;
          return true;
        }
      }
      return false;
    },
    dirty: function () { return null; }
  };

  /* ---------- OTA ---------- */
  var Ota = {
    title: 'OTA 升级', fullOnEnter: false,
    draw: function (ctx, S) {
      S0.statusBar(ctx, S, 'OTA 升级', 'A/B 双槽');
      var steps = [
        ['校验签名', 'ECDSA-P256 + SHA-256，覆盖清单与各分区 CRC', '通过'],
        ['防回滚检查', '包内 sec=8 ≥ 本机 sec=7（只拒绝更旧的包）', '通过'],
        ['写入非活动槽', '目标 APP_B / SYSRES_B，user 与 nvm 不进包', S.otaStage >= 1 ? '进行中' : '待执行'],
        ['逐分区校验', '对比 crc_raw，任一不符即放弃并保留旧槽', S.otaStage >= 2 ? '通过' : '待执行'],
        ['切换槽位', '原子改写 FTABLE 槽位指针，失败自动回滚旧槽', S.otaStage >= 3 ? '完成' : '待执行']
      ];
      for (var i = 0; i < steps.length; i++) {
        var y = 96 + i * 118;
        var done = (i < S.otaStage);
        Ink.fillRR(ctx, 32, y, 8, 92, 4, done ? TK.ink : TK.ink4);
        Ink.text(ctx, (i + 1) + '. ' + steps[i][0], 60, y + 30, 24,
          S.night ? TK.paper : TK.ink, { weight: 600 });
        Ink.text(ctx, steps[i][1], 60, y + 62, 18, TK.ink2);
        Ink.text(ctx, done ? '已完成' : steps[i][2], W - 32, y + 30, TY.body,
          done ? TK.ink : TK.ink3, { align: 'right', weight: 600 });
      }
      var r = { x: 32, y: H - 140, w: (W - 80) / 2, h: 60 };
      var r2 = { x: 48 + (W - 80) / 2, y: H - 140, w: (W - 80) / 2, h: 60 };
      Ink.drawButton(ctx, r, '开始升级', { size: 22, inverse: true });
      Ink.drawButton(ctx, r2, '模拟失败回滚', { size: 22 });
      S.otaRects = [r, r2];
      S0.bottomBar(ctx, S, '升级期间禁止休眠 · 左上角返回');
    },
    tap: function (x, y, S) {
      if (y < 44) { S.go('settings'); return true; }
      var r = S.otaRects;
      if (r && y >= r[0].y && y < r[0].y + r[0].h) {
        if (x >= r[0].x && x < r[0].x + r[0].w) { S.otaStage = (S.otaStage + 1) % 4; return true; }
        if (x >= r[1].x && x < r[1].x + r[1].w) { S.otaStage = 0; S.go('edge'); return true; }
      }
      return false;
    },
    dirty: function () { return null; }
  };

  /* ---------- 异常态（6 类） ---------- */
  var EDGE = [
    { k: 'empty', t: '书架是空的', d: '用 USB、蓝牙或 SD 卡导入第一本书' },
    { k: 'empty', t: '没有匹配的书', d: '换个关键词，或者清空筛选条件' },
    { k: 'error', t: '这本书打不开', d: '文件损坏或编码不支持（当前支持 EPUB / TXT / FB2 / MD）' },
    { k: 'error', t: '蓝牙未连接', d: '请在手机 App 里重新配对，传输会从断点继续' },
    { k: 'error', t: '存储空间不足', d: 'user 分区剩余 1.2 MB，删除几本书或清空回收站' },
    { k: 'empty', t: '电量过低', d: '剩余 4%，请连接充电器；低于 3479 mV 将自动关机' }
  ];
  var Edge = {
    title: '异常态', fullOnEnter: true,
    draw: function (ctx, S) {
      var e = EDGE[S.edgeIdx % EDGE.length];
      S0.statusBar(ctx, S, '异常态 ' + ((S.edgeIdx % EDGE.length) + 1) + ' / 6', e.k === 'error' ? '错误' : '空状态');
      Ink.drawStatePage(ctx, e.k, e.t, e.d, S.night);
      var r = { x: (W - 360) / 2, y: 700, w: 360, h: 60 };
      Ink.drawButton(ctx, r, '下一个异常态', { size: 22, inverse: true });
      S.edgeRect = r;
      S0.bottomBar(ctx, S, '六类必设计：空 / 加载 / 错误 / 边界 / 权限 / 离线');
    },
    tap: function (x, y, S) {
      if (y < 44) { S.go('library'); return true; }
      var r = S.edgeRect;
      if (r && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) { S.edgeIdx++; return true; }
      return false;
    },
    dirty: function () { return null; }
  };

  global.InkApps = {
    calendar: Cal, calculator: Calc, stats: Stats, viewer: Viewer,
    files: Files, ota: Ota, edge: Edge,
    evalExpr: evalExpr, isLeap: isLeap, daysIn: daysIn, weekday: weekday
  };
})(window);
