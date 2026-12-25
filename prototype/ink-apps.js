/* ink-apps.js —— 场景（二）：日历 / 计算器 / 统计 / 看图 / 文件导入 / OTA / 异常态 */
(function (global) {
  'use strict';
  var Ink = global.Ink, S0 = global.InkScenes;
  var W = Ink.W, H = Ink.H, TK = Ink.TOKEN;
  var TY = Ink.TYPE, R_MD = Ink.R_MD;

  function inRect(x, y, r) { return !!r && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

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
      var t = Ink.th();
      var y = S.calY, m = S.calM;
      S0.statusBar(ctx, S, S.clock || '20:41', (m + ' 月') );
      /* 与设置 / 目录 / 书签同一条题头线：返回键 + 32 px 标题 + 副标题。
       * 之前日历没有题头，只有状态栏里一行小字，退不出去也没有页面名。 */
      S0.headerRow(ctx, S, '日历', m + ' 月 · 点上方切换月份');

      var names = ['日', '一', '二', '三', '四', '五', '六'];
      var cw = (W - 64) / 7;
      for (var i = 0; i < 7; i++) {
        Ink.text(ctx, names[i], 32 + cw * i + cw / 2, 148, 18,
          i === 0 || i === 6 ? t.ink3 : t.ink2, { align: 'center' });
      }
      Ink.hline(ctx, 32, 164, W - 64, t.ink4, 1);
      var first = weekday(y, m, 1);
      var total = daysIn(y, m);
      for (var d = 1; d <= total; d++) {
        var idx = first + d - 1;
        var col = idx % 7, row = Math.floor(idx / 7);
        var cx = 32 + col * cw, cy = 216 + row * 88;
        var today = (d === 8 && m === 12);
        var th = Ink.th();
        if (today) { Ink.fillRR(ctx, cx + 8, cy - 36, cw - 16, 64, R_MD, th.accent); }
        Ink.text(ctx, String(d), cx + cw / 2, cy, TY.subhead,
          today ? th.on : th.ink,
          { align: 'center', weight: today ? 600 : 400 });
        Ink.hline(ctx, cx + 8, cy + 20, cw - 16, t.ink4, 1);
      }
      S0.bottomBar(ctx, S, '');
    },
    tap: function (x, y, S) {
      if (inRect(x, y, S.backRect) || y < 48) { S.go('library'); return true; }
      if (y < 170) {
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
      var t = Ink.th();
      S0.statusBar(ctx, S, S.clock || '20:41', '');
      S0.headerRow(ctx, S, '计算器', '定点显示 · 支持括号与百分号');
      /* 显示区与按键同一套圆角（R_MD）：上一版显示区是纯直角 + 2 px 描边，
       * 按键却是圆角，同一屏里两种转角语言。描边也去掉 —— 2 px 是「接管态」语义，
       * 一个静态显示区不该占用它。 */
      Ink.fillRR(ctx, 32, 124, W - 64, 120, R_MD, t.card);
      Ink.text(ctx, Ink.fitText(ctx, S.calcExpr || '0', W - 96, TY.title, 'sans', 600),
        W - 48, 202, TY.title, t.ink, { align: 'right', weight: 600 });
      if (S.calcErr) {
        Ink.text(ctx, S.calcErr, 48, 228, 18, t.ink3);
      }
      var cols = 4, rows = 5;
      var kw = (W - 64 - 3 * 12) / cols, kh = 96;
      S.keyRects = [];
      for (var i = 0; i < KEYS.length; i++) {
        var col = i % cols, row = Math.floor(i / cols);
        var r = { x: 32 + col * (kw + 12), y: 268 + row * (kh + 12), w: kw, h: kh };
        var isAct = (KEYS[i] === '=' || KEYS[i] === 'C');
        Ink.drawButton(ctx, r, KEYS[i], { size: TY.subhead, inverse: isAct, weight: 600 });
        S.keyRects.push({ r: r, k: KEYS[i] });
      }
      S0.bottomBar(ctx, S, '');
    },
    tap: function (x, y, S) {
      if (inRect(x, y, S.backRect) || y < 48) { S.go('library'); return true; }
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
      var t = Ink.th();
      S0.statusBar(ctx, S, S.clock || '20:41', '');
      S0.headerRow(ctx, S, '阅读统计', '本周');
      var days = ['一', '二', '三', '四', '五', '六', '日'];
      var mins = [38, 52, 0, 64, 45, 96, 72];
      var total = mins.reduce(function (a, b) { return a + b; }, 0);
      Ink.text(ctx, '本周共 ' + total + ' 分钟 · ' + Math.round(total / 60 * 10) / 10 + ' 小时',
        32, 152, 24, t.ink, { weight: 600 });
      Ink.text(ctx, '连续阅读 5 天 · 翻页 1,284 次', 32, 186, 18, t.ink2);
      /* 16 灰条形图：不用彩色，墨水屏上灰度层级本身就是可读的视觉编码 */
      var baseY = 660, maxV = 100, bw = 64, gap = 28;
      var x0 = (W - (7 * bw + 6 * gap)) / 2;
      for (var i = 0; i < 7; i++) {
        var h = Math.round(mins[i] / maxV * 380);
        var x = x0 + i * (bw + gap);
        Ink.fillRect(ctx, x, baseY - h, bw, h, mins[i] ? Ink.g(4) : t.ink4);
        Ink.strokeRect(ctx, x, baseY - 380, bw, 380, t.ink4, 1);
        Ink.text(ctx, days[i], x + bw / 2, baseY + 30, 18, t.ink2, { align: 'center' });
        if (mins[i]) {
          Ink.text(ctx, String(mins[i]), x + bw / 2, baseY - h - 12, 16, t.ink2, { align: 'center' });
        }
      }
      Ink.hline(ctx, x0, baseY, 7 * bw + 6 * gap, Ink.th().accent, 2);
      Ink.text(ctx, '单位：分钟', x0, baseY + 62, 16, t.ink3);
      S0.bottomBar(ctx, S, '');
    },
    tap: function (x, y, S) {
      if (inRect(x, y, S.backRect) || y < 48) { S.go('library'); return true; }
      return false;
    },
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
      /* 图像内容是「一张图」，不跟随主题：白底黑线才是它本来的样子。 */
      x.fillStyle = Ink.rgb(Ink.TOKEN.paper); x.fillRect(0, 0, 600, 800);
      x.strokeStyle = Ink.rgb(Ink.TOKEN.ink); x.lineWidth = 3;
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
      var t = Ink.th();
      S0.statusBar(ctx, S, S.clock || '20:41', '');
      S0.headerRow(ctx, S, '看图', '第 ' + (S.imgIdx + 1) + ' / 3 张 · 点图缩放');
      var src = S.imgCache[S.imgIdx] || (S.imgCache[S.imgIdx] = genImage(S.imgIdx));
      var zoom = S.imgZoom;
      var dw = 600 * zoom, dh = 800 * zoom;
      var dx = (W - dw) / 2 + S.imgPanX, dy = 132 + S.imgPanY;
      ctx.imageSmoothingEnabled = true;
      ctx.drawImage(src, dx, dy, dw, dh);
      /* 图片本身是内容，不加 2 px 描边（那是「接管态」语义）；只要一条 1 px 边提示边界。 */
      Ink.strokeRect(ctx, dx, dy, dw, dh, t.ink4, 1);
      S.viewRect = { x: dx, y: dy, w: dw, h: dh };
      S0.bottomBar(ctx, S, '');
    },
    tap: function (x, y, S) {
      if (inRect(x, y, S.backRect) || y < 48) { S.go('library'); return true; }
      if (y > H - 44) { S.imgIdx = (S.imgIdx + 1) % 3; S.imgZoom = 1; S.imgPanX = 0; S.imgPanY = 0; return true; }
      S.imgZoom = S.imgZoom >= 2 ? 1 : S.imgZoom * 1.5;
      if (S.imgZoom === 1) { S.imgPanX = 0; S.imgPanY = 0; }
      return true;
    },
    dirty: function () { return null; }
  };

  /* ---------- 文件管理器 ----------
   * 一个最小的只读文件系统模型：目录树 + 每层条目。
   * 真正的固件走 FatFS，这里只演示「进入 / 返回 / 打开」的交互与版面，
   * 不模拟重命名、删除这些破坏性操作。 */
  var FS = {
    '': { dirs: ['books', 'fonts', 'notes', 'trash'], files: [] },
    'books': { dirs: [], files: [
      { n: '潮汐与账本.epub', s: '1.2 MB', b: 0 },
      { n: '灯塔的值守人.epub', s: '860 KB', b: 1 },
      { n: '修船的规矩.txt', s: '128 KB', b: 2 },
      { n: '图书馆的旧杂志.epub', s: '2.4 MB', b: 3 },
      { n: '停电的那一夜.fb2', s: '740 KB', b: 4 }
    ] },
    'fonts': { dirs: [], files: [
      { n: 'EmilyFont_Book.ttf', s: '4.1 MB' },
      { n: 'NotoSansCJK.sc.otf', s: '8.7 MB' },
      { n: 'SourceHanSerif.otf', s: '12.3 MB' }
    ] },
    'notes': { dirs: [], files: [
      { n: '读书笔记.txt', s: '12 KB' },
      { n: '摘抄-盐场.txt', s: '4 KB' }
    ] },
    'trash': { dirs: [], files: [
      { n: '旧稿-海岛纪事.txt', s: '96 KB' }
    ] }
  };

  function fsNode(path) { return FS[path.join('/')] || FS['']; }

  /* 文件操作：改的是内存里的 FS 对象。真机上对应 FatFS 的 f_rename / f_unlink / 块拷贝。 */
  function fsKey(S) { return (S.fsPath || []).join('/'); }

  function uniqueName(node, name, skip) {
    var list = node.files.filter(function (f) { return f !== skip; });
    if (!list.some(function (f) { return f.n === name; })) { return name; }
    var dot = name.lastIndexOf('.');
    var base = dot > 0 ? name.slice(0, dot) : name;
    var ext = dot > 0 ? name.slice(dot) : '';
    for (var i = 2; i < 999; i++) {
      var cand = base + ' (' + i + ')' + ext;
      if (!list.some(function (f) { return f.n === cand; })) { return cand; }
    }
    return name;
  }

  function doPaste(S) {
    if (!S.fsClip) { return; }
    var node = fsNode(S.fsPath || []);
    var src = FS[S.fsClip.from];
    var items = S.fsClip.items;
    items.forEach(function (it) {
      var clone = { n: uniqueName(node, it.n), s: it.s };
      if (it.b !== undefined) { clone.b = it.b; }
      node.files.push(clone);
    });
    if (S.fsClip.op === 'move' && src) {
      items.forEach(function (it) {
        src.files = src.files.filter(function (f) { return f !== it; });
      });
    }
    S.fsNote = (S.fsClip.op === 'move' ? '已移动 ' : '已复制 ') + items.length + ' 项到此处';
    S.fsClip = null;
  }

  function deleteFiles(S, list) {
    var node = fsNode(S.fsPath || []);
    list.forEach(function (f) { node.files = node.files.filter(function (x) { return x !== f; }); });
    S.fsNote = '已删除 ' + list.length + ' 项';
    S.fsSel = []; S.fsMulti = false; S.fsConfirm = false; S.fsMenu = null;
  }

  function commitRename(S) {
    var m = S.fsModal;
    if (!m) { return; }
    var name = (m.value || '').trim();
    if (name && m.target) {
      var node = fsNode(S.fsPath || []);
      m.target.n = uniqueName(node, name, m.target);
      S.fsNote = '已重命名为 ' + m.target.n;
    }
    S.fsModal = null;
    S.fsConfirm = false;
  }

  var Browser = {
    title: '文件管理', fullOnEnter: false,

    draw: function (ctx, S) {
      var t = Ink.th();
      var path = S.fsPath || [];
      var node = fsNode(path);
      var multi = !!S.fsMulti;
      S0.statusBar(ctx, S, S.clock || '20:41', '');

      /* 返回键：子目录里是「上一级」，根目录是「离开文件管理」。 */
      S.fsBack = { x: 32, y: 52, w: 56, h: 56 };
      Ink.drawBackKey(ctx, 60, 80, 22, t.ink, 2);
      Ink.text(ctx, path.length ? path[path.length - 1] : 'user', 104, 96, TY.title, t.ink,
        { weight: 600, track: Ink.TRACK.title });

      /* 标题右侧：有剪贴板时是「粘贴」，否则是条目数 + 多选入口。 */
      S.fsPaste = null;
      S.fsMultiBtn = null;
      if (S.fsClip) {
        S.fsPaste = { x: W - 32 - 140, y: 62, w: 140, h: 52 };
        Ink.drawButton(ctx, S.fsPaste, '粘贴 ' + S.fsClip.items.length + ' 项',
          { size: TY.meta, inverse: true, radius: R_MD });
      } else if (!multi && node.files.length) {
        S.fsMultiBtn = { x: W - 32 - 92, y: 62, w: 92, h: 52 };
        Ink.drawButton(ctx, S.fsMultiBtn, '多选', { size: TY.meta, radius: R_MD, ghost: true });
        Ink.text(ctx, (node.dirs.length + node.files.length) + ' 项',
          S.fsMultiBtn.x - 20, 94, TY.meta, t.ink3, { align: 'right' });
      } else {
        Ink.text(ctx, (node.dirs.length + node.files.length) + ' 项', W - 32, 94, TY.meta, t.ink3,
          { align: 'right' });
      }

      var rows = [];
      if (path.length) { rows.push({ up: true }); }
      for (var d = 0; d < node.dirs.length; d++) { rows.push({ dir: node.dirs[d] }); }
      for (var f = 0; f < node.files.length; f++) { rows.push({ file: node.files[f], fi: f }); }

      S.fsRects = [];
      var ROW_H = 88, TOP = 124;
      for (var i = 0; i < rows.length; i++) {
        var ry = TOP + i * ROW_H;
        if (ry + ROW_H > 916) { break; }
        var r = { x: 32, y: ry, w: W - 64, h: ROW_H - 12 };
        var row = rows[i];
        var isDir = !!row.up || !!row.dir;
        var sel = multi && row.file && (S.fsSel || []).indexOf(row.fi) >= 0;
        Ink.fillRR(ctx, r.x, r.y, r.w, r.h, R_MD, sel ? t.accent : t.card);

        var ix = r.x + 24, iy = r.y + r.h / 2;
        if (multi) {
          /* 多选态左侧换成勾选圈。「..」不是条目，不给勾选框，只留出等宽缩进。 */
          if (!row.up) {
            if (sel) {
              Ink.fillCircle(ctx, ix + 13, iy, 11, t.on);
              Ink.icon(ctx, 'check', ix + 13, iy, 16, t.accent, 2);
            } else {
              Ink.ring(ctx, ix + 13, iy, 11, t.ink4, 1);
            }
          }
          ix += 36;
        }

        var label, meta = '';
        if (row.up) { label = '..'; meta = '上一级'; }
        else if (row.dir) { label = row.dir + '/'; }
        else { label = row.file.n; meta = row.file.s; }

        var fg = sel ? t.on : t.ink3;
        if (isDir) {
          /* 目录 = 实心灰夹子，文件 = 线条纸片：实心/描边的对比比两种线条更好区分。 */
          Ink.fillRR(ctx, ix, iy - 8, 26, 20, 3, fg);
          Ink.fillRR(ctx, ix + 2, iy - 13, 12, 7, 2, fg);
        } else {
          Ink.strokeRR(ctx, ix + 2, iy - 13, 20, 26, 3, fg, 2);
          Ink.hline(ctx, ix + 7, iy - 4, 10, fg, 1);
          Ink.hline(ctx, ix + 7, iy + 2, 10, fg, 1);
        }
        Ink.text(ctx, label, r.x + (multi ? 108 : 72), r.y + 44, TY.body,
          sel ? t.on : t.ink, { weight: isDir ? 600 : 400 });
        if (meta) {
          Ink.text(ctx, meta, r.x + r.w - 24, r.y + 44, TY.meta,
            sel ? t.on : t.ink3, { align: 'right' });
        }
        S.fsRects.push({ x: r.x, y: r.y, w: r.w, h: r.h, row: row });
      }

      if (!rows.length) {
        Ink.drawStatePage(ctx, 'empty', '这个文件夹是空的', '从别处复制文件粘贴到这里');
      }
      if (S.fsNote) { Ink.text(ctx, S.fsNote, 32, 902, TY.micro, t.ink3); }

      if (multi) {
        /* 多选态：底栏让位给动作条，破坏性操作放最右。 */
        S0.bottomBar(ctx, S, '', { nav: false });
        S.fsSelRects = [];
        var acts = [
          { k: 'all', t: '全选' },
          { k: 'copy', t: '复制' },
          { k: 'move', t: '移动' },
          { k: 'del', t: S.fsConfirm ? '确认删除' : '删除' },
          { k: 'exit', t: '退出' }
        ];
        var aw = (W - 64 - 8 * (acts.length - 1)) / acts.length;
        Ink.text(ctx, '已选 ' + (S.fsSel || []).length + ' 项', 32, 936, TY.micro, t.ink3);
        for (var a = 0; a < acts.length; a++) {
          var ar = { x: 32 + a * (aw + 8), y: 948, w: aw, h: 52 };
          var off = !(S.fsSel || []).length && acts[a].k !== 'all' && acts[a].k !== 'exit';
          Ink.drawButton(ctx, ar, acts[a].t, {
            size: TY.meta, radius: R_MD, disabled: off,
            inverse: acts[a].k === 'copy' && !off,
            weight: (acts[a].k === 'del' && S.fsConfirm) ? 600 : 400
          });
          S.fsSelRects.push({ r: ar, k: acts[a].k, off: off });
        }
      } else {
        S0.bottomBar(ctx, S, S.fsClip ? '切换到目标文件夹，再点右上角「粘贴」' : '点文件打开操作菜单 · 左上角返回');
      }

      /* ---- 点击文件后弹出的操作菜单 ---- */
      S.fsMenuRects = null;
      if (S.fsMenu) {
        var items = [
          { k: 'open', t: '打开' },
          { k: 'copy', t: '复制' },
          { k: 'move', t: '移动' },
          { k: 'rename', t: '重命名' },
          { k: 'del', t: S.fsConfirm ? '再点一次删除' : '删除' },
          { k: 'multi', t: '多选' }
        ];
        var mh = 24 + items.length * 56;
        var my = Math.max(120, Math.min(916 - mh, S.fsMenu.y - 30));
        var mp = { x: W - 32 - 300, y: my, w: 300, h: mh };
        /* 菜单是接管态：先铺不透明底再压 2 px 深灰描边，把下面的列表完全盖住。 */
        Ink.fillRR(ctx, mp.x, mp.y, mp.w, mp.h, R_MD, t.page);
        Ink.strokeRR(ctx, mp.x, mp.y, mp.w, mp.h, R_MD, t.accent, 2);
        S.fsMenuRects = [];
        for (var m = 0; m < items.length; m++) {
          var mr = { x: mp.x + 8, y: mp.y + 12 + m * 56, w: mp.w - 16, h: 52 };
          Ink.text(ctx, items[m].t, mr.x + 20, mr.y + 34, TY.body,
            items[m].k === 'del' && S.fsConfirm ? t.accent : t.ink,
            { weight: items[m].k === 'del' && S.fsConfirm ? 600 : 400 });
          S.fsMenuRects.push({ r: mr, k: items[m].k });
        }
      }

      /* ---- 重命名输入框 ---- */
      S.fsModalRects = null;
      if (S.fsModal) {
        /* 模态必须完全遮住底下的菜单，否则两层文字会叠在一起。 */
        Ink.fillRect(ctx, 0, 0, W, H, t.page);
        var mc = { x: 64, y: 352, w: W - 128, h: 300 };
        Ink.fillRR(ctx, mc.x, mc.y, mc.w, mc.h, Ink.R_MAIN, t.card);
        Ink.text(ctx, '重命名', mc.x + 32, mc.y + 54, TY.subhead, t.ink, { weight: 600 });
        var box = { x: mc.x + 32, y: mc.y + 82, w: mc.w - 64, h: 64 };
        Ink.fillRR(ctx, box.x, box.y, box.w, box.h, R_MD, t.paper);
        Ink.strokeRR(ctx, box.x, box.y, box.w, box.h, R_MD, t.accent, 1);
        Ink.text(ctx, S.fsModal.value + '|', box.x + 20, box.y + 42, TY.body, t.ink);
        Ink.text(ctx, '键盘输入 · Enter 确认 · Esc 取消', mc.x + 32, mc.y + 182, TY.micro, t.ink3);
        var bw = (mc.w - 80) / 2;
        S.fsModalRects = {
          ok: { x: mc.x + 32, y: mc.y + 212, w: bw, h: 52 },
          no: { x: mc.x + 48 + bw, y: mc.y + 212, w: bw, h: 52 }
        };
        Ink.drawButton(ctx, S.fsModalRects.ok, '确定', { size: TY.body, inverse: true, radius: R_MD });
        Ink.drawButton(ctx, S.fsModalRects.no, '取消', { size: TY.body, radius: R_MD });
      }
    },

    tap: function (x, y, S) {
      /* 模态盖住整屏，优先处理。 */
      if (S.fsModal) {
        if (inRect(x, y, S.fsModalRects.ok)) { commitRename(S); return true; }
        if (inRect(x, y, S.fsModalRects.no)) { S.fsModal = null; return true; }
        return true;
      }

      /* 菜单打开时：命中项执行；点空白关闭；点别处不穿透到列表。 */
      if (S.fsMenu) {
        var ms = S.fsMenuRects || [];
        for (var m = 0; m < ms.length; m++) {
          if (!inRect(x, y, ms[m].r)) { continue; }
          runMenu(S, ms[m].k);
          return true;
        }
        S.fsMenu = null;
        S.fsConfirm = false;
        return true;
      }

      if (S.fsConfirm) { S.fsConfirm = false; }

      if (S.fsPaste && inRect(x, y, S.fsPaste)) { doPaste(S); return true; }
      if (S.fsMultiBtn && inRect(x, y, S.fsMultiBtn)) {
        S.fsMulti = true; S.fsSel = []; return true;
      }

      if (S.fsBack && (inRect(x, y, S.fsBack) || y < 48)) {
        var p = S.fsPath || [];
        if (S.fsMulti) { S.fsMulti = false; S.fsSel = []; return true; }
        S.fsSel = [];
        if (p.length) { S.fsPath = p.slice(0, -1); } else { S.go('files'); }
        return true;
      }

      /* 多选动作条。 */
      if (S.fsMulti && S.fsSelRects) {
        for (var a = 0; a < S.fsSelRects.length; a++) {
          var act = S.fsSelRects[a];
          if (!inRect(x, y, act.r) || act.off) { continue; }
          var node = fsNode(S.fsPath || []);
          var picked = (S.fsSel || []).map(function (fi) { return node.files[fi]; })
            .filter(function (f) { return !!f; });
          if (act.k === 'all') {
            S.fsSel = [];
            for (var z = 0; z < node.files.length; z++) { S.fsSel.push(z); }
            return true;
          }
          if (act.k === 'exit') { S.fsMulti = false; S.fsSel = []; return true; }
          if (act.k === 'del') {
            if (!S.fsConfirm) { S.fsConfirm = true; return true; }
            deleteFiles(S, picked);
            return true;
          }
          if (act.k === 'copy' || act.k === 'move') {
            S.fsClip = { op: act.k, from: fsKey(S), items: picked.slice() };
            S.fsMulti = false; S.fsSel = [];
            S.fsNote = (act.k === 'copy' ? '已复制 ' : '已剪切 ') + picked.length +
              ' 项，切到目标文件夹后点「粘贴」';
            return true;
          }
          return true;
        }
      }

      var rs = S.fsRects || [];
      for (var i = 0; i < rs.length; i++) {
        if (!inRect(x, y, rs[i])) { continue; }
        var row = rs[i].row;
        if (S.fsMulti) {
          if (!row.file) { return true; }
          var at = (S.fsSel || []).indexOf(row.fi);
          if (at >= 0) { S.fsSel.splice(at, 1); } else { S.fsSel.push(row.fi); }
          S.fsConfirm = false;
          return true;
        }
        /* 目录直接进入；文件点一下弹操作菜单（不做长按）。 */
        if (row.up) { S.fsPath = (S.fsPath || []).slice(0, -1); return true; }
        if (row.dir) { S.fsPath = (S.fsPath || []).concat([row.dir]); return true; }
        if (row.file) {
          S.fsMenu = { row: row, y: rs[i].y };
          S.fsConfirm = false;
          return true;
        }
        return true;
      }

      /* 底栏导航：多选态下底栏已被动作条占用，不处理。 */
      if (!S.fsMulti && S.navRects) {
        for (var n = 0; n < S.navRects.length; n++) {
          if (inRect(x, y, S.navRects[n])) {
            S.go(S.navRects[n].k === 'home' ? 'library' : S.navRects[n].k);
            return true;
          }
        }
      }
      return false;
    },
    dirty: function () { return null; }
  };

  /* 菜单动作分发。 */
  function runMenu(S, k) {
    var row = S.fsMenu && S.fsMenu.row;
    if (!row || !row.file) { S.fsMenu = null; return; }
    var file = row.file;
    if (k === 'open') {
      S.fsMenu = null;
      if (file.b !== undefined) { S.book = S0.BOOKS[file.b]; S.page = 0; S.go('reader'); }
      return;
    }
    if (k === 'copy' || k === 'move') {
      S.fsClip = { op: k, from: fsKey(S), items: [file] };
      S.fsMenu = null;
      S.fsNote = (k === 'copy' ? '已复制 ' : '已剪切 ') + file.n + '，切到目标文件夹后点「粘贴」';
      return;
    }
    if (k === 'rename') {
      S.fsMenu = null;
      S.fsModal = { value: file.n, target: file };
      S.fsModalCommit = function () { commitRename(S); };
      return;
    }
    if (k === 'del') {
      if (!S.fsConfirm) { S.fsConfirm = true; return; }
      deleteFiles(S, [file]);
      return;
    }
    if (k === 'multi') {
      S.fsMenu = null; S.fsMulti = true; S.fsSel = [];
      var node = fsNode(S.fsPath || []);
      var at = node.files.indexOf(file);
      if (at >= 0) { S.fsSel = [at]; }
      return;
    }
    S.fsMenu = null;
  }

  /* ---------- 文件与导入 ---------- */
  var Files = {
    title: '文件与导入', fullOnEnter: false,
    draw: function (ctx, S) {
      var t = Ink.th();
      S0.statusBar(ctx, S, S.clock || '20:41', 'user 41.2 / 64 MB');
      S0.headerRow(ctx, S, '文件与导入', 'USB / 蓝牙 / SD 三条导入通道');
      var entries = [
        { t: '文件管理', d: '浏览 user 与 SD 卡里的书、字体与笔记，点开即可阅读', st: '进入' },
        { t: 'USB 大容量存储', d: '电脑会看到名为 INK601 的盘，把书拖进 books/ 即可', st: '未连接' },
        { t: '蓝牙传书', d: '手机 App 通过 BLE 推送，支持断点续传与 CRC 校验', st: S.bleConnected ? '已连接' : '未连接' },
        { t: 'SD 卡导入', d: '把书放进 /sd0/ink601/books/，插入后自动扫描', st: '未插入' }
      ];
      S.fileRects = [];
      for (var i = 0; i < entries.length; i++) {
        /* 行距 16 与目录 / 设置 / 列表书架同一条节奏；底色分层取代 2 px 描边。 */
        var y = 128 + i * 128;
        Ink.fillRR(ctx, 32, y, W - 64, 112, R_MD, Ink.th().card);
        Ink.text(ctx, entries[i].t, 56, y + 44, TY.subhead, t.ink, { weight: 600 });
        Ink.text(ctx, entries[i].d, 56, y + 80, 18, t.ink2);
        Ink.text(ctx, entries[i].st, W - 56, y + 44, TY.body,
          entries[i].st === '已连接' ? t.ink : t.ink3, { align: 'right', weight: 600 });
        S.fileRects.push({ x: 32, y: y, w: W - 64, h: 112, i: i });
      }
      if (S.transferPct >= 0) {
        Ink.text(ctx, '正在接收《潮汐与账本》', 32, 656, 22, t.ink);
        Ink.drawProgress(ctx, 32, 680, W - 64, S.transferPct);
        Ink.text(ctx, S.transferPct + '% · 2.1 MB / 3.4 MB · CRC32 校验中', 32, 716, 16, t.ink2);
      }
      S0.bottomBar(ctx, S, '');
    },
    tap: function (x, y, S) {
      if (inRect(x, y, S.backRect) || y < 48) { S.go('library'); return true; }
      for (var i = 0; i < S.fileRects.length; i++) {
        var r = S.fileRects[i];
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
          if (i === 0) { S.fsPath = []; S.go('browser'); return true; }   // 文件管理
          if (i === 2) { S.bleConnected = true; }                          // 蓝牙传书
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
      var t = Ink.th();
      S0.statusBar(ctx, S, S.clock || '20:41', '');
      S0.headerRow(ctx, S, 'OTA 升级', 'A/B 双槽 · 升级不碰用户数据');
      var steps = [
        ['校验签名', 'ECDSA-P256 + SHA-256，覆盖清单与各分区 CRC', '通过'],
        ['防回滚检查', '包内 sec=8 ≥ 本机 sec=7（只拒绝更旧的包）', '通过'],
        ['写入非活动槽', '目标 APP_B / SYSRES_B，user 与 nvm 不进包', S.otaStage >= 1 ? '进行中' : '待执行'],
        ['逐分区校验', '对比 crc_raw，任一不符即放弃并保留旧槽', S.otaStage >= 2 ? '通过' : '待执行'],
        ['切换槽位', '原子改写 FTABLE 槽位指针，失败自动回滚旧槽', S.otaStage >= 3 ? '完成' : '待执行']
      ];
      for (var i = 0; i < steps.length; i++) {
        var y = 128 + i * 118;
        var done = (i < S.otaStage);
        Ink.fillRR(ctx, 32, y, 8, 92, 4, done ? Ink.th().accent : t.ink4);  // pill 半径 = min(8,92)/2
        Ink.text(ctx, (i + 1) + '. ' + steps[i][0], 60, y + 30, 24,
          t.ink, { weight: 600 });
        Ink.text(ctx, steps[i][1], 60, y + 62, 18, t.ink2);
        Ink.text(ctx, done ? '已完成' : steps[i][2], W - 32, y + 30, TY.body,
          done ? t.ink : t.ink3, { align: 'right', weight: 600 });
      }
      /* 按钮底沿必须让出 bottomBar 的提示行（H-84）与底栏（H-80）：
       * 原来 y = H-140 正好压到 H-80，把「升级期间禁止休眠」整行盖住了。 */
      var r = { x: 32, y: H - 190, w: (W - 80) / 2, h: 52 };
      var r2 = { x: 48 + (W - 80) / 2, y: H - 190, w: (W - 80) / 2, h: 52 };
      Ink.drawButton(ctx, r, '开始升级', { size: 22, inverse: true });
      Ink.drawButton(ctx, r2, '模拟失败回滚', { size: 22 });
      S.otaRects = [r, r2];
      S0.bottomBar(ctx, S, '升级期间禁止休眠');
    },
    tap: function (x, y, S) {
      if (inRect(x, y, S.backRect) || y < 48) { S.go('settings'); return true; }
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
      var t = Ink.th();
      var e = EDGE[S.edgeIdx % EDGE.length];
      S0.statusBar(ctx, S, S.clock || '20:41', '');
      S0.headerRow(ctx, S, '异常态', (S.edgeIdx % EDGE.length + 1) + ' / 6 · 空状态与错误态');
      Ink.drawStatePage(ctx, e.k, e.t, e.d, S.night);
      var r = { x: (W - 360) / 2, y: 700, w: 360, h: 52 };
      Ink.drawButton(ctx, r, '下一个异常态', { size: 22, inverse: true });
      S.edgeRect = r;
      S0.bottomBar(ctx, S, '');
    },
    tap: function (x, y, S) {
      if (inRect(x, y, S.backRect) || y < 48) { S.go('library'); return true; }
      var r = S.edgeRect;
      if (r && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) { S.edgeIdx++; return true; }
      return false;
    },
    dirty: function () { return null; }
  };

  global.InkApps = {
    calendar: Cal, calculator: Calc, stats: Stats, viewer: Viewer,
    files: Files, browser: Browser, ota: Ota, edge: Edge,
    evalExpr: evalExpr, isLeap: isLeap, daysIn: daysIn, weekday: weekday
  };
})(window);
