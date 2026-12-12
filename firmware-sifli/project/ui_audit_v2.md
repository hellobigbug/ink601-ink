# UI 独立复审 v2：对首轮审计的纠错与增补

> 复审对象：首轮只读设计审计（`agent-a2155c0a`）。
> 复审方法：独立通读 `src/ui/ui_core.{cpp,h}`、`ui_app.cpp`、`page_reader.cpp`、`page_root.cpp`、
> `reading_settings.cpp`，以及渲染器实现 `lib/Epub/Renderer/EpdiyFrameBufferRenderer.h`、
> `src/boards/SF32PaperRenderer.h`。
> 结论：首轮**大方向正确**（缺字阶 / 4px 强制 / 留白不统一），但有 3 处方向性错误、若干漏项。

---

## 一、必须纠错的 3 点（照做会踩坑）

### 1. 「灰字输出黑是 bug，应改真灰 level≈8」——这是设计取舍，不是 bug

首轮称「灰色工具实际输出黑，所有次级灰变主黑」并建议改真灰。**方向反了。**

真实机制：
- `ui_core.h:26-29` 注释明写：快速局刷（DU 波形）只驱动纯黑白，灰阶像素**不更新**。
- `EpdiyFrameBufferRenderer.h:133` 的 `set_text_fg()` 确实把字画成中间灰（经 `font_ft.c:403` 的 LUT），
  但 `draw_text()`（`:125`）**没有调用 `needs_gray()`**，所以灰字不会触发全刷，而是被 DU 波形吞掉。
- 因此 `GRAY_TEXT=0`（当黑用）是**正确的妥协**：真要显示灰，就必须每次全刷（GC16），翻页会闪且慢。

**正确方向**：次级信息层次靠 **字号 / 字重 / 字距**区分（注释原意如此），不靠灰阶。
若一定要灰，需在 `draw_text` 里补 `needs_gray(level)` 并接受全刷代价。

### 2. 「阅读页码用 GL16 真灰 level≈8」——未抓住根因

阅读页是唯一走 GL16 的场景（`ui_core.h:27`），此处用灰可行。但页码问题的**根因不是颜色**：
- `page_reader.cpp:280` `set_margin_top(24)`，页码画在 `SCREEN_H-34=990`，加 24 偏移=1014，
  墨迹超出 1024 **被裁切**。
- 且 `page_reader.cpp:317-324` 已画「页号」，`EpubReader` 内部（`EpubReader.cpp:329-338`）又画一个「x/y」。
  → **两个页码重复 + 底部那个被裁**。
**正解**：删其一，并让保留的落在版心内；「用灰」是次要项。

### 3. 「全界面同字号」——措辞需修正为「全局单例字体」结构问题

首轮说 `ui_app.cpp:193` 只切 bold 不切 size，对。但根因是：
- `reading_settings_apply()` 直接 `epd_font_ft_set_size(new_size)`（`reading_settings.cpp:259`）
  改的是**全局唯一字体尺寸**，UI 与阅读共用。
- 结果：阅读设 48px → 回书架，UI 标题也变 48px（`SF32Paper.cpp:176` 初始 32 也不对，UI 应固定 28）。
**正解**：引入 UI 专用固定字号槽——`UiApp::tick` 里像 bold 一样，UI 页切回 28、阅读页恢复用户值。
（首轮把它归为「加三档字阶」太笼统，没点明是全局单例导致的互相污染。）

---

## 二、首轮漏掉、值得修的（本回复审新增）

### 4. 跳页覆盖层控件注册有坐标偏移 bug（真 bug）

`page_reader.cpp:303-311`：
```cpp
g_ui_controls.add(x, y + 24, w, h, ID_OVERLAY_BASE + i, UI_CTL_TAP);
```
- `renderer->set_margin_top(24)` 只影响**绘制**，不影响控件表坐标；控件表本就是绝对屏幕坐标。
- 这里手动 `+24` 会让覆盖层点击热区**整体下移 24px，与实际绘制的按钮错位**——按钮画在上面，得点下面才响应。
- `uzones` 命令（`page_reader.cpp:66-84`）打印 `y..y+h` 并注「screen +24」，作者自己也没对齐。
**修法**：去掉 `+24`，或让绘制与控件用同一坐标基准。

