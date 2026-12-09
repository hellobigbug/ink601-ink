/* ink-text.js —— 示例正文 + 排版引擎（ADR-05 + ADR-20 排版参数扩展）
 *
 * 排版管线：UTF-8 文本 → 逐字符度量 → 断行（禁则 + 20 px 超宽容差）→ 行盒 → 分页。
 * 这里不依赖真实字体文件，度量直接用 canvas 的 measureText，
 * 因此换字体族/字号会真实改变分页结果 —— 这正是原型要验证的东西。
 *
 * ADR-20 补齐的参数全部进 style_hash（任一变化即重排）：
 *   字重微调（1/16 px）—— 只影响**渲染**，不进 hash：它改的是笔画粗细，不是字号，
 *   所以行宽、分页都不该变。UI 文案必须写明这一点，否则用户会以为「加粗=变大」。
 *   抗锯齿 —— 同样只影响渲染，且**只作用于正文**；设置面板文字始终 1-bit。
 */
(function (global) {
  'use strict';
  var Ink = global.Ink;

  /* ---------- 禁则集（稀疏掩码逐位展开，见 docs/00 ADR-05） ---------- */
  var NO_LINE_START = [
    0x3001, 0x3002, 0x300B, 0x300D, 0x300F, 0x3011, 0x3015, 0x3017, 0x3019, 0x301B,
    0x0021, 0x0022, 0x0027, 0x0029, 0x002C, 0x002E, 0x003A, 0x003B, 0x003F,
    0xFF01, 0xFF09, 0xFF0C, 0xFF0E, 0xFF1A, 0xFF1B, 0xFF1F,
    0x005D, 0x007D, 0x201D
  ];
  var NO_LINE_END = [
    0x300A, 0x300C, 0x300E, 0x3010, 0x3014, 0x3016, 0x3018, 0x301A,
    0x0022, 0x005B, 0x007B, 0x201C, 0xFF08
  ];
  function inSet(set, cp) { return set.indexOf(cp) >= 0; }
  function noLineStart(ch) { return inSet(NO_LINE_START, ch.codePointAt(0)); }
  function noLineEnd(ch) { return inSet(NO_LINE_END, ch.codePointAt(0)); }

  function isSpace(ch) { return ch === ' ' || ch === '\u3000' || ch === '\t'; }
  function isWide(ch) {
    var cp = ch.codePointAt(0);
    return (cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFF00 && cp <= 0xFF60) || (cp >= 0x3000 && cp <= 0x303F);
  }
  /* 可断点：空白两侧、宽字符两侧、连字符之后。拉丁词内部不断。 */
  function breakableBetween(prev, next) {
    if (!prev || !next) { return true; }
    if (isSpace(prev) || isSpace(next)) { return true; }
    if (isWide(prev) || isWide(next)) { return true; }
    return prev === '-' || prev === '\u2010';
  }

  /* ---------- 段距 11 档（ADR-20）。中间档是 25% ---------- */
  var PARA_STEPS = [0, 5, 10, 15, 20, 25, 30, 40, 50, 75, 100];

  /* ---------- 度量缓存 ---------- */
  var measureCtx = document.createElement('canvas').getContext('2d');
  var advCache = {};
  function adv(ch, size, family) {
    var key = family + '|' + size + '|' + ch;
    var v = advCache[key];
    if (v === undefined) {
      measureCtx.font = '400 ' + size + 'px ' + Ink.FONT_STACK(family);
      v = measureCtx.measureText(ch).width;
      advCache[key] = v;
    }
    return v;
  }

  /* ---------- 断行 ----------
   * 返回 [{start, end, width, avail, hard, paraStart, indent}]，end 为开区间下标。
   * 20 px 超宽容差：行尾标点允许悬挂，避免「行尾留一大片白」。
   * indent 只加在段落首行；续行回到 0，所以断行时可用宽度也要跟着变。 */
  function breakLines(chars, style) {
    var ls = style.letterSpacing || 0;
    var indentPx = style.indentPx || 0;
    var tol = style.tolerance;
    var lines = [];
    var n = chars.length;
    var i = 0;
    while (i < n) {
      var start = i;
      var paraStart = (start === 0) || (chars[start - 1] === '\n');
      var avail = style.contentW - (paraStart ? indentPx : 0);
      var w = 0;
      var lastBreak = -1;
      var j = i;
      while (j < n) {
        var ch = chars[j];
        if (ch === '\n') { break; }
        var a = adv(ch, style.fontSize, style.family) + ls;
        if (w + a > avail + tol && j > start) {
          /* 超宽：优先回退到最近的可断点；禁则字符不能落在行首/行尾。 */
          var brk = lastBreak > start ? lastBreak : j;
          if (noLineStart(chars[brk])) {
            while (brk > start + 1 && noLineStart(chars[brk])) { brk--; }
          }
          if (brk > start && noLineEnd(chars[brk - 1])) {
            while (brk > start + 1 && noLineEnd(chars[brk - 1])) { brk--; }
          }
          lines.push({
            start: start, end: brk, width: sumWidth(chars, start, brk, style),
            avail: avail, hard: false, paraStart: paraStart,
            indent: paraStart ? indentPx : 0
          });
          i = brk;
          /* 行首空白吞掉，避免下一行以空格开头。 */
          while (i < n && isSpace(chars[i])) { i++; }
          /* 关键：起点必须跟着走。否则软换行后 start 仍停在段落首字，
           * 收尾那一行会把「整段起点 → 段落末尾」再吐一次，
           * 于是同一段被画两遍（重影）且宽度翻倍（冲出屏幕右缘）。 */
          start = i;
          j = i;
          w = 0;
          lastBreak = -1;
          /* 续行不是段落首行：缩进归零，可用宽度回到整行 */
          paraStart = false;
          avail = style.contentW;
          continue;
        }
        w += a;
        if (j + 1 < n && breakableBetween(ch, chars[j + 1])) { lastBreak = j + 1; }
        j++;
      }
      if (j > start) {
        lines.push({
          start: start, end: j, width: sumWidth(chars, start, j, style),
          avail: avail, hard: true, paraStart: paraStart,
          indent: paraStart ? indentPx : 0
        });
      }
      i = (j < n && chars[j] === '\n') ? j + 1 : j;
      while (i < n && isSpace(chars[i]) && chars[i] !== '\n') { i++; }
    }
    return lines;
  }
  /* 行宽 = Σadvance + 字间距 ×(字符数−1)。末字符后不再加间距，否则两端对齐会算错。 */
  function sumWidth(chars, a, b, style) {
    var ls = style.letterSpacing || 0;
    var w = 0;
    for (var k = a; k < b; k++) { w += adv(chars[k], style.fontSize, style.family); }
    return w + ls * Math.max(0, b - a - 1);
  }

  /* ---------- 分页 ----------
   * 段距是「段与段之间」的额外高度（= 段距% × 行距），不是行距本身。
   * 页首不留段距，否则每页顶部都会多一截空白、页数也会虚增。 */
  function paginate(lines, style) {
    var gap = Math.round((style.paraPct || 0) / 100 * style.lineHeight);
    var pages = [];
    var cur = null, used = 0;
    for (var i = 0; i < lines.length; i++) {
      var lead = (cur && lines[i].paraStart) ? gap : 0;
      var need = lead + style.lineHeight;
      if (!cur || used + need > style.contentH) {
        cur = { first: i, count: 0, height: 0, lead: 0 };
        pages.push(cur);
        used = 0;
        need = style.lineHeight;
      }
      used += need;
      cur.count++;
      cur.height = used;
    }
    if (!pages.length) { pages.push({ first: 0, count: 0, height: 0, lead: 0 }); }
    return pages;
  }

  /* ---------- 排版入口（带 style_hash 缓存） ----------
   * 缓存键必须覆盖**所有会改变行/页**的参数。字重微调与抗锯齿不进键：
   * 它们只改像素不改几何，若进了键会导致「调字重也重排」的假象。 */
  var layoutCache = {};
  function styleHash(style) {
    return [
      style.family, style.fontSize, style.lineHeight,
      style.marginL !== undefined ? style.marginL : (style.marginX || 0),
      style.marginR !== undefined ? style.marginR : (style.marginX || 0),
      style.marginT || 0, style.marginB || 0,
      style.contentW, style.contentH,
      style.justify ? 1 : 0, style.tolerance,
      style.letterSpacing || 0, style.paraPct || 0,
      style.indentChars || 0, style.indentAdj || 0
    ].join('|');
  }
  function layout(textStr, style) {
    var h = styleHash(style);
    var key = h + '::' + textStr.length + '::' + textStr.slice(0, 32);
    if (layoutCache[key]) { return layoutCache[key]; }
    var chars = Array.from(textStr);
    var lines = breakLines(chars, style);
    var pages = paginate(lines, style);
    var out = {
      chars: chars, lines: lines, pages: pages, styleHash: h, key: key,
      paraGap: Math.round((style.paraPct || 0) / 100 * style.lineHeight)
    };
    layoutCache[key] = out;
    /* 缓存无限增长会吃掉内存：超过 24 份就整体清空。 */
    if (Object.keys(layoutCache).length > 24) { layoutCache = {}; layoutCache[key] = out; }
    return out;
  }

  /* ---------- 字重微调（渲染期，不进 style_hash） ----------
   * 正值：沿字形轮廓用墨色描边 → 笔画变粗。
   * 负值：沿字形轮廓用纸色描边 → 笔画被「吃掉」一圈变细。
   * 两条路都不碰 font-size，所以字号、行宽、分页完全不变。 */
  function drawWeighted(ctx, s, x, y, font, v, adj16, bgV) {
    ctx.font = font;
    ctx.textBaseline = 'alphabetic';
    ctx.textAlign = 'left';
    ctx.fillStyle = Ink.rgb(v);
    ctx.fillText(s, x, y);
    if (!adj16) { return; }
    var px = adj16 / 16;
    ctx.lineJoin = 'round';
    ctx.lineCap = 'round';
    ctx.lineWidth = Math.abs(px) * 2;
    ctx.strokeStyle = Ink.rgb(px > 0 ? v : bgV);
    ctx.strokeText(s, x, y);
  }
  /* 1-bit 阈值化：只对给定矩形做（正文区），不碰整屏。
   * 抗锯齿关闭时正文必须真的变成 1-bit，否则开关是假的。 */
  function threshold(ctx, r) {
    if (!ctx.getImageData) { return false; }
    try {
      var img = ctx.getImageData(r.x, r.y, r.w, r.h);
      var d = img.data;
      for (var p = 0; p < d.length; p += 4) {
        var v = d[p] < 128 ? 0 : 255;
        d[p] = v; d[p + 1] = v; d[p + 2] = v; d[p + 3] = 255;
      }
      ctx.putImageData(img, r.x, r.y);
      return true;
    } catch (e) { return false; }
  }

  /* ---------- 示例正文（原创，6 章） ---------- */
  var NOVEL = [
    { t: '第一章　潮汐与账本', p: [
      '岛上的盐场每天只开工四个时辰。老周说这叫「跟着潮水吃饭」，潮水什么时候退，卤水就什么时候进池子，早一刻钟都不行。',
      '我第一次跟着他去盐田，是十七岁那年夏天。天还没亮，滩涂上只有一层薄薄的灰。老周走在前面，脚步很轻，像怕惊醒什么。',
      '「你看，」他蹲下来，用手指在泥上划了一道，「水退到这条线，我们就可以放卤了。放早了，盐会苦；放晚了，盐会薄。做盐和做人一样，差一点就是差很多。」',
      '那天我们收了三十六筐盐。老周在账本上写下数字的时候，笔尖停了很久。我问他为什么不快点写，他说：「账是要给十年后的自己看的，所以要写得慢。」',
      '账本是牛皮纸的，边角被海风吹得起了毛。里面记的不只是盐，还有天气、潮汐、谁家借了多少钱、哪一天生了病。老周说，岛上真正的历史不在碑上，在账本里。'
    ]},
    { t: '第二章　灯塔的值守人', p: [
      '灯塔在岛的东北角，从盐田走过去要一个时辰。守塔的人姓陈，我们叫他陈伯。',
      '陈伯的屋子里只有一张床、一张桌、一台老式收音机。收音机常年只收到一个台，放的是咿咿呀呀的戏。他说听戏不是为了热闹，是为了知道时间在走。',
      '「灯要按时亮，」他一边擦镜片一边说，「早亮一刻，船会以为还早；晚亮一刻，船会以为已经过了。海上的人靠这个判断生死。」',
      '我问他一个人守塔会不会闷。他想了很久，说：「闷是有的。可是你想想，夜里海上那么黑，远处有一点光，是有人在等这盏灯。你就不闷了。」',
      '后来我才知道，陈伯守了三十一年塔，只错过一次亮灯。那天他病倒了，是邻居替他点的。事后他把那天的日期写在墙上，写得很大。'
    ]},
    { t: '第三章　修船的规矩', p: [
      '岛上修船只有一个师傅，姓吴。吴师傅的规矩很多：木料要晒够一百天，钉子要自己打，桐油要熬三遍。',
      '我问他为什么这么麻烦。他说：「船是要出海的。海上没有修船铺，你糊弄它一次，它就糊弄你一辈子。」',
      '吴师傅教我认木头：杉木轻，适合做舷板；樟木耐水，适合做龙骨；松木好看，但只适合做舱盖。他说：「没有好木头坏木头，只有放错地方的木头。」',
      '有一年台风，全岛的船都上了岸。只有吴师傅那条小舢板还拴在码头。大家都说他疯了。结果台风过后，那条船完好无损——他提前三天把缆绳换成了双股，又在船底垫了沙。',
      '「不是我聪明，」他事后说，「是我见过太多次坏结果。」'
    ]},
    { t: '第四章　图书馆的旧杂志', p: [
      '岛上的图书馆是一间平房，管理员是位退休的语文老师，姓林。',
      '林老师的图书馆里最多的是旧杂志，一摞一摞堆到天花板。她说这些杂志是二十年间岛民陆续捐的，每一本都记着某个人的某一段生活。',
      '我在那里读到过一篇写盐田的文章，作者署名只有一个字：「周」。文章里写的正是老周说过的那些话。我把杂志拿给老周看，他看了很久，说：「那是我写的。三十年前。」',
      '「那您为什么不署名？」我问。',
      '「署了名，别人就会来问你写得对不对。不署名，他们只会记住文章。」他把杂志合上，「文字比人活得久，所以要写得干净一点。」'
    ]},
    { t: '第五章　停电的那一夜', p: [
      '岛上每年夏天都会停几次电。停电的夜晚，岛上会安静得能听见海水退潮的声音。',
      '那一夜停电，岛上的人都出来了。有人搬了竹床，有人点了蜡烛，孩子们在黑暗里跑来跑去，笑声传得很远。',
      '老周搬了椅子坐在门口，我坐在他旁边。过了很久，他说：「你知道吗，停电的时候，人才会抬头看星星。平常有灯，谁也不看。」',
      '那一夜我们数了很多星星，数到后来谁也数不清。老周说：「数不清才好。数得清的东西，人就不珍惜了。」',
      '天亮的时候电来了，灯一盏一盏亮起来，岛上又恢复了平常的样子。可是我记得那一夜，比记得任何一个有电的夜晚都清楚。'
    ]},
    { t: '第六章　离开与回来', p: [
      '我十九岁那年离开岛，去内陆读书。走的那天，老周送我到码头。',
      '他递给我一个布包，里面是一本空账本。「账要自己记，」他说，「别人的账本你只能看，自己的账本你才能改。」',
      '我在内陆待了十二年。城市很大，灯很多，夜里看不见星星。我记了十二年账，记的都是数字：房租、饭钱、车票。',
      '第三年，我回过一次岛。老周的账本已经换到第七本了。他还是那样，写字很慢，写完会停一下。',
      '「你回来了，」他说，「账本我给你留着。」',
      '那本空账本，我至今没有写满。'
    ]}
  ];

  /* 正文是常量：memo 一次，否则每次翻页都重新拼 3 万字字符串（实测是最大的单项开销）。 */
  var novelMemo = null, stressMemo = null;
  function novelText() {
    if (novelMemo) { return novelMemo; }
    var out = [];
    for (var i = 0; i < NOVEL.length; i++) {
      out.push(NOVEL[i].t);
      out.push('');
      for (var j = 0; j < NOVEL[i].p.length; j++) {
        out.push(NOVEL[i].p[j]);
        out.push('');
      }
    }
    novelMemo = out.join('\n');
    return novelMemo;
  }
  /* 压力文本：把正文段落循环拼接并编号，用于验证分页性能与残影累积。
   * 明确标注为生成内容，不参与任何「真实书籍」的展示。 */
  function stressText() {
    if (stressMemo) { return stressMemo; }
    var out = [];
    for (var c = 1; c <= 40; c++) {
      out.push('第 ' + c + ' 章　压力测试段落');
      out.push('');
      for (var k = 0; k < 6; k++) {
        var src = NOVEL[(c + k) % NOVEL.length].p;
        for (var m = 0; m < src.length; m++) {
          out.push('〔' + c + '.' + k + '.' + m + '〕' + src[m]);
          out.push('');
        }
      }
    }
    stressMemo = out.join('\n');
    return stressMemo;
  }
  function chapters() {
    return NOVEL.map(function (c, i) { return { index: i, title: c.t }; });
  }
  /* 压力模式下的章节目录：40 章，用来演示「每次跳 10 章」和目录窗口滚动。
   * 短篇只有 6 章，±10 永远落在边界上，功能看起来像坏的。 */
  function stressChapters() {
    var out = [];
    for (var c = 1; c <= 40; c++) {
      out.push({ index: c - 1, title: '第 ' + c + ' 章　压力测试段落' });
    }
    return out;
  }

  global.InkText = {
    NO_LINE_START: NO_LINE_START, NO_LINE_END: NO_LINE_END,
    noLineStart: noLineStart, noLineEnd: noLineEnd,
    isSpace: isSpace, isWide: isWide, breakableBetween: breakableBetween,
    adv: adv, breakLines: breakLines, paginate: paginate, layout: layout,
    styleHash: styleHash, PARA_STEPS: PARA_STEPS,
    drawWeighted: drawWeighted, threshold: threshold,
    NOVEL: NOVEL, novelText: novelText, stressText: stressText, chapters: chapters,
    stressChapters: stressChapters
  };
})(window);
