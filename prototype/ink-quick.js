/* ink-quick.js —— 下拉快捷面板（ADR-22）+ 分区刷新强度演示（ADR-21）
 *
 * 为什么这样写：
 *  - 面板是**浮层**，不是独立应用：它覆盖在当前页面之上，所以先让宿主场景把画面画完，
 *    再在顶部叠一张 paper 卡片。2 px 描边是 ADR-11 里唯一给浮层/接管态预留的加粗用法。
 *  - 按压反馈必须是**圆内填充变化**而不是缩放：墨水屏没有动画，缩放既做不到也会造成
 *    大范围重绘。圆钮半径恒定 48 px（直径 96），按下只换颜色。
 *  - 松手才执行：真机是 pointerdown 给反馈、pointerup 执行；本原型在 ink-app.js 里接
 *    这两个事件，没有指针事件的环境（测试/键盘）用「单击 = 按下+松手」的等价路径。
 *  - 手动全刷**不重新排版**：ADR-21 明确「省去重复绘制，直接对当前帧缓冲全刷」，
 *    所以这里只置 forceFull 标记，由宿主下一次提交时走整屏波形。
 *  - 强区/柔和区**同一轮扫描**同步呈现，因此 commitCount() 恒为 1；底层只接受单矩形
 *    送显时就取并集矩形一次送显，绝不拆成多次提交等三段。
 */