### 5. 应用图标 3/4 是「点击死区」（比无响应更糟）

`page_root.cpp:573-583` `openApp()` 只处理 `APP_ALBUM`，`APP_FILES/STATS/ABOUT` 全 `default: break`。
但 `page_root.cpp:514` 给**4 个图标都注册了控件**。
→ 用户点「文件/统计/关于」命中控件、返回 `HANDLED`，但什么都不发生。
**修法**：要么绑行为，要么不注册控件 + 画灰（禁用态）。

### 6. `ui_dither_mask` 已实现但从未被调用（死代码）

`ui_core.cpp:333-344` 写了 3px 网格网点遮罩，注释称「压暗背景」。全项目 grep **无任何调用**。
→ 要么接进快捷面板/工具栏背景压暗，要么删掉。

### 7. `NAV_SAFE_BOTTOM` 定义了但没用上

- `ui_core.h:14` 定义 `NAV_SAFE_BOTTOM=18`，注释「底栏文字不要贴边」。
- 但 `ui_get_bottom_nav_rect()`（`ui_core.cpp:544-545`）返回 `y=NAV_Y, h=SCREEN_H-NAV_Y`（贴到屏幕最底）。
- `ui_draw_bottom_nav` 的 `ty=(h-lh)/2`（`:568`）在「贴底全高」里居中，文字会落进最底部物理遮挡区。
**修法**：底栏高度按 `NAV_H`（不含遮挡带）排布，文字居中的框底减去 `NAV_SAFE_BOTTOM`。

### 8. `ui_ring_button` 的「2px 圆环」实际是 4px（4px 强制的具体受害者）

`ui_core.cpp:360` 非 filled 分支调 `ui_round_stroke(..., thickness=2)`，
但 `ui_round_stroke` 内部 `if (thickness < 4) thickness = 4`（`:272`）强制变 4px。
→ 所有「细环」控件都是 4px。这是 P0-2「4px 强制」的一个具体表现，首轮未点名。

---

## 三、认同首轮的核心项

- **4px 强制**（`ui_core.cpp:272`）：全局线条问题总闸，改这一处收益最大。
- **留白四套并存**：`MARGIN=28`、`PAD=12`，另有若干 20/24/40 硬编码，属实。
- **书架封面压扁**：`page_root.cpp:257` `tw=row_h*3/4` 且封顶 50，`ui_cover_blit` 横纵独立缩放会失真。
- **底栏选中态语法不统一**：短线 / 加粗 / 黑块 / 反白 / 实心，五种并存。

---

## 四、建议的真实执行优先级

| 优先级 | 项 | 位置 | 性质 | 风险 |
|---|---|---|---|---|
| P0 | 放开 stroke 厚度下限 | `ui_core.cpp:272` | 1 行改动，全界面线条立即有层次 | 低 |
| P0 | 修覆盖层控件 `+24` 偏移 | `page_reader.cpp:309` | 真 bug，按钮点不准 | 低 |
| P0 | 3 个死图标绑定或禁用 | `page_root.cpp:573` | 可点无反应 | 低 |
| P1 | UI 专用字号槽 | `ui_app.cpp:193` + `reading_settings.cpp:259` | 结构问题，做字阶的前提 | 中 |
| P1 | 阅读页码去重 + 落回版心 | `page_reader.cpp:317-323` | 视觉 bug | 低 |
| P1 | 书架封面等比 + 行高 96 | `page_root.cpp:242-306` | 视觉失真 | 中 |
| P2 | 留白统一 40 页边 / 24 卡内 / 16 行内缩 | 全局 | 系统化 | 中 |
| P2 | `NAV_SAFE_BOTTOM` 落地 / 删死代码 `ui_dither_mask` | `ui_core.cpp` | 清理 | 低 |

> 注意：**页码不要盲目改灰**（见纠错 #2），先解决重复与裁切。

---

## 五、一句话结论

首轮报告可作**问题清单**使用，但**不要照它把页码改真灰**（会触发 GC16 全刷闪烁，方向反了）。
先做 3 个低风险 P0（`ui_core.cpp:272` / `page_reader.cpp:309` / `page_root.cpp:573`），
再做字号槽这一结构项，其余按上表推进。