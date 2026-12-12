# UI 复审 v3：最新代码（2026-12-06 21:56 版）

> 复审对象：`src/ui/` 当前工作区状态（`git status` 显示 15 个 UI 文件有未提交改动，约 +250/-97 行）。
> 复审方法：逐文件读 `ui_core.{cpp,h}`、`ui_app.cpp`、`page_reader.cpp`、`page_root.cpp`、
> `overlay_quick.cpp`、`page_reading_settings.cpp`、`ui_covers.cpp`、`reading_settings.cpp`，
> 并追踪边距/字号从设置页到 EpubReader 渲染的调用链。
> 结论：**v2 所列 P0 绝大多数已修复**，本轮质量明显提升；以下是剩余空间。

---

## 〇、v2 问题已修复清单（确认）

- ✅ 4px 强制 → 放开到 2px 下限（`ui_core.cpp:272` `if (thickness < 2)`），发丝 2px、结构 3px、强调 4px 分级。
- ✅ UI 字号槽实装：`ui_app.cpp:193` 增 `epd_font_ft_set_size(top()->uiFontSize())` + `set_line_spacing(top()->uiLineSpacing())`；阅读页/工具栏/快捷面板各自覆写为用户值，UI 页回落 28/1.0。
- ✅ 阅读页码去重：删掉 `page_reader.cpp` 里溢出的重复页码，只留 EpubReader 的"x页/y页"。
- ✅ 覆盖层 `+24` 魔法数提取为 `kReaderTopInset` 常量（`page_reader.cpp`）。
- ✅ 书架封面等比：新增 `ui_cover_blit_fit()`，按 64×96 框等比缩放，行高固定 96。
- ✅ 死图标：文件→跳"存储"Tab；统计/关于→不注册控件、画禁用态细框、不画标签。
- ✅ `NAV_SAFE_BOTTOM` 落地：底栏主体 `h=NAV_H`，背景仍涂到屏幕底。
- ✅ 底栏选中态统一为描边胶囊 + 加粗（不再用实心黑底，避免局部刷新拖影）。

---

## 一、真 bug（建议优先修）

### 1. 🔴【P0】阅读左右边距被 `PageReader::draw` 每帧清零

- `reading_settings.cpp:227` 的边距经 `reading_settings_apply()` 设到
  `renderer->set_margin_left/right(m)`。
- 但 `page_reader.cpp:293-294` **每次 draw 开头都**：
  ```cpp
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  ```
- **后果**：
  1. 设置里的"边距 5–20"只在重排版那一瞬（`rebuildWithAnchor` 在 draw 之前跑）生效；
     之后 EpubReader `render()` 用 `get_page_width()`（= EPD_WIDTH − margin）居中页码时，
     margin 已被清零 → 页码居中/覆盖层几何偏移。
  2. 用户调边距后翻页/重绘，视觉上"调了不生效或跳变"。
- **修法**：`PageReader::draw` 不要无条件清零，改为读 `reading_settings_get_margin()`；
  左右 margin 属阅读内容，应和字号/行距一样由 `reading_settings` 统一管理。

### 2. 🟠【P1】设置页"硬件"行末线压框 + 死枚举

- `page_root.cpp:1138` 画"硬件"行没传 `with_line=false`，其 2px 分隔线画在卡片底边，压框。
  （同页"关于"行已正确传 `false`。）
- `R_HARDWARE / R_ABOUT` 枚举（`page_root.cpp:1226-1227`）定义了但从未使用（死代码）。
- **修法**：硬件行加 `with_line=false`；删未用枚举或补行为。

### 3. 🟠【需真机核对】设置页 9 行在正常字号下可能压到底栏

- `page_root.cpp:1076` `row_h = avail / 9`，仅 `tight`（lh>44）时收内边距。
- `ui_hairline` 从 4px 改 2px 后行密度变化，`row_h` 仍按旧假设均分。
- **动作**：真机确认 28px 下最底部"关于"行与底栏是否重叠。

---

## 二、一致性 / 精致度细节

### 4. 🟡【P1】`ui_chevron` 仍 7px，偏小
- `page_root.cpp:315 / 810` 调 `ui_chevron(..., 7)`，箭头约 14×14，列表现"›"偏细弱。
- 建议 size=8（约 16px），更符合"可进入"暗示。v2 已提，未改。

### 5. 🟡【P2】快捷面板分段选中块与外框圆角处略戳角
- `overlay_quick.cpp:145` 外框已降到 `thickness=2`；`:152` 选中块 `x+2, 278, w-4, 48`，
  与外框（276–328）内缩仅 2px，圆角 12 处会略戳。建议内缩 4–5px。

### 6. 🟡【P2】快捷面板留白 32 与主界面 40 不统一
- `overlay_quick.cpp:77/81` 标签用 x=32、值右缩 32；`SLIDER_X0=48`。
- 与主界面 `MARGIN=28` / 阅读卡内 24 是另一套数字。可统一为 40 页边。低优先。

### 7. 🟡【待真机】底栏选中胶囊与文字是否同心
- `ui_core.cpp` 新版：胶囊 `chip_y + (chip_h-lh)/2`，文字 `y + (h-lh)/2`。
  `chip_h` 封顶 `h-16`，小球心可能与文字不同心。**代码层面轻微风险，真机核对**。

---

## 三、确认无误的实现

- **字号槽结构正确**：`ui_app.cpp` 用 `top()->uiFontSize()/uiLineSpacing()`，
  阅读/工具栏/快捷面板覆写为用户值，UI 页回落 28/1.0 —— 解决了全局单例字号被阅读设置污染的问题。
- **`ui_cover_blit_fit` 等比逻辑正确**：源宽/高受限两分支清楚，Bayer 抖动保持纯黑白（快速局刷安全）。
- **页码去重正确**：消除底部溢出裁切。
- **文件页限制 `/sdcard` 根 + `m_no_card` 提示**，比访问 `/` 合理。

---

## 四、建议动作（按性价比）

| 优先级 | 项 | 位置 | 风险 |
|---|---|---|---|
| **P0** | 阅读边距被 draw 清零 | `page_reader.cpp:293-294` | 中（影响设置生效） |
| P1 | 硬件行 `with_line=false` + 删死枚举 | `page_root.cpp:1138 / 1226` | 低 |
| P1 | chevron 加大到 8 | `page_root.cpp:315 / 810` | 低 |
| P2 | 快捷面板分段选中块内缩 4–5 | `overlay_quick.cpp:152` | 低 |
| P2 | 留白统一 40 | `overlay_quick.cpp:77 / 81` | 低 |
| — | 真机核对：设置页 9 行不压底栏、底栏胶囊同心 | 需真机 | — |

> 本轮最值得修的是 **#1 阅读边距**：它让用户可调的"边距"半失效，属功能性真 bug，不是审美问题。