(function (global) {
  'use strict';

  var Ink = global.Ink;
  var W = Ink.W;
  var TY = Ink.TYPE, R_MAIN = Ink.R_MAIN, MARGIN = Ink.MARGIN;

  /* 圆钮：直径 92 px。TOUCH_MIN=56 是下限，92 在「够大 ≠ 笨重」之间。 */
  var R_BTN = 46;
  var BTN_GAP = 108;
  var N = 4;
  var KEYS = ['ble', 'full', 'lock', 'light'];
  var ICONS = ['bluetooth', 'refresh', 'lock', 'light'];

  /* 下拉抽屉：从屏幕顶边垂下来，只有下方两角是圆的。
   * 上一版是一个悬浮圆角卡片（四边圆角 + 2 px 黑描边），
   * 读起来像「弹窗」而不是「拉下来的一块板子」——
   * 形状本身要说明它是从上边缘拉出来的。 */
  var SHEET_H = 404;
  var SHEET_R = 32;
  var ROW_CY = 214;

  var BTNS = [];
  (function layout() {
    var total = N * R_BTN * 2 + (N - 1) * BTN_GAP;
    var x0 = (W - total) / 2;
    for (var i = 0; i < N; i++) {
      var cx = x0 + R_BTN + i * (R_BTN * 2 + BTN_GAP);
      BTNS.push({
        k: KEYS[i], i: i, cx: cx, cy: ROW_CY, r: R_BTN,
        x: cx - R_BTN, y: ROW_CY - R_BTN, w: R_BTN * 2, h: R_BTN * 2
      });
    }
  })();

  var CLOSE = { x: W - 32 - 48, y: 52, w: 44, h: 44 };
  var PANEL = {
    x: 0, y: 0, w: W, h: SHEET_H, radius: SHEET_R,
    buttons: BTNS, close: CLOSE, rowCy: ROW_CY
  };

  /* 只有下方两角圆角的路径：模拟「从顶边拉下来的一块板」。 */
  function sheetPath(ctx, x, y, w, h, r) {
    ctx.beginPath();
    ctx.moveTo(x, y);
    ctx.lineTo(x + w, y);
    ctx.lineTo(x + w, y + h - r);
    ctx.quadraticCurveTo(x + w, y + h, x + w - r, y + h);
    ctx.lineTo(x + r, y + h);
    ctx.quadraticCurveTo(x, y + h, x, y + h - r);
    ctx.closePath();
  }

  /* ---------- 小工具 ---------- */
  function sv(S, k, d) { var v = S[k]; return (v === undefined || v === null) ? d : v; }
  function inRect(x, y, r) { return !!r && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
  function curS() { return global.__INK__ ? global.__INK__.S : null; }

  /* 8×8 残影块覆盖数：core 只把阶段函数暴露给宿主，块换算在场景侧自己算，
   * 这样面板上的「块数」与固件侧 95×128 的分区表口径一致。 */
  function blocksOf(r) {
    var B = Ink.BLOCK;
    var x0 = Math.max(0, Math.floor(r.x / B));
    var y0 = Math.max(0, Math.floor(r.y / B));
    var x1 = Math.min(Ink.BW - 1, Math.floor((r.x + r.w - 1) / B));
    var y1 = Math.min(Ink.BH - 1, Math.floor((r.y + r.h - 1) / B));
    if (x1 < x0 || y1 < y0) { return 0; }
    return (x1 - x0 + 1) * (y1 - y0 + 1);
  }

  /* 并集矩形：底层只接受单矩形送显时用它一次送显，而不是把强弱区拆成多次提交。
   * core 若把 unionRect 暴露出来就优先复用，避免两份并集算法漂移。 */
  function unionLocal(a, b) {
    if (!a) { return b ? { x: b.x, y: b.y, w: b.w, h: b.h } : null; }
    if (!b) { return a; }
    var x0 = Math.min(a.x, b.x), y0 = Math.min(a.y, b.y);
    var x1 = Math.max(a.x + a.w, b.x + b.w), y1 = Math.max(a.y + a.h, b.y + b.h);
    return { x: x0, y: y0, w: x1 - x0, h: y1 - y0 };
  }
  function unionRect(a, b) { return (Ink.unionRect || unionLocal)(a, b); }

  /* 状态机容器：字段缺失时补默认值，避免 S.qp 还没集成时整个场景崩掉。 */
  function qpOf(S) {
    var q = S.qp;
    if (!q || typeof q !== 'object') { q = { open: false, pressed: -1, done: -1 }; S.qp = q; }
    if (q.open === undefined) { q.open = false; }
    if (q.pressed === undefined) { q.pressed = -1; }
    if (q.done === undefined) { q.done = -1; }
    return q;
  }

  /* ---------- ADR-21：分区刷新强度 ---------- */
  /* 语义名 → 强度。STRONG 走完整灰阶整理（封面/材质/图片/正文），
   * SOFT 保留内容灰阶、只向白擦除留白（状态栏/题头/分页栏/列表）。 */
  var KIND_STRENGTH = {
    cover: 'STRONG', material: 'STRONG', image: 'STRONG',
    text: 'STRONG', body: 'STRONG',
    status: 'SOFT', header: 'SOFT', pager: 'SOFT', list: 'SOFT', nav: 'SOFT', panel: 'SOFT'
  };

  function zonePlan(rects, kind) {
    var inten = KIND_STRENGTH[kind];
    if (!inten) { inten = (kind === 'soft' || kind === 'SOFT') ? 'SOFT' : 'STRONG'; }
    var out = [];
    var arr = rects || [];
    for (var i = 0; i < arr.length; i++) {
      var r = arr[i];
      if (!r || r.w <= 0 || r.h <= 0) { continue; }
      out.push({ rect: { x: r.x, y: r.y, w: r.w, h: r.h }, intensity: inten });
    }
    return out;
  }

  /* 强弱区在同一轮扫描里同步呈现：不存在「先强后半段柔」的三段式，故恒为 1。 */
  function commitCount() { return 1; }

  /* 最小脏矩形：一次状态变化只脏一个圆钮的包围盒（96×96），不整屏重绘。 */
  function dirtyRect(S) {
    var q = qpOf(S);
    var i = q.pressed;
    if (i < 0) { i = q.done; }
    if (i < 0 || i >= BTNS.length) { return null; }
    var b = BTNS[i];
    return { x: b.cx - b.r, y: b.cy - b.r, w: b.r * 2, h: b.r * 2 };
  }

  /* ---------- 动作 ---------- */
  /* 手动全刷：只打标记，不重排重绘 —— 省去重复绘制，直接对当前帧缓冲全刷。 */
  function manualFull(S) {
    S = S || curS();
    if (!S) { return false; }
    S.forceFull = true;
    S.manualFullAt = Date.now();
    return true;
  }

  function act(i, S, q) {
    var i2 = i | 0;
    if (i2 === 0) {
      /* 没有配对记录时不去连附近设备（ADR-22）；未连接也能立即关闭的语义保留。 */
      if (!sv(S, 'bleBonded', false) && !sv(S, 'bleConnected', false)) {
        q.hint = '未绑定翻页器 · 请先在设置里配对';
        return;
      }
      S.bleConnected = !sv(S, 'bleConnected', false);
      q.hint = S.bleConnected ? '蓝牙已开启' : '蓝牙已关闭';
    } else if (i2 === 1) {
      manualFull(S);
      q.hint = '手动全刷 · 清残影';
    } else if (i2 === 2) {
      q.open = false;
      /* 锁屏记住「锁屏前」的场景；从面板直接锁屏时沿用面板之下的场景。 */
      S.prevScene = S.scene === 'quick' ? sv(S, 'prevScene', 'home') : S.scene;
      S.go('standby');
    } else {
      /* 快捷档位同时给冷、暖两路：单按一次是「整体加减」，细调去前光页。 */
      var seq = [[0, 0], [25, 15], [55, 40], [100, 85]];
      var cur = +sv(S, 'blCold', 0) + '|' + (+sv(S, 'blWarm', 0));
      var at = -1;
      for (var si = 0; si < seq.length; si++) { if (seq[si][0] + '|' + seq[si][1] === cur) { at = si; } }
      var next = seq[(at + 1) % seq.length];
      S.blCold = next[0]; S.blWarm = next[1];
      q.hint = '前光 冷 ' + next[0] + '% · 暖 ' + next[1] + '%';
    }
  }

  function press(i, S) {
    S = S || curS();
    if (!S) { return false; }
    var q = qpOf(S);
    if (!q.open) { return false; }
    if (typeof i !== 'number' || i < 0 || i >= N) { return false; }
    q.pressed = i;
    q.done = -1;
    q.hint = '';
    return true;
  }

  function release(S) {
    S = S || curS();
    if (!S) { return false; }
    var q = qpOf(S);
    var i = q.pressed;
    if (i < 0) { return false; }
    q.done = i;
    q.pressed = -1;
    act(i, S, q);
    return true;
  }

  /* ---------- 绘制 ---------- */
  function labelOf(i, S) {
    if (i === 0) { return '蓝牙 ' + (sv(S, 'bleConnected', false) ? '开' : '关'); }
    if (i === 1) { return '全刷'; }
    if (i === 2) { return '锁屏'; }
    return '前光 ' + Math.round(((sv(S, 'blCold', 0) | 0) + (sv(S, 'blWarm', 0) | 0)) / 2) + '%';
  }

  function drawPanel(ctx, S, q) {
    var t = Ink.th();
    var P = PANEL;
    var G = Ink.GRAY;

    /* 板面用主题的 raised 层：日间 = 纸白，夜间 = G2（比页底 G0 亮一级）。
     * 上一版固定用 paper，夜间纸白值是 G1，与 G0 页底只差一级，板子直接 disappeared。 */
    var night = (t.raised !== t.paper);
    if (!night) {
      /* 日间的投影带：墨水瓶没有 alpha，「浮层」只能用相邻灰阶的窄带表达
       * （同书架隔板、首页卡片那套做法）。夜间页底已是 G0，画深色带无意义。 */
      Ink.fillRect(ctx, 0, P.h, W, 8, G[12]);
    }
    sheetPath(ctx, P.x, P.y, P.w, P.h, P.radius);
    ctx.fillStyle = Ink.rgb(t.raised);
    ctx.fill();
    Ink.zone('soft', { x: P.x, y: P.y, w: P.w, h: P.h });

    /* 拖手柄：一条 64×6 的胶囊，是「可下拉」的唯一视觉提示。 */
    Ink.fillPill(ctx, W / 2 - 32, 18, 64, 6, G[11]);

    Ink.text(ctx, '快捷面板', 32, 92, TY.subhead, t.ink, { weight: 600 });
    Ink.text(ctx, q.hint || '按下先反馈，松手才执行', 32, 122, TY.meta, t.ink3);

    var C = P.close;
    Ink.ring(ctx, C.x + C.w / 2, C.y + C.h / 2, C.w / 2 - 1, t.ink4, 1);
    Ink.icon(ctx, 'chevU', C.x + C.w / 2, C.y + C.h / 2, 22, t.ink2, 2);

    for (var i = 0; i < P.buttons.length; i++) {
      var b = P.buttons[i];
      var on = (i === 0 && !!sv(S, 'bleConnected', false)) || q.pressed === i;
      /* 与导航栏、设置分段同一套状态语汇：
       * 实心墨 = 已开启/按下，白面 + 发丝 = 可点但未激活。
       * 上一版未激活是灰色实心圆，四个并排是一排沉甸甸的灰饼。 */
      if (on) {
        Ink.fillCircle(ctx, b.cx, b.cy, b.r, t.accent);
      } else {
        Ink.fillCircle(ctx, b.cx, b.cy, b.r, t.paper);
        Ink.ring(ctx, b.cx, b.cy, b.r, t.ink4, 1);
      }
      /* 圆钮半径恒定：按下只换填充色，不改变直径（不是缩放动画）。 */
      Ink.icon(ctx, ICONS[i], b.cx, b.cy, 38, on ? t.on : t.ink2, 2);
      Ink.text(ctx, labelOf(i, S), b.cx, b.cy + b.r + 30, TY.micro,
        on ? t.ink : t.ink2, { align: 'center', weight: on ? 600 : 400 });
      Ink.zone('soft', b);
      if (q.done === i && q.pressed < 0) {
        Ink.ring(ctx, b.cx, b.cy, b.r + 5, t.ink3, 1);
      }
    }
  }

  /* 刷新分区统计：上一版是单独一张 332 px 的说明卡，占掉半屏、压过四个按钮。
   * 现在收成板底两行注记——信息还在，但不再和操作抢注意力。
   * 数字仍然来自当前帧登记的分区表（与真实绘制同源，不另编一套）。 */
  function drawMeta(ctx, S, q) {
    var t = Ink.th();
    var zs = Ink.zones ? Ink.zones() : [];
    var strong = [], soft = [];
    for (var i = 0; i < zs.length; i++) {
      var zr = { x: zs[i].x, y: zs[i].y, w: zs[i].w, h: zs[i].h };
      if (zs[i].kind === 'strong') { strong.push(zr); } else { soft.push(zr); }
    }
    var plan = zonePlan(strong, 'strong').concat(zonePlan(soft, 'soft'));
    var nStrong = 0, nSoft = 0, uni = null;
    for (var p = 0; p < plan.length; p++) {
      var n = blocksOf(plan[p].rect);
      if (plan[p].intensity === 'STRONG') { nStrong += n; } else { nSoft += n; }
      uni = unionRect(uni, plan[p].rect);
    }

    Ink.hline(ctx, 32, 318, W - 64, t.ink4, 1);

    /* 色标 + 数字排成一行，比上一版的两块色标列表省一半高度。 */
    Ink.fillRR(ctx, 32, 340, 12, 12, 6, t.accent);
    Ink.text(ctx, '强 ' + nStrong, 52, 351, TY.micro, t.ink2);
    Ink.fillRR(ctx, 132, 340, 12, 12, 6, t.ink4);
    Ink.text(ctx, '柔 ' + nSoft, 152, 351, TY.micro, t.ink2);
    Ink.text(ctx, '1 次送显' + (uni ? ' · 并集 ' + uni.w + '×' + uni.h : ''),
      W - 32, 351, TY.micro, t.ink3, { align: 'right' });

    /* 这一行刻意不随 pressed/done 变化：说明区若跟着状态改字，
     * 就破坏了「按下只脏一个圆钮」这条演示前提。 */
    var b0 = BTNS[0];
    Ink.text(ctx, '单钮脏区 ' + (b0.r * 2) + '×' + (b0.r * 2) + ' px · ' + blocksOf(b0) +
      ' 块，不整屏重绘', 32, 380, TY.micro, t.ink3);
  }

  function close(S) {
    var q = qpOf(S);
    q.open = false;
    q.pressed = -1;
    var back = sv(S, 'prevScene', 'home');
    if (back === 'quick') { back = 'home'; }
    S.go(back);
  }

  function tap(x, y, S) {
    var q = qpOf(S);
    if (!q.open) { close(S); return true; }
    if (inRect(x, y, PANEL.close)) { close(S); return true; }
    for (var i = 0; i < BTNS.length; i++) {
      if (inRect(x, y, BTNS[i])) {
        /* 无指针事件环境：一次点击等价于「按下 + 松手」，反馈与执行都不省。 */
        press(i, S);
        release(S);
        return true;
      }
    }
    var inPanel = inRect(x, y, PANEL);
    if (!inPanel) { close(S); return true; }
    return false;
  }

  var Quick = {
    title: '快捷面板', fullOnEnter: true,
    draw: function (ctx, S) {
      /* 浮层之下先把宿主页面画出来：面板关闭时才看得出「收起」回到了哪里。 */
      if (global.InkHome && global.InkHome.home) {
        try { global.InkHome.home.draw(ctx, S); } catch (e) { /* 首页缺失不该让面板白屏 */ }
      }
      var q = qpOf(S);
      /* 关闭态就是「没有面板」：不在页面残留任何提示字，否则会污染下层画面的像素。 */
      if (!q.open) { return; }
      drawPanel(ctx, S, q);
      drawMeta(ctx, S, q);
    },
    tap: tap,
    press: press,
    release: release,
    /* 宿主据此判断「当前是否处于按下未松手」，避免 tap 与 press/release 重复执行。 */
    pressed: function (S) { return qpOf(S).pressed >= 0; }
  };

  global.InkQuick = {
    quick: Quick, PANEL: PANEL,
    press: press, release: release, manualFull: manualFull,
    zonePlan: zonePlan, commitCount: commitCount, dirtyRect: dirtyRect
  };
})(window);