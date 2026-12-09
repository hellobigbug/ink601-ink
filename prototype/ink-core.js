/* ink-core.js —— 墨水屏核心：色板、形状语言、图标、残影预算（分区强度）、刷新调度、画布工具
 *
 * 为什么这样写：
 *  - 墨水屏没有彩色与动画，能表达「状态变了」的手段只有**刷新方式**：
 *    局刷 = 原地无闪更新；全刷 = 一次黑闪。原型必须把这个物理事实做成可交互的，
 *    否则设计评审会按 LCD 的直觉提「加个过渡动画」这类无法实现的建议。
 *  - 残影不是「翻到第 40 页就全刷」这么简单：纯文字翻页残影累积慢，
 *    图片/局部高亮累积快。原型用 ADR-04 的分区预算模型驱动刷新决策。
 *  - ADR-11 修订版把层级从「描边」改成「底色深浅」：描边在 16 灰阶上容易显脏且占刷新面积，
 *    底色分层在局刷下更稳。所以这里只有 7 个语义灰 token，形状只有 3 档圆角。
 *  - ADR-21 把「刷不刷」（ADR-04）再拆一层「刷多强」：强整理区（封面/材质/图片）走完整灰阶整理，
 *    柔和区（状态栏/题头/分页栏/设置列表）保留内容灰阶、只向白擦除留白。
 *    两者必须在**同一轮扫描**里一起出来，不能分三段等。
 */
(function (global) {
  'use strict';

  /* ---------- 设备度量（ADR-03） ---------- */
  var W = 758;          // 可视宽（也是帧缓冲行步进，单位像素）
  var H = 1024;         // 可视高
  var PHYS_H = 1032;    // 物理行数，多出的 8 行是驱动哑行
  var GRID = 8;         // 8 px 基准网格
  var MARGIN = 32;      // 页面边距
  var TOUCH_MIN = 56;   // 触控目标下限（6 英寸屏 ≈ 7 mm）

  /* ---------- 16 级灰阶色板（ADR-11 修订版，唯一允许的颜色来源） ---------- */
  var GRAY = [];
  for (var i = 0; i < 16; i++) { GRAY.push(i * 17); }
  var TOKEN = {
    ink: GRAY[0],      // G0  #000000 主文字 / 图标 / 强调
    ink2: GRAY[4],     // G4  #444444 次要文字 / 辅助说明
    /* G9 (#999) 在白纸上只有 2.85:1，14–16 px 的注记读不清。
     * 提到 G6 (#666)：白底 5.74:1，承托框 G13 上 4.23:1，
     * 仍然明显轻于 G4 的正文灰，层级靠亮度差而不是靠「淡到看不见」。 */
    ink3: GRAY[6],     // G6  #666666 三级文字 / 滑块轨道 / 禁用
    ink4: GRAY[11],    // G11 #BBBBBB 浅分隔 / 占位
    card: GRAY[12],    // G12 #CCCCCC 卡片 / 模块底 / 书架隔板
    surface: GRAY[13], // G13 #DDDDDD 页面底（不再是纯白）
    paper: GRAY[15]    // G15 #FFFFFF 卡片浮层 / 阅读正文底 / 票根
  };
  function g(level) { return GRAY[Math.max(0, Math.min(15, level | 0))]; }
  function rgb(v) { return 'rgb(' + v + ',' + v + ',' + v + ')'; }
  function invert(v) { return 255 - v; }
  /* 把任意灰度吸附回 16 级：面板是 4bpp，提交前必须量化。 */
  function quant(v) { return Math.max(0, Math.min(255, Math.round(v / 17) * 17)); }

  /* ---------- 字号阶（ADR-25） ----------
   * 只有 6 档，相邻档约 1.33 倍，任何文字都必须落在其中一档。
   * 上一版实际用到 14/15/16/17/18/20/22/24/26/30/32/34/44/48 共 14 种字号 ——
   * 只差 1~2 px 的相邻字号在 212 PPI 的墨水屏上分辨不出来，只会让层级读起来「糊」。 */
  var TYPE = {
    display: 48,   // 锁屏时钟（全界面唯一）
    title: 32,     // 页面标题 / 大数字
    subhead: 24,   // 卡片标题 / 章节名
    body: 18,      // 列表主标签 / 设置项名
    meta: 16,      // 次级说明 / 值 / 状态栏
    micro: 14      // 极小注记（只用于解释性文字，不承担导航）
  };
  /* 间距阶（8 px 网格；4 只用于发丝级内缩）。 */
  var SPACE = { xs: 4, s: 8, m: 16, l: 24, xl: 32 };
  /* 字距：只给「标题 / 时钟」这类少量文字用。中文正文加字距会散，禁止。 */
  var TRACK = { none: 0, title: 2, display: 3 };

  /* ---------- 形状语言（ADR-11 修订 2：四级圆角梯） ----------
   * 只有四级，且相邻两级约 1.6 倍：任何界面元素的圆角都必须落在这四级上。
   * 上一版 R_MAIN=64 在 758 px 宽的屏上接近 8.4%，大面板看起来「鼓成气泡」，
   * 且封面还是直角，同一屏里两种转角语言互相打架 —— 降到 32 并把封面纳入梯子。 */
  var R_LG = 32;        // 主容器：书架面板 / 设置容器 / 阅读菜单 / 锁屏票根 / 首页卡片
  var R_MD = 20;        // 内层卡片：目录行 / 说明卡 / 按钮 / 列表行
  var R_XS = 10;        // 书籍封面 / 缩略图 / 小色块（让「矩形物」也有同一套转角）
  var R_PILL = 9999;    // 胶囊：实际取 min(w,h)/2
  /* 旧名保留为别名：所有既有调用点自动跟随新尺度，不必逐处改。 */
  var R_MAIN = R_LG;
  var R_SMALL = R_MD;

  /* ---------- 夜间主题 ----------
   * 夜间不是「最后整屏反相」—— 那样局部反白的按钮会变成纸色块、层级全乱。
   * 这里用两套语义表让每个组件自己取前景/背景灰度，调用方不用逐个传参。 */
  var NIGHT = false;
  /* 日间用「白底 + 浅灰承托 + 黑点睛」：
   * 大面积（页面、面板、卡片）一律纸白，灰只用来承托（容器底色浅一档），
   * 黑只给真正要抢眼的东西（当前项、进度、标题）。
   * 上一版是反过来的——页底 G13，卡片靠「比页底白」浮起来，
   * 整屏读下来是「一张灰纸上面贴白块」，与电子书「白纸黑字」的直觉相反。 */
  /* accent = 深灰实心块（选中项 / 主按钮 / 进度填充）。
   * 纯黑只留给文字：整屏如果到处是 G0 实心块，目光会被这些块反复拽住，
   * 正文反而失去权重。深灰（G4）压得住版面，又不至于和字抢。 */
  var DAY = {
    page: TOKEN.paper, card: GRAY[14], paper: TOKEN.paper, raised: TOKEN.paper,
    /* frame = 比页底深一档的「承托框」（书架面板 / 首页两个分区框）。
     * 它要比 card 再深一级，白卡片压在它上面才有「嵌进去」的层级。 */
    frame: GRAY[13],
    ink: TOKEN.ink, ink2: TOKEN.ink2, ink3: TOKEN.ink3, ink4: TOKEN.ink4,
    accent: GRAY[4], on: TOKEN.paper,
    line: TOKEN.ink4
  };
  /* 夜间不是「把日间反过来」那么简单：黑底上所有暗色都会被吞掉。
   * 上一版 page G0 / card G2 / ink2 G11，容器和黑底只差两级灰，
   * 整屏读下来是一团黑，层级全靠字形硬撑。现在把三层同时抬亮：
   *   页底 G0 · 承托 G5 · 浮层 G2/G4，正文 G15，次级 G12，三级 G10，发丝 G6。 */
  var NIGHT_THEME = {
    page: TOKEN.ink, card: GRAY[6], paper: GRAY[2], raised: GRAY[4], frame: GRAY[4],
    ink: TOKEN.paper, ink2: GRAY[12], ink3: GRAY[10], ink4: GRAY[7],
    accent: GRAY[11], on: TOKEN.ink,
    line: GRAY[7]
  };
  function setNight(v) { NIGHT = !!v; }
  function th() { return NIGHT ? NIGHT_THEME : DAY; }
  function fg() { return th().ink; }
  function bg() { return th().page; }

  /* ---------- 残影预算模型（ADR-04 + ADR-21 分区强度） ---------- */
  var BLOCK = 8;
  var BW = Math.ceil(W / BLOCK);   // 95
  var BH = Math.ceil(H / BLOCK);   // 128
  var G_FULL = 96;                 // 脏区 max G ≥ 96 → 区域全刷
  var G_MEAN = 48;                 // 脏区 mean G ≥ 48 → 区域全刷
  var N_FULL = 64;                 // 距上次整屏全刷 ≥ 64 页 → 整屏全刷
  var K_TEMP_BASE = 10;            // k_temp 基准 1.0（十分之一）
  var K_TEMP_COLD = 15;            // 低温 ×1.5
  /* 分区强度权重：强整理区按 1.0 累积；柔和区按 0.5 累积。
   * 柔和区每次只走「保留灰阶 + 向白擦除」的波形，向白擦除那部分不额外加罚，
   * 所以残影涨得慢 —— 这正是「不该闪的地方不闪」能成立的原因。 */
  var W_STRONG = 10;
  var W_SOFT = 5;

  function ghostCreate() {
    return { score: new Uint8Array(BW * BH), pagesSinceFull: 0, tempC: 24 };
  }
  function kTempX10(tempC) {
    /* 低温残影更重：< 5 °C 时累积系数 ×1.5。 */
    return tempC < 5 ? K_TEMP_COLD : K_TEMP_BASE;
  }
  function ghostResetAll(gh) {
    gh.score.fill(0);
    gh.pagesSinceFull = 0;
  }
  function blockRange(r) {
    return {
      x0: Math.max(0, Math.floor(r.x / BLOCK)),
      y0: Math.max(0, Math.floor(r.y / BLOCK)),
      x1: Math.min(BW - 1, Math.floor((r.x + r.w - 1) / BLOCK)),
      y1: Math.min(BH - 1, Math.floor((r.y + r.h - 1) / BLOCK))
    };
  }
  function ghostResetRegion(gh, r) {
    var q = blockRange(r);
    for (var by = q.y0; by <= q.y1; by++) {
      for (var bx = q.x0; bx <= q.x1; bx++) { gh.score[by * BW + bx] = 0; }
    }
  }
  /* 累积：deltaOf(px,py) 返回该像素的 |灰度变化|（0..255），按块取均值后乘温度系数。
   * 之所以用「块均值」而不是逐像素：残影是物理上连片出现的现象，
   * 8×8 粒度足够描述，又把元数据压到 12 KB。 */
  function ghostAccumulate(gh, r, deltaOf, weightX10) {
    var q = blockRange(r);
    var k = kTempX10(gh.tempC);
    var wgt = (weightX10 === undefined ? W_STRONG : weightX10);
    for (var by = q.y0; by <= q.y1; by++) {
      for (var bx = q.x0; bx <= q.x1; bx++) {
        var sum = 0, n = 0;
        for (var py = by * BLOCK; py < by * BLOCK + BLOCK; py++) {
          for (var px = bx * BLOCK; px < bx * BLOCK + BLOCK; px++) {
            if (px >= W || py >= H) { continue; }
            sum += deltaOf(px, py); n++;
          }
        }
        if (!n) { continue; }
        var d = Math.round((sum / n) * k * wgt / 100);
        var idx = by * BW + bx;
        var v = gh.score[idx] + d;
        gh.score[idx] = v > 255 ? 255 : v;
      }
    }
  }
  function ghostStats(gh, r) {
    var q = blockRange(r);
    var max = 0, sum = 0, cnt = 0;
    for (var by = q.y0; by <= q.y1; by++) {
      for (var bx = q.x0; bx <= q.x1; bx++) {
        var v = gh.score[by * BW + bx];
        if (v > max) { max = v; }
        sum += v; cnt++;
      }
    }
    return { max: max, mean: cnt ? Math.round(sum / cnt) : 0, blocks: cnt };
  }
  /* 决策：按 ADR-04 优先级返回刷新方式。 */
  function ghostDecide(gh, dirty, forceFull) {
    if (forceFull) { return 'FULL'; }
    var s = ghostStats(gh, dirty);
    if (s.max >= G_FULL || s.mean >= G_MEAN) { return 'REGION_FULL'; }
    if (gh.pagesSinceFull >= N_FULL) { return 'FULL'; }
    return 'PARTIAL';
  }

  /* ---------- 分区登记（ADR-21） ----------
   * 场景在绘制时把「这块是强整理区 / 柔和区」登记下来，渲染循环据此决定
   * 残影权重、区域全刷范围，以及 HUD 上的分区统计。 */
  var ZONES = [];
  function zoneReset() { ZONES.length = 0; }
  function zone(kind, r) {
    if (!r || r.w <= 0 || r.h <= 0) { return; }
    ZONES.push({ kind: kind === 'soft' ? 'soft' : 'strong', x: r.x, y: r.y, w: r.w, h: r.h });
  }
  function zones() { return ZONES; }
  function unionRect(a, b) {
    if (!a) { return b ? { x: b.x, y: b.y, w: b.w, h: b.h } : null; }
    if (!b) { return a; }
    var x0 = Math.min(a.x, b.x), y0 = Math.min(a.y, b.y);
    var x1 = Math.max(a.x + a.w, b.x + b.w), y1 = Math.max(a.y + a.h, b.y + b.h);
    return { x: x0, y: y0, w: x1 - x0, h: y1 - y0 };
  }
  function zoneUnion(kind) {
    var out = null;
    for (var i = 0; i < ZONES.length; i++) {
      if (ZONES[i].kind === kind) { out = unionRect(out, ZONES[i]); }
    }
    return out;
  }
  /* 分区决策：强区可以要求区域全刷（完整灰阶整理），柔和区永远只走局刷；
   * 但两者在**同一轮扫描**里一起呈现 —— 返回值里 strong/soft 两个矩形只是
   * 用来说明「这一轮里谁被整理、谁被保留」，不是两个先后步骤。 */
  function ghostDecideZoned(gh, forceFull) {
    var strong = zoneUnion('strong'), soft = zoneUnion('soft');
    var all = unionRect(strong, soft) || { x: 0, y: 0, w: W, h: H };
    var ss = strong ? ghostStats(gh, strong) : { max: 0, mean: 0, blocks: 0 };
    var fs = soft ? ghostStats(gh, soft) : { max: 0, mean: 0, blocks: 0 };
    var mode = 'PARTIAL';
    if (forceFull) { mode = 'FULL'; }
    else if (ss.max >= G_FULL || ss.mean >= G_MEAN) { mode = 'REGION_FULL'; }
    else if (gh.pagesSinceFull >= N_FULL) { mode = 'FULL'; }
    return {
      mode: mode, all: all, strong: strong, soft: soft,
      strongStats: ss, softStats: fs, scans: 1
    };
  }

  /* ---------- 画布工具 ---------- */
  function makeCanvas(w, h) {
    var c = document.createElement('canvas');
    c.width = w; c.height = h;
    return c;
  }
  function setGray(ctx, v) { ctx.fillStyle = rgb(v); }
  function fillRect(ctx, x, y, w, h, v) {
    setGray(ctx, v); ctx.fillRect(Math.round(x), Math.round(y), Math.round(w), Math.round(h));
  }
  function strokeRect(ctx, x, y, w, h, v, lw) {
    ctx.strokeStyle = rgb(v); ctx.lineWidth = lw || 1;
    ctx.strokeRect(Math.round(x) + 0.5, Math.round(y) + 0.5, Math.round(w) - 1, Math.round(h) - 1);
  }
  function hline(ctx, x, y, w, v, lw) {
    ctx.strokeStyle = rgb(v); ctx.lineWidth = lw || 1;
    ctx.beginPath(); ctx.moveTo(x, Math.round(y) + 0.5); ctx.lineTo(x + w, Math.round(y) + 0.5); ctx.stroke();
  }
  function vline(ctx, x, y, h, v, lw) {
    ctx.strokeStyle = rgb(v); ctx.lineWidth = lw || 1;
    ctx.beginPath(); ctx.moveTo(Math.round(x) + 0.5, y); ctx.lineTo(Math.round(x) + 0.5, y + h); ctx.stroke();
  }
  /* 圆角矩形路径：自己拼而不是用 ctx.roundRect，因为固件侧的形状语言只有
   * 「主卡片 64 / 小卡片 24 / 胶囊」三档，必须在任何 canvas 实现上表现一致。 */
  function rrPath(ctx, x, y, w, h, r) {
    r = Math.max(0, Math.min(r, w / 2, h / 2));
    ctx.beginPath();
    if (r <= 0.01) { ctx.rect(x, y, w, h); return; }
    var HP = Math.PI / 2;
    ctx.moveTo(x + r, y);
    ctx.lineTo(x + w - r, y);
    ctx.arc(x + w - r, y + r, r, -HP, 0);
    ctx.lineTo(x + w, y + h - r);
    ctx.arc(x + w - r, y + h - r, r, 0, HP);
    ctx.lineTo(x + r, y + h);
    ctx.arc(x + r, y + h - r, r, HP, 2 * HP);
    ctx.lineTo(x, y + r);
    ctx.arc(x + r, y + r, r, 2 * HP, 3 * HP);
    ctx.closePath();
  }
  function fillRR(ctx, x, y, w, h, r, v) {
    setGray(ctx, v); rrPath(ctx, x, y, w, h, r); ctx.fill();
  }
  function strokeRR(ctx, x, y, w, h, r, v, lw) {
    var o = (lw || 1) % 2 === 1 ? 0.5 : 0;
    ctx.strokeStyle = rgb(v); ctx.lineWidth = lw || 1;
    rrPath(ctx, x + o, y + o, w - o * 2, h - o * 2, r);
    ctx.stroke();
  }
  function clipRR(ctx, x, y, w, h, r) { rrPath(ctx, x, y, w, h, r); ctx.clip(); }
  function pillR(w, h) { return Math.min(w, h) / 2; }
  function fillPill(ctx, x, y, w, h, v) { fillRR(ctx, x, y, w, h, pillR(w, h), v); }
  function strokePill(ctx, x, y, w, h, v, lw) { strokeRR(ctx, x, y, w, h, pillR(w, h), v, lw); }
  function fillCircle(ctx, cx, cy, r, v) {
    setGray(ctx, v); ctx.beginPath(); ctx.arc(cx, cy, r, 0, Math.PI * 2); ctx.fill();
  }
  function ring(ctx, cx, cy, r, v, lw) {
    ctx.strokeStyle = rgb(v); ctx.lineWidth = lw || 2;
    ctx.beginPath(); ctx.arc(cx, cy, r, 0, Math.PI * 2); ctx.stroke();
  }
  function arcRing(ctx, cx, cy, r, a0, a1, v, lw) {
    ctx.strokeStyle = rgb(v); ctx.lineWidth = lw || 2; ctx.lineCap = 'butt';
    ctx.beginPath(); ctx.arc(cx, cy, r, a0, a1); ctx.stroke();
  }
  /* 虚线：不用 setLineDash，手工分段。
   * 原因：票根的「已读粗实线 / 未读虚线」对比是设计白名单里的关键语义，
   * 手工分段能保证任何 canvas 实现上段长完全一致（墨水屏上虚线最容易糊成灰条）。 */
  function dashH(ctx, x, y, w, v, lw, on, off) {
    on = on || 8; off = off || 6; lw = lw || 2;
    var t = Math.round(y - lw / 2);
    for (var cx = 0; cx < w; cx += on + off) {
      var seg = Math.min(on, w - cx);
      if (seg > 0) { fillRect(ctx, x + cx, t, seg, lw, v); }
    }
  }
  function dashV(ctx, x, y, h, v, lw, on, off) {
    on = on || 8; off = off || 6; lw = lw || 2;
    var l = Math.round(x - lw / 2);
    for (var cy = 0; cy < h; cy += on + off) {
      var seg = Math.min(on, h - cy);
      if (seg > 0) { fillRect(ctx, l, y + cy, lw, seg, v); }
    }
  }

  /* ---------- 灰度投影 / 斑驳 / 模糊（只许用在封面与隔板） ----------
   * 不用 globalAlpha：alpha 混合会产生任意灰度，虽然提交时会量化回 4bpp，
   * 但原型里我们希望「画出来的就是 16 级灰之一」，所以投影用不透明色阶插值。 */
  function softShadow(ctx, x, y, w, h, r, baseV, shadowV, spread, steps) {
    spread = spread || 10; steps = steps || 4;
    for (var i = steps; i >= 1; i--) {
      var k = i / steps;
      var grow = Math.round(spread * k);
      var v = quant(baseV + (shadowV - baseV) * (0.16 * k));
      fillRR(ctx, x - grow, y - grow + Math.round(spread * 0.5), w + grow * 2, h + grow * 2,
        r + grow, v);
    }
  }
  /* 斑驳灰：确定性伪随机小方块，用来表现「磨砂漫反射」与锁屏的全局模糊底。 */
  function hash2(x, y, seed) {
    var n = (x * 374761393 + y * 668265263 + (seed || 0) * 2147483647) | 0;
    n = (n ^ (n >>> 13)) * 1274126177 | 0;
    return ((n ^ (n >>> 16)) >>> 0) / 4294967295;
  }
  function mottle(ctx, x, y, w, h, baseV, amp, cell, seed) {
    cell = cell || 8;
    for (var cy = 0; cy < h; cy += cell) {
      for (var cx = 0; cx < w; cx += cell) {
        var r = hash2(cx / cell, cy / cell, seed || 1);
        fillRect(ctx, x + cx, y + cy, Math.min(cell, w - cx), Math.min(cell, h - cy),
          quant(baseV + (r - 0.5) * 2 * amp));
      }
    }
  }
  /* 模糊：优先 CSS filter；降级为「缩小再放大」（双线性插值）；再降级为斑驳灰。
   * 三条路径都不调用 getImageData，避免把整屏像素搬进 JS。 */
  function blurRegion(ctx, x, y, w, h, radius) {
    if (w <= 2 || h <= 2) { return false; }
    var src = ctx.canvas;
    if (src && typeof ctx.filter === 'string') {
      var keep = ctx.filter;
      try {
        ctx.filter = 'blur(' + radius + 'px)';
        ctx.drawImage(src, x, y, w, h, x, y, w, h);
        return true;
      } catch (e) { /* 落回降级路径 */ } finally { ctx.filter = keep; }
    }
    if (!src) { return false; }
    try {
      var k = Math.max(2, Math.round(radius * 2));
      var sw = Math.max(2, Math.round(w / k)), sh = Math.max(2, Math.round(h / k));
      var tmp = makeCanvas(sw, sh);
      var tctx = tmp.getContext('2d');
      tctx.imageSmoothingEnabled = true;
      tctx.drawImage(src, x, y, w, h, 0, 0, sw, sh);
      ctx.imageSmoothingEnabled = true;
      ctx.drawImage(tmp, 0, 0, sw, sh, x, y, w, h);
      return true;
    } catch (e2) { /* 桩 canvas：不画也不报错 */ }
    return false;
  }

  /* ---------- 文本 ---------- */
  function FONT_STACK(family) {
    var cn = '"PingFang SC","Microsoft YaHei","Noto Sans CJK SC","Source Han Sans SC",sans-serif';
    if (family === 'serif') {
      return '"Songti SC","SimSun","Noto Serif CJK SC","Source Han Serif SC",serif';
    }
    if (family === 'kai') {
      return '"Kaiti SC","KaiTi","STKaiti",' + cn;
    }
    return cn;
  }
  function measure(ctx, s, size, opt) {
    opt = opt || {};
    ctx.font = (opt.weight || 400) + ' ' + size + 'px ' + FONT_STACK(opt.family);
    return ctx.measureText(s).width;
  }

  /* 1-bit 文本：先在离屏画布上按灰度渲染，再把 alpha 阈值化成 0/255，
   * 结果按「文本+字号+字重+族+灰度」缓存。之所以不直接 fillText：
   * 抗锯齿在 16 灰阶上会给出 15 个过渡级，小字号会显脏；
   * 而设置面板文字必须始终 1-bit 清晰（ADR-20），不能被正文抗锯齿开关带偏。 */
  var bitCache = {};
  var bitCount = 0;
  var measureCtx = null;
  function bitSprite(s, size, weight, family, v) {
    var key = s + '|' + size + '|' + weight + '|' + family + '|' + v;
    var hit = bitCache[key];
    if (hit) { return hit; }
    if (!measureCtx) { measureCtx = makeCanvas(8, 8).getContext('2d'); }
    var font = weight + ' ' + size + 'px ' + FONT_STACK(family);
    measureCtx.font = font;
    var tw = Math.ceil(measureCtx.measureText(s).width);
    var pad = Math.ceil(size * 0.35) + 4;
    var cw = tw + pad * 2, ch = Math.ceil(size * 1.7) + pad * 2;
    var base = pad + Math.round(size * 1.15);
    var out = { canvas: null, pad: pad, base: base, w: tw, ok: false };
    try {
      var c = makeCanvas(cw, ch);
      var cx = c.getContext('2d');
      cx.font = font; cx.textBaseline = 'alphabetic'; cx.textAlign = 'left';
      cx.fillStyle = '#000';
      cx.fillText(s, pad, base);
      var img = cx.getImageData(0, 0, cw, ch);
      var d = img.data;
      for (var p = 0; p < d.length; p += 4) {
        var on = d[p + 3] >= 128 ? 255 : 0;
        d[p] = v; d[p + 1] = v; d[p + 2] = v; d[p + 3] = on;
      }
      cx.putImageData(img, 0, 0);
      out.canvas = c; out.ok = true;
    } catch (e) { out.ok = false; }
    bitCache[key] = out;
    if (++bitCount > 400) { bitCache = {}; bitCount = 0; }
    return out;
  }
  var UI_1BIT = false;
  function setUi1Bit(v) { UI_1BIT = !!v; }
  function ui1Bit() { return UI_1BIT; }
  function text(ctx, s, x, y, size, v, opt) {
    opt = opt || {};
    var weight = opt.weight || 400;
    var family = opt.family;
    var col = v === undefined ? TOKEN.ink : v;
    var bit = opt.bit !== undefined ? !!opt.bit : UI_1BIT;
    var align = opt.align || 'left';
    if (bit) {
      var sp = bitSprite(s, size, weight, family, col);
      if (sp.ok) {
        var dx = align === 'center' ? x - sp.w / 2 : (align === 'right' ? x - sp.w : x);
        ctx.drawImage(sp.canvas, Math.round(dx - sp.pad), Math.round(y - sp.base));
        return sp.w;
      }
    }
    ctx.font = weight + ' ' + size + 'px ' + FONT_STACK(family);
    ctx.textBaseline = opt.baseline || 'alphabetic';
    setGray(ctx, col);
    /* 字距（tracking）：逐字排版。只在标题 / 时钟上开，
     * 目的是让 32 px 的中文标题在小屏上「松一口气」，同时保持左基线精确对齐。 */
    var tk = opt.track || 0;
    if (tk) {
      var chars = String(s).split(''), ws = [], total = 0, i;
      for (i = 0; i < chars.length; i++) {
        ws.push(ctx.measureText(chars[i]).width);
        total += ws[i];
      }
      total += tk * (chars.length - 1);
      var sx = align === 'center' ? x - total / 2 : (align === 'right' ? x - total : x);
      ctx.textAlign = 'left';
      for (i = 0; i < chars.length; i++) {
        ctx.fillText(chars[i], sx, y);
        sx += ws[i] + tk;
      }
      return total;
    }
    ctx.textAlign = align;
    ctx.fillText(s, x, y);
    return ctx.measureText(s).width;
  }
  /* 文本截断到给定像素宽度，尾部加省略号。书名超长是常态，不能靠换行硬撑。 */
  function fitText(ctx, s, maxW, size, family, weight) {
    ctx.font = (weight || 400) + ' ' + size + 'px ' + FONT_STACK(family);
    if (ctx.measureText(s).width <= maxW) { return s; }
    var ell = '…';
    var lo = 0, hi = s.length;
    while (lo < hi) {
      var mid = Math.ceil((lo + hi) / 2);
      if (ctx.measureText(s.slice(0, mid) + ell).width <= maxW) { lo = mid; } else { hi = mid - 1; }
    }
    return s.slice(0, lo) + ell;
  }
  function invertCanvas(ctx, w, h) {
    var img = ctx.getImageData(0, 0, w, h);
    var d = img.data;
    for (var p = 0; p < d.length; p += 4) {
      d[p] = 255 - d[p]; d[p + 1] = 255 - d[p + 1]; d[p + 2] = 255 - d[p + 2];
    }
    ctx.putImageData(img, 0, 0);
  }

  /* ---------- 图标（线性为主，线宽 2 px，24 / 32 两档网格） ---------- */
  var ICONS = {
    /* 导航四件套统一规格：可视框约 ±0.85 h、同一线宽、同样的重心高度。
     * 上一版的问题不是画错，而是「四个图标的视觉重量不一致」——
     * 书架是三条竖线（太密）、设置是三条轨加三个滑块（太碎），
     * 22 px 下都会糊成一片灰，四个摆在一起自然显得糙。 */
    home: function (c, s) {
      var h = s / 2;
      /* 屋顶与屋身在檐口处分段：连续画会让人字形顶点和墙线糊在一起。 */
      c.moveTo(-h * 0.88, -h * 0.04);
      c.lineTo(0, -h * 0.84);
      c.lineTo(h * 0.88, -h * 0.04);
      c.moveTo(-h * 0.64, -h * 0.16);
      c.lineTo(-h * 0.64, h * 0.74);
      c.lineTo(h * 0.64, h * 0.74);
      c.lineTo(h * 0.64, -h * 0.16);
    },
    library: function (c, s) {
      var h = s / 2;
      /* 摊开的书：两页用二次曲线画出「书页下垂」的弧，
       * 直线拼两页会读成立方体（上一版的教训），
       * 弧线在 24 px 下是唯一还能保住「纸」这个感觉的画法。 */
      c.moveTo(0, -h * 0.62);
      c.quadraticCurveTo(-h * 0.45, -h * 0.80, -h * 0.88, -h * 0.58);
      c.lineTo(-h * 0.88, h * 0.56);
      c.quadraticCurveTo(-h * 0.45, h * 0.36, 0, h * 0.58);
      c.moveTo(0, -h * 0.62);
      c.quadraticCurveTo(h * 0.45, -h * 0.80, h * 0.88, -h * 0.58);
      c.lineTo(h * 0.88, h * 0.56);
      c.quadraticCurveTo(h * 0.45, h * 0.36, 0, h * 0.58);
      /* 书脊 */
      c.moveTo(0, -h * 0.62);
      c.lineTo(0, h * 0.58);
    },
    files: function (c, s) {
      var h = s / 2;
      /* 折角文档：外轮廓 + 折角 + 两条内容线。
       * 折角是「文件」这个词最省笔画的识别符，比文件夹的标签页清楚。 */
      c.moveTo(-h * 0.56, -h * 0.84);
      c.lineTo(h * 0.10, -h * 0.84);
      c.lineTo(h * 0.56, -h * 0.38);
      c.lineTo(h * 0.56, h * 0.84);
      c.lineTo(-h * 0.56, h * 0.84);
      c.closePath();
      c.moveTo(h * 0.10, -h * 0.84);
      c.lineTo(h * 0.10, -h * 0.38);
      c.lineTo(h * 0.56, -h * 0.38);
      c.moveTo(-h * 0.28, h * 0.16);
      c.lineTo(h * 0.28, h * 0.16);
      c.moveTo(-h * 0.28, h * 0.50);
      c.lineTo(h * 0.28, h * 0.50);
    },
    settings: function (c, s) {
      var h = s / 2;
      /* 两条轨 + 两个滑块（上一版三条轨三滑块，22 px 下是一团碎线）。
       * 轨在滑块处断开，滑块是空心圆环而不是实心点：
       * 与其余三个图标的「线」语汇保持一致，不引入实心块。 */
      var y1 = -h * 0.30, y2 = h * 0.30, r = h * 0.17;
      var k1 = -h * 0.22, k2 = h * 0.30;
      c.moveTo(-h * 0.85, y1); c.lineTo(k1 - r, y1);
      c.moveTo(k1 + r, y1); c.lineTo(h * 0.85, y1);
      c.moveTo(k1 + r, y1);
      c.arc(k1, y1, r, 0, Math.PI * 2);
      c.moveTo(-h * 0.85, y2); c.lineTo(k2 - r, y2);
      c.moveTo(k2 + r, y2); c.lineTo(h * 0.85, y2);
      c.moveTo(k2 + r, y2);
      c.arc(k2, y2, r, 0, Math.PI * 2);
    },
    toc: function (c, s) {
      var h = s / 2;
      for (var i = -1; i <= 1; i++) {
        var y = i * h * 0.5;
        c.moveTo(-h * 0.35, y); c.lineTo(h * 0.8, y);
        c.moveTo(-h * 0.8, y - 0.01); c.lineTo(-h * 0.68, y - 0.01);
      }
    },
    bookmark: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.5, -h * 0.75); c.lineTo(h * 0.5, -h * 0.75); c.lineTo(h * 0.5, h * 0.78);
      c.lineTo(0, h * 0.35); c.lineTo(-h * 0.5, h * 0.78); c.closePath();
    },
    bookmarkPlus: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.55, -h * 0.78); c.lineTo(h * 0.55, -h * 0.78); c.lineTo(h * 0.55, h * 0.8);
      c.lineTo(0, h * 0.38); c.lineTo(-h * 0.55, h * 0.8); c.closePath();
      c.moveTo(-h * 0.25, -h * 0.25); c.lineTo(h * 0.25, -h * 0.25);
      c.moveTo(0, -h * 0.5); c.lineTo(0, 0);
    },
    search: function (c, s) {
      var h = s / 2, r = h * 0.52, a = Math.PI * 0.25;
      var ax = -h * 0.12 + Math.cos(a) * r, ay = -h * 0.12 + Math.sin(a) * r;
      c.moveTo(ax, ay);
      c.arc(-h * 0.12, -h * 0.12, r, a, a + Math.PI * 2);
      c.moveTo(ax, ay); c.lineTo(h * 0.85, h * 0.85);
    },
    check: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.65, 0); c.lineTo(-h * 0.15, h * 0.5); c.lineTo(h * 0.7, -h * 0.5);
    },
    chevL: function (c, s) {
      var h = s / 2;
      c.moveTo(h * 0.3, -h * 0.65); c.lineTo(-h * 0.35, 0); c.lineTo(h * 0.3, h * 0.65);
    },
    chevR: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.3, -h * 0.65); c.lineTo(h * 0.35, 0); c.lineTo(-h * 0.3, h * 0.65);
    },
    chevU: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.65, h * 0.3); c.lineTo(0, -h * 0.35); c.lineTo(h * 0.65, h * 0.3);
    },
    chevD: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.65, -h * 0.3); c.lineTo(0, h * 0.35); c.lineTo(h * 0.65, -h * 0.3);
    },
    bluetooth: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.45, -h * 0.45); c.lineTo(h * 0.45, h * 0.45); c.lineTo(0, h * 0.85);
      c.lineTo(0, -h * 0.85); c.lineTo(h * 0.45, -h * 0.45); c.lineTo(-h * 0.45, h * 0.45);
    },
    refresh: function (c, s) {
      var h = s / 2;
      c.arc(0, 0, h * 0.68, -Math.PI * 0.15, Math.PI * 1.25);
      c.moveTo(h * 0.68, -h * 0.32); c.lineTo(h * 0.68, -h * 0.02); c.lineTo(h * 0.36, -h * 0.16);
      c.moveTo(-h * 0.2, h * 0.72);
      c.arc(0, 0, h * 0.68, Math.PI * 0.85, Math.PI * 2.25);
      c.moveTo(-h * 0.68, h * 0.32); c.lineTo(-h * 0.68, h * 0.02); c.lineTo(-h * 0.36, h * 0.16);
    },
    lock: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.62, -h * 0.05); c.lineTo(h * 0.62, -h * 0.05); c.lineTo(h * 0.62, h * 0.78);
      c.lineTo(-h * 0.62, h * 0.78); c.closePath();
      c.moveTo(-h * 0.38, -h * 0.05); c.lineTo(-h * 0.38, -h * 0.42);
      c.arc(0, -h * 0.42, h * 0.38, Math.PI, 0);
      c.lineTo(h * 0.38, -h * 0.05);
    },
    light: function (c, s) {
      var h = s / 2;
      c.moveTo(h * 0.34, 0);
      c.arc(0, 0, h * 0.34, 0, Math.PI * 2);
      for (var i = 0; i < 8; i++) {
        var a = i * Math.PI / 4;
        c.moveTo(Math.cos(a) * h * 0.55, Math.sin(a) * h * 0.55);
        c.lineTo(Math.cos(a) * h * 0.85, Math.sin(a) * h * 0.85);
      }
    },
    plus: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.6, 0); c.lineTo(h * 0.6, 0);
      c.moveTo(0, -h * 0.6); c.lineTo(0, h * 0.6);
    },
    minus: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.6, 0); c.lineTo(h * 0.6, 0);
    },
    x: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.55, -h * 0.55); c.lineTo(h * 0.55, h * 0.55);
      c.moveTo(h * 0.55, -h * 0.55); c.lineTo(-h * 0.55, h * 0.55);
    },
    more: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.5, 0); c.lineTo(-h * 0.44, 0);
      c.moveTo(-0.06, 0); c.lineTo(0.06, 0);
      c.moveTo(h * 0.44, 0); c.lineTo(h * 0.5, 0);
    },
    trash: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.75, -h * 0.45); c.lineTo(h * 0.75, -h * 0.45);
      c.moveTo(-h * 0.25, -h * 0.45); c.lineTo(-h * 0.15, -h * 0.75); c.lineTo(h * 0.15, -h * 0.75);
      c.lineTo(h * 0.25, -h * 0.45);
      c.moveTo(-h * 0.55, -h * 0.45); c.lineTo(-h * 0.45, h * 0.75); c.lineTo(h * 0.45, h * 0.75);
      c.lineTo(h * 0.55, -h * 0.45);
    },
    swap: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.75, -h * 0.3); c.lineTo(h * 0.6, -h * 0.3);
      c.moveTo(h * 0.3, -h * 0.6); c.lineTo(h * 0.6, -h * 0.3); c.lineTo(h * 0.3, 0);
      c.moveTo(h * 0.75, h * 0.3); c.lineTo(-h * 0.6, h * 0.3);
      c.moveTo(-h * 0.3, 0); c.lineTo(-h * 0.6, h * 0.3); c.lineTo(-h * 0.3, h * 0.6);
    },
    clock: function (c, s) {
      var h = s / 2;
      c.moveTo(h * 0.78, 0);
      c.arc(0, 0, h * 0.78, 0, Math.PI * 2);
      c.moveTo(0, -h * 0.45); c.lineTo(0, 0); c.lineTo(h * 0.32, h * 0.2);
    },
    image: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.78, -h * 0.62); c.lineTo(h * 0.78, -h * 0.62); c.lineTo(h * 0.78, h * 0.62);
      c.lineTo(-h * 0.78, h * 0.62); c.closePath();
      c.moveTo(-h * 0.78, h * 0.4); c.lineTo(-h * 0.2, -h * 0.1); c.lineTo(h * 0.15, h * 0.25);
      c.lineTo(h * 0.38, 0); c.lineTo(h * 0.78, h * 0.35);
    },
    typo: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.7, h * 0.7); c.lineTo(-h * 0.15, -h * 0.7); c.lineTo(h * 0.4, h * 0.7);
      c.moveTo(-h * 0.48, h * 0.2); c.lineTo(h * 0.18, h * 0.2);
      c.moveTo(h * 0.62, -h * 0.2); c.lineTo(h * 0.62, h * 0.7);
    },
    target: function (c, s) {
      var h = s / 2;
      c.moveTo(h * 0.8, 0);
      c.arc(0, 0, h * 0.8, 0, Math.PI * 2);
      c.moveTo(h * 0.42, 0);
      c.arc(0, 0, h * 0.42, 0, Math.PI * 2);
    },
    bars: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.7, h * 0.7); c.lineTo(-h * 0.7, 0);
      c.moveTo(-h * 0.2, h * 0.7); c.lineTo(-h * 0.2, -h * 0.5);
      c.moveTo(h * 0.3, h * 0.7); c.lineTo(h * 0.3, h * 0.2);
      c.moveTo(h * 0.8, h * 0.7); c.lineTo(h * 0.8, -h * 0.7);
    },
    page: function (c, s) {
      var h = s / 2;
      c.moveTo(-h * 0.6, -h * 0.78); c.lineTo(h * 0.25, -h * 0.78); c.lineTo(h * 0.6, -h * 0.42);
      c.lineTo(h * 0.6, h * 0.78); c.lineTo(-h * 0.6, h * 0.78); c.closePath();
      c.moveTo(h * 0.25, -h * 0.78); c.lineTo(h * 0.25, -h * 0.42); c.lineTo(h * 0.6, -h * 0.42);
    },
    star: function (c, s) {
      var h = s / 2, pts = [];
      for (var i = 0; i < 10; i++) {
        var r = i % 2 === 0 ? h * 0.82 : h * 0.36;
        var a = -Math.PI / 2 + i * Math.PI / 5;
        pts.push([Math.cos(a) * r, Math.sin(a) * r]);
      }
      c.moveTo(pts[0][0], pts[0][1]);
      for (var k = 1; k < pts.length; k++) { c.lineTo(pts[k][0], pts[k][1]); }
      c.closePath();
    }
  };
  function icon(ctx, name, cx, cy, size, v, lw, filled) {
    var fn = ICONS[name];
    if (!fn) { return false; }
    ctx.save();
    ctx.translate(cx, cy);
    ctx.strokeStyle = rgb(v);
    ctx.fillStyle = rgb(v);
    ctx.lineWidth = lw || 2;
    ctx.lineCap = 'round';
    ctx.lineJoin = 'round';
    ctx.beginPath();
    fn(ctx, size);
    if (filled) { ctx.fill(); } else { ctx.stroke(); }
    ctx.restore();
    return true;
  }
  /* 返回键：统一为「圆圈内左向折角」。 */
  /* 返回键：浅灰圆角方块 + 深灰箭头。
   * 原来是「2 px 黑圆环 + 黑箭头」——一圈细线在纸白页面上显得单薄，
   * 又用了纯黑（纯黑只该给文字），和底栏、按钮的灰块语言完全对不上。
   * 现在与底栏同一套：card 底 + accent 符号，圆角按 size 的 0.3 取。 */
  function drawBackKey(ctx, cx, cy, r, v, lw) {
    var t = th();
    var size = Math.round(r * 2.4 / 2) * 2;        // 取整数偶数，避免半像素边
    var half = size / 2;
    fillRR(ctx, Math.round(cx - half), Math.round(cy - half), size, size,
      Math.round(size * 0.31), t.card);
    icon(ctx, 'chevL', cx, cy, r * 1.1, t.accent, lw || 2);
  }
  /* 电池：圆角外壳 + 右侧正极 + 内部 5 格（每格 20%）。
   * 之前是「一条连续填充」，任何电量看起来都像进度条；
   * 分格之后能一眼数出还剩几格，和网格化的 UI 语言也更配。 */
  function drawBattery(ctx, x, y, w, h, pct, v) {
    var r = Math.max(3, Math.round(h * 0.24));
    ctx.strokeStyle = rgb(v);
    ctx.lineWidth = 2;
    ctx.lineJoin = 'round';
    rrPath(ctx, x, y, w, h, r);
    ctx.stroke();

    /* 正极：外壳右侧的小凸起，圆角与外壳一致地取小值。 */
    var nubW = Math.max(2, Math.round(h * 0.14));
    var nubH = Math.round(h * 0.46);
    ctx.fillStyle = rgb(v);
    rrPath(ctx, x + w + 1, y + (h - nubH) / 2, nubW, nubH, Math.max(1, nubW / 2));
    ctx.fill();

    var pad = 3, gap = 2;
    var segW = (w - pad * 2 - gap * 4) / 5;
    var segH = h - pad * 2;
    var filled = Math.round(Math.max(0, Math.min(100, pct)) / 20);
    for (var i = 0; i < filled && i < 5; i++) {
      rrPath(ctx, x + pad + i * (segW + gap), y + pad, segW, segH, 1.5);
      ctx.fill();
    }
  }
  /* 分页指示：当前页码用黑色实心圆底 + 白色数字；首/末页箭头不可用时弱化。 */
  function drawPager(ctx, cx, y, cur, total, opt) {
    opt = opt || {};
    var t = th();
    var r = opt.r || 20;
    var size = opt.size || TYPE.meta;
    var canPrev = cur > 1, canNext = cur < total;
    /* 页码不再垫一个深灰圆底：圆底让它看起来像未读角标，且整页里又多了一个实心块。
     * 现在是「‹ 1 / 4 ›」一行字 —— 分页本来就是文字信息，交给文字表达。 */
    var label = cur + ' / ' + total;
    var tw = Math.ceil(measure(ctx, label, size, { weight: 600 }));
    var half = Math.max(r, Math.ceil(tw / 2) + 6);
    icon(ctx, 'chevL', cx - half - 38, y, 22, canPrev ? t.ink : t.ink4, 2);
    icon(ctx, 'chevR', cx + half + 38, y, 22, canNext ? t.ink : t.ink4, 2);
    text(ctx, label, cx, y + Math.round(size * 0.36), size, t.ink,
      { align: 'center', weight: 600 });
    return { prev: { x: cx - half - 38 - 28, y: y - 28, w: 56, h: 56 },
             next: { x: cx + half + 38 - 28, y: y - 28, w: 56, h: 56 } };
  }

  /* ---------- 控件（ADR-11 组件清单） ---------- */
  function drawButton(ctx, r, label, opt) {
    opt = opt || {};
    var t = th();
    var rad = opt.radius === undefined ? R_SMALL : opt.radius;
    var fill, ink;
    /* 主按钮用深灰实心（accent），不用纯黑：纯黑实心块在整页里过重，
     * 且会和标题、正文的黑字抢同一层权重。 */
    if (opt.inverse) { fill = t.accent; ink = t.on; }
    else if (opt.pressed) { fill = t.accent; ink = t.on; }
    else if (opt.disabled) { fill = t.card; ink = t.ink3; }
    else { fill = opt.fill === undefined ? t.card : opt.fill; ink = opt.ink === undefined ? t.ink : opt.ink; }
    fillRR(ctx, r.x, r.y, r.w, r.h, rad, fill);
    /* 默认不描边；只有「可点击提示」用 1 px，「焦点/接管态」用 2 px 加粗。 */
    if (opt.focus) { strokeRR(ctx, r.x, r.y, r.w, r.h, rad, t.ink, 2); }
    else if (opt.ghost) { strokeRR(ctx, r.x, r.y, r.w, r.h, rad, opt.inverse ? t.ink : t.ink3, 1); }
    var size = opt.size || 22;
    text(ctx, label, r.x + r.w / 2, r.y + r.h / 2 + Math.round(size / 3), size,
      opt.disabled ? t.ink3 : ink,
      { align: 'center', weight: opt.weight || 400, family: opt.family });
  }
  /* 圆钮：快捷面板用。按下时「圆内填充变化」（不是缩放动画），松手才执行。 */
  function drawRoundButton(ctx, cx, cy, r, iconName, opt) {
    opt = opt || {};
    var t = th();
    var on = opt.on, pressed = opt.pressed;
    var fill = (on || pressed) ? t.accent : t.card;
    var ink = (on || pressed) ? t.on : t.ink;
    fillCircle(ctx, cx, cy, r, fill);
    if (opt.focus) { ring(ctx, cx, cy, r + 3, t.accent, 2); }
    icon(ctx, iconName, cx, cy, opt.size || 32, ink, 2);
    if (opt.label) {
      text(ctx, opt.label, cx, cy + r + 26, 16, t.ink2, { align: 'center' });
    }
  }
  function drawSwitch(ctx, x, y, on) {
    var t = th();
    var w = 72, h = 36;
    fillPill(ctx, x, y, w, h, on ? t.accent : t.card);
    var k = h - 10;
    fillCircle(ctx, on ? x + w - h / 2 : x + h / 2, y + h / 2, k / 2, on ? t.on : t.ink3);
    return { x: x, y: y, w: w, h: h };
  }
  function drawSlider(ctx, x, y, w, pct) {
    var t = th();
    var h = 8;
    fillPill(ctx, x, y - h / 2, w, h, t.ink4);
    var fw = Math.max(0, Math.min(w, w * pct / 100));
    if (fw > 0) { fillPill(ctx, x, y - h / 2, Math.max(h, fw), h, t.accent); }
    fillCircle(ctx, x + fw, y, 14, t.accent);
    fillCircle(ctx, x + fw, y, 5, t.page);
  }
  function drawProgress(ctx, x, y, w, pct, opt) {
    var t = th();
    var h = (opt && opt.h) || 8;
    fillPill(ctx, x, y, w, h, t.ink4);
    var fw = Math.max(0, Math.min(w, w * pct / 100));
    if (fw > 0) { fillPill(ctx, x, y, Math.max(h, fw), h, t.accent); }
  }
  /* 票根进度条：粗深灰实线（已读）+ 虚线（未读）。只在票根锁屏里用。 */
  function drawTicketProgress(ctx, x, y, w, pct) {
    var t = th();
    var read = Math.max(0, Math.min(w, w * pct / 100));
    if (read > 0) { fillRect(ctx, x, y - 4, read, 8, t.accent); }
    if (read < w) { dashH(ctx, x + read + 6, y, w - read - 6, t.ink, 4, 10, 8); }
  }
  /* 胶囊左右内边距随字号收：条目多时行宽不够，只能让内边距先让一步。
   * 18 px 正文配 28 px 内边距是「舒展」，14 px 配 12 px 是「紧凑但仍是胶囊」——
   * 比把字号压到 12 以下、或者把 7 个入口裁掉两个都要好。 */
  function chipPadX(size) { return size >= 18 ? 28 : (size >= 16 ? 20 : 12); }
  function drawChip(ctx, x, y, label, opt) {
    opt = opt || {};
    var t = th();
    var size = opt.size || TYPE.body;
    var w = Math.ceil(measure(ctx, label, size, { weight: opt.on ? 600 : 400 })) + chipPadX(size) * 2;
    var h = opt.h || 52;
    /* 未激活 chip 从「实心灰胶囊」改成「纸面 + 发丝描边」：一排 7 个灰胶囊
     * 会把控制行压成一条重带，白底 chip 让控制行退到内容之后，激活态仍然最重。 */
    if (opt.plain) {
      /* 动作项（搜索 / 收藏 / 多选 / 重扫）不画胶囊：它们和左边三个「状态筛选」
       * 不是一回事，同样描边会让整行读成七个并列开关。去掉边框后，
       * 左边是「当前筛成什么样」，右边是「点一下做什么」，一眼可分。 */
      text(ctx, label, x + w / 2, y + h / 2 + Math.round(size / 3), size, t.ink2,
        { align: 'center', weight: 400 });
    } else {
      fillRR(ctx, x, y, w, h, pillR(w, h), opt.on ? t.accent : (opt.fill || t.paper));
      if (!opt.on) { strokeRR(ctx, x, y, w, h, pillR(w, h), t.ink4, 1); }
      text(ctx, label, x + w / 2, y + h / 2 + Math.round(size / 3), size,
        opt.on ? t.on : (opt.ink || t.ink2),
        { align: 'center', weight: opt.on ? 600 : 400 });
    }
    return { x: x, y: y, w: w, h: h };
  }
  /* 状态页：空 / 错误 / 加载。图标用 1-bit 线条画，不用图片资源。 */
  function drawStatePage(ctx, kind, title, detail) {
    var t = th();
    var cx = W / 2, cy = 420;
    var c = t.accent;      // 图标用深灰；标题文字仍用纯黑（下面单独取 ink）
    var card = { x: 48, y: 200, w: W - 96, h: 420 };
    /* 状态页是一整块大面积：按「大面积用白」的规则走纸白 + 发丝，
     * 只有中间的图形和标题用墨色抢眼。 */
    fillRR(ctx, card.x, card.y, card.w, card.h, R_MAIN, t.paper);
    strokeRR(ctx, card.x, card.y, card.w, card.h, R_MAIN, t.ink4, 1);
    ctx.strokeStyle = rgb(c); ctx.lineWidth = 3; ctx.lineCap = 'round';
    if (kind === 'empty') {
      ctx.beginPath();
      ctx.moveTo(cx - 70, cy - 90); ctx.lineTo(cx + 70, cy - 90); ctx.lineTo(cx + 70, cy + 60);
      ctx.lineTo(cx - 70, cy + 60); ctx.closePath(); ctx.stroke();
      hline(ctx, cx - 42, cy - 44, 84, c, 3);
      hline(ctx, cx - 42, cy - 14, 84, c, 3);
      hline(ctx, cx - 42, cy + 16, 52, c, 3);
    } else if (kind === 'error') {
      ctx.beginPath(); ctx.moveTo(cx, cy - 90); ctx.lineTo(cx + 84, cy + 60); ctx.lineTo(cx - 84, cy + 60);
      ctx.closePath(); ctx.stroke();
      vline(ctx, cx, cy - 40, 52, c, 4);
      fillRect(ctx, cx - 3, cy + 26, 6, 6, c);
    } else if (kind === 'offline') {
      icon(ctx, 'bluetooth', cx, cy - 20, 96, c, 3);
      ctx.beginPath(); ctx.moveTo(cx - 60, cy - 80); ctx.lineTo(cx + 60, cy + 40); ctx.stroke();
    } else {
      for (var i = 0; i < 3; i++) {
        fillRR(ctx, cx - 62 + i * 46, cy - 14, 28, 28, 14, i === 1 ? c : t.ink3);
      }
    }
    text(ctx, title, cx, cy + 124, 28, t.ink, { align: 'center', weight: 600 });
    if (detail) { text(ctx, detail, cx, cy + 164, 18, t.ink2, { align: 'center' }); }
  }

  global.Ink = {
    W: W, H: H, PHYS_H: PHYS_H, GRID: GRID, MARGIN: MARGIN, TOUCH_MIN: TOUCH_MIN,
    GRAY: GRAY, TOKEN: TOKEN, g: g, rgb: rgb, invert: invert, quant: quant,
    TYPE: TYPE, SPACE: SPACE, TRACK: TRACK,
    R_LG: R_LG, R_MD: R_MD, R_XS: R_XS,
    R_MAIN: R_MAIN, R_SMALL: R_SMALL, R_PILL: R_PILL,
    BLOCK: BLOCK, BW: BW, BH: BH, G_FULL: G_FULL, G_MEAN: G_MEAN, N_FULL: N_FULL,
    W_STRONG: W_STRONG, W_SOFT: W_SOFT,
    ghostCreate: ghostCreate, ghostResetAll: ghostResetAll, ghostResetRegion: ghostResetRegion,
    ghostAccumulate: ghostAccumulate, ghostStats: ghostStats, ghostDecide: ghostDecide,
    ghostDecideZoned: ghostDecideZoned, kTempX10: kTempX10,
    zoneReset: zoneReset, zone: zone, zones: zones, zoneUnion: zoneUnion,
    makeCanvas: makeCanvas, setGray: setGray, fillRect: fillRect, strokeRect: strokeRect,
    hline: hline, vline: vline, text: text, fitText: fitText, invertCanvas: invertCanvas,
    FONT_STACK: FONT_STACK, measure: measure, setUi1Bit: setUi1Bit, ui1Bit: ui1Bit,
    rrPath: rrPath, fillRR: fillRR, strokeRR: strokeRR, clipRR: clipRR,
    pillR: pillR, fillPill: fillPill, strokePill: strokePill,
    fillCircle: fillCircle, ring: ring, arcRing: arcRing,
    dashH: dashH, dashV: dashV, softShadow: softShadow, mottle: mottle, blurRegion: blurRegion,
    hash2: hash2, icon: icon, drawBackKey: drawBackKey, drawBattery: drawBattery,
    drawPager: drawPager,
    drawButton: drawButton, drawRoundButton: drawRoundButton, drawSwitch: drawSwitch,
    drawSlider: drawSlider, drawProgress: drawProgress, drawTicketProgress: drawTicketProgress,
    drawChip: drawChip, chipPadX: chipPadX, drawStatePage: drawStatePage,
    setNight: setNight, fg: fg, bg: bg, th: th
  };
})(window);
