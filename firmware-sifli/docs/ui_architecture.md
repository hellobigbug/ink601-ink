# bc_601 电子墨水阅读器 自研 UI 架构设计

- 日期：2026-12-04
- 代码根：`D:\code\EPD_Reader\epdiy-epub`
- 硬件：OBOOK bc_601，SoC SF32LB52X，758×1024 电子墨水屏、GRAY4（16 灰阶）、RT-Thread
- 范围：仅做只读研究与设计，不修改任何现有代码
- 关联原型：仓库内已有不参与构建的 `ui_new/` 页面栈骨架（见第 2.10 节）

> 本文所有行号以当前工作区文件为准（2026-12-04）。路径省略公共前缀 `D:\code\EPD_Reader\epdiy-epub\`。

---

## 0. 结论摘要

1. **现有状态机适合短期跑通，不适合作为长期骨架**。`src/main.cpp` 的 `AppUIState + handleXxx()` 是全局变量 + switch 的集中式状态机，页面逻辑、触控命中、渲染、flush、电源策略全部耦合在 `main.cpp` / `epub_screen.cpp` / `SF32_TouchControls.cpp` 三个文件里；每加一个页面要同时改 5 处全局枚举/数组。
2. **推荐保留的边界**：`lib/Epub` 解析与阅读引擎、`Renderer` / `EpdiyFrameBufferRenderer` / `SF32PaperRenderer`、`font_ft` + `font_manager` + `ft_dfs_bridge`、`epub_mem`、`epd_display` 驱动、板级（`SF32Paper`、`Board`）、电池与 PAN。
3. **推荐重写的边界**：`src/main.cpp` 中的 UI 状态机与页面函数、`src/epub_screen.cpp` 整文件、`src/reading_settings.cpp` 的页面绘制部分、`src/UIRegionsManager.*`、`src/boards/controls/SF32_TouchControls.cpp` 的页面命中逻辑、`src/type.h` 的页面状态枚举以及 `Actions.h` 中的页面动作语义（保留枚举值供电池/过渡层使用）。
4. **新 UI 采用"页面栈 + 单一事件入口 + 集中刷新策略"**，以 `ui_new/` 已有骨架为起点，补齐事件/手势、触控命中、刷新策略、书库数据层、阅读会话、系统页与设置页。
5. **当前板级没有真正的局部刷新**：每次 flush 都整屏传输 1024×758 帧，只在波形上区分 FULL/PARTIAL（仓库兜底表约 32/12 帧，bc601 实际帧数由 `waveform/epd_waveform.bin` 决定），见 `src/boards/display_dbi/epd_display.c:571-582`。新 UI 的"局刷"先做策略层，真正的窗口传输留作 Phase 4 驱动级预研。

---

## 1. 显示与渲染事实（设计约束）

### 1.1 屏幕坐标与缓冲

| 项目 | 数值/位置 |
|---|---|
| 逻辑分辨率（UI 绘制坐标系） | 758 宽 × 1024 高，`EPD_ROT_INVERTED_PORTRAIT`（`lib/Epub/Renderer/EpdiyFrameBufferRenderer.h:59`） |
| 物理帧缓冲 | 1024 宽 × 758 高（旋转后写入） |
| 旋转映射 | `lib/epdiy/epd_driver.c:49-70` `_rotate()`；逻辑 (x,y) → 物理坐标 |
| 帧缓冲大小 | `EPD_WIDTH*EPD_HEIGHT/2 = 1024*758/2 = 388,096 B`（`src/boards/SF32PaperRenderer.h:15-29`） |
| 驱动侧混合灰阶缓冲 | `LCD_HOR_RES_MAX*LCD_VER_RES_MAX = 1024*758 = 776,192 B`（`src/boards/display_dbi/epd_display.c:101-103`） |
| 像素格式 | `RTGRAPHIC_PIXEL_FORMAT_GRAY4`（`SF32PaperRenderer.h:64-69`） |
| 颜色语义 | 只有高 4 bit 生效：`epd_draw_pixel()` 对偶数像素取 `color>>4`，奇数像素取 `color&0xF0`（`lib/epdiy/epd_driver.c:88-98`）。因此 `0=黑`、`0xF0(240)=白`、`0x50(80)=灰5`、`0x80(128)=灰8`；传 240 会被 `needs_gray()` 误判为灰（见 2.9 陷阱） |

### 1.2 一帧的完整刷新链路

```
UI/页面代码
  → Renderer::draw_text / draw_rect / fill_rect / show_img ...   (lib/Epub/Renderer/Renderer.h:27-46)
  → EpdiyFrameBufferRenderer（margin 偏移 + 旋转感知写入 m_frame_buffer）
  → [UI 主动] SF32PaperRenderer::flush_display()                (src/boards/SF32PaperRenderer.h:118-124)
  → rt_graphix_ops(lcd_device)->set_window(0,0,1023,757)
  → rt_graphix_ops(lcd_device)->draw_rect(m_frame_buffer, 0,0,1023,757)
  → LCD_WriteMultiplePixels()                                    (src/boards/display_dbi/epd_display.c:542-704)
      → 选择波形：reflesh_times % g_part_disp_times ? PARTIAL : FULL   (epd_display.c:571-582)
      → CopyToMixedGrayBuffer() 整屏 1024×758 灰度重排            (epd_display.c:344-416)
      → epd_wave_table_get_frames() → 约 32 帧(FULL) / 12 帧(PARTIAL)，以波形 bin 为准
      → 逐帧、逐行 epd_load_and_send_pic()
      → reflesh_times++                                          (epd_display.c:692)
  → powerOffLcd() → LCD idle → BSP_LCD_PowerDown                 (SF32PaperRenderer.h:118-124, epd_display.c:727-736)
```

关键事实：

- **FULL/PARTIAL 帧数**：仓库内可读的兜底波形表为 FULL 32 帧 / PARTIAL 12 帧（`src/boards/display_dbi/epd_configs_opm060d.c:69-73`）。注意 bc601 构建启用 `EPD_WAVEFORM_USE_BIN 1`（`project/build_sf32-oed-epd_bc601_hcpu/rtconfig.h:335`），实际帧数由 `waveform/epd_waveform.bin` 经 `waveform_bin_reader_get_frames()` 提供（`epd_configs_opm060d.c:138-162`），真机以日志 `Total %d frames`（`epd_display.c:688`）为准；本文其余处以"约 32/12"描述量级。
- **每次 flush 都会重新上电并 `LCD_Init`**：`SF32PaperRenderer::powerOnLcd/powerOffLcd`（`SF32PaperRenderer.h:86-116`）→ `LCD_IdleModeOff/On`（`epd_display.c:727-736`），TPS 还要在 `LCD_WriteMultiplePixels` 内重新 wakeup/vcom 使能（`epd_display.c:560-564`、`684-687`）。这解释了单次刷屏的固定开销。
- **`flush_area()` 是假的局部刷新**：`SF32PaperRenderer::flush_area`（`SF32PaperRenderer.h:133-144`）与 `flush_display()` 完全相同，忽略 x/y/w/h；驱动 `CopyToMixedGrayBuffer` 也忽略窗口参数（`epd_display.c:344` 起，直接 `total_pixels = LCD_HOR_RES_MAX * LCD_VER_RES_MAX`）。
- 全刷/局刷计数在驱动内部：`g_part_disp_times` 默认 10（`epd_display.c:95-96`），`set_part_disp_times(val)` 会把计数重置为 1（`epd_display.c:531-535`）。UI 设置页的 5/10/20/每次 就是写这个变量。
- 温度参数硬编码 26℃（`epd_display.c:569`），波形按温度选表。

### 1.3 渲染器当前实现细节（新 UI 必须理解）

- `EpdiyFrameBufferRenderer` 构造：设置旋转、初始化 256 项 gamma 表（`EpdiyFrameBufferRenderer.h:53-65`）。**gamma 只在 `draw_pixel` 中使用**，`draw_rect/fill_rect/draw_text` 不做 gamma。
- `draw_text` 的 y 是"行顶"：内部 `ypos = y + get_line_height() + margin_top`（`EpdiyFrameBufferRenderer.h:125-132`）。
- `draw_rect/fill_rect` 会叠加 `margin_left/margin_top`（`EpdiyFrameBufferRenderer.h:146-155`）。
- `clear_screen()` 只是 `memset(m_frame_buffer,0xFF,...)`（`EpdiyFrameBufferRenderer.h:185-188`），不刷屏。
- `get_page_width() = EPD_HEIGHT - (margin_left+margin_right)`，`get_page_height() = EPD_WIDTH - (margin_top+margin_bottom)`（`EpdiyFrameBufferRenderer.h:189-198`）。**排版和绘制共用这两个值，margin 是全局可变状态**。
- `show_busy()` 在屏幕中间画沙漏并**立即整屏刷**（`EpdiyFrameBufferRenderer.h:69-86`），是当前最大的闪烁来源之一。
- `needs_gray_flush` 一旦被任何非 0/255 颜色置位，就**永远不会复位**（`EpdiyFrameBufferRenderer.h:25,100-110`；只有未启用的 `EpdiyRenderer.h:43-44` 会复位）。`RubbishHtmlParser::render_page` 因而会在每页渲染前对全白缓冲多做一次 flush（`lib/Epub/RubbishHtmlParser/RubbishHtmlParser.cpp:316-321`）。
- `dehydrate/hydrate` 使用 `/fs/front_buffer.z`（`EpdiyFrameBufferRenderer.h:218,241`），但文件系统挂载在 `/`（`SF32Paper.cpp:210`），该路径不存在，hydrate 实际永远失败；且 `SF32_ButtonControls::did_wake_from_deep_sleep()` 固定返回 false（`SF32_ButtonControls.cpp:212-216`），这条路径目前是死代码。

---

## 2. 现有代码剖析

### 2.1 代码规模与职责

| 文件 | 行数 | 职责 | UI 重写处置 |
|---|---:|---|---|
| `src/main.cpp` | 1324 | UI 状态机、页面处理、状态栏、电池/时间/电源策略、主循环 | **重写**为 `UiApp` + 系统页，保留 boot/电源骨架 |
| `src/epub_screen.cpp` | 939 | 主页面、设置页、天气页、超时/全刷选项 | **弃用**，功能拆到各 Page |
| `src/reading_settings.cpp` | 472 | 阅读设置页 + `/settings.cfg` 持久化 + 应用字体 | 页面**重写**；持久化/应用逻辑抽到 `SettingsStore`/`ReadSession` |
| `src/UIRegionsManager.*` | 44 | 全局触控矩形数组 `g_area_array[30]` | **弃用**，改为页面级命中区域 |
| `src/boards/controls/SF32_TouchControls.cpp` | 458 | 触摸设备回调 + 按 `ui_state` 的页面命中 | 保留设备层，**重写事件生成** |
| `src/boards/SF32PaperRenderer.h` | 169 | 帧缓冲、flush、电源时序 | **保留**，小改（复位 gray 标记、可强制全刷） |
| `lib/Epub/EpubList/EpubReader.cpp` | 632 | 章节解析、分页、后台排版、页脚、12 键覆盖层 | **保留引擎**；覆盖层 UI 移出 |
| `lib/Epub/EpubList/EpubList.cpp` | 294 | 扫书、书库渲染 | 保留数据扫描思路，**弃用渲染** |
| `lib/Epub/EpubList/EpubToc.cpp` | 208 | 目录加载、目录渲染 | 保留数据加载，**弃用渲染** |
| `lib/Epub/RubbishHtmlParser/RubbishHtmlParser.cpp` | 440 | HTML 解析、增量排版、页锚点 | **保留**，小改（去内部 flush） |
| `lib/epdiy/font_ft.c` | 564 | FreeType 字形缓存/预热/绘制 | **保留** |
| `src/boards/display_dbi/epd_display.c` | 758 | EPD 时序、波形、全/局刷决策 | **保留**；真局刷为 Phase 4 预研 |

### 2.2 启动时序（`main_task`，`src/main.cpp:988-1306`）

1. `Board::factory()`（`src/boards/Board.cpp:8-11`）→ `SF32Paper::power_up()`（`SF32Paper.cpp:55-115`）：判断唤醒源、误触关机、长按确认，最后 `epd_font_ft_init_builtin(32)`。
2. `board->get_renderer()`（`SF32Paper.cpp:133-154`）→ `SF32PaperRenderer`：打开 `lcd` 设备、设置 GRAY4、`clear_screen()`。注意粗体/斜体被刻意映射为 regular 以省内存。
3. `board->start_filesystem()`（`SF32Paper.cpp:155-222`）：优先 SD（`sd0`），失败则 flash0，挂载到 `/`，elm/FatFs。
4. `font_manager_init("/fonts")`（`main.cpp:1003`；实现 `src/font_manager.c:58-91`）：index 0 = 内置字体，其余扫描 TF 卡 `/fonts/*.ttf|otf`。
5. `reading_settings_load(renderer)`（`main.cpp:1007`；实现 `reading_settings.cpp:154-236`）：读 `/settings.cfg`，必要时切换字体（可能 `show_busy()` 整屏刷）。
6. `ui_queue = rt_mq_create("ui_act", sizeof(UIAction), 10, 0)`（`main.cpp:1011`）。
7. `battery = board->get_battery(ui_queue)`（`main.cpp:1013`；`Board.cpp:24-32`）→ `ADCBattery::setup()` 启动定时器，定时向队列发 `MSG_BATTERY_CHECK`（`ADCBattery.cpp` 定时器回调）。
8. 全局 margin：top=35、left/right=10（`main.cpp:1018-1020`）。
9. `get_button_controls(ui_queue)`、`get_touch_controls(renderer, ui_queue)`（`main.cpp:1023-1024`；`SF32Paper.cpp:227-243`）。触摸回调在中断上下文把 `UIAction` 直接 `rt_mq_send`。
10. 初始页面：`ui_state = MAIN_PAGE`，`handleUserInteraction(renderer, NONE, true)` 画主页；`draw_status_bar`；`touch_controls->render`；`request_flush()`（`main.cpp:1035-1043`）。
11. `screen_init(TIMEOUT_SHUTDOWN_TIME)`（`main.cpp:1056`）+ 主循环（`main.cpp:1058`）：500ms 阻塞收消息，超时做 SD 卡电源管理；每轮末尾 `rt_thread_mdelay(50)`（`main.cpp:1295`）。
12. 退出循环（5 小时无操作）后 `renderer->dehydrate()`、`stop_filesystem`、`draw_shutdown_page()`、`board->prepare_to_sleep()`（`main.cpp:1298-1305`）。低电并不退出主循环，只是忽略普通输入（`main.cpp:742-746`）。

### 2.3 状态机与页面流程

状态定义：`src/type.h:14-27`

```
MAIN_PAGE → SELECTING_EPUB → SELECTING_TABLE_CONTENTS → READING_EPUB
     │            │                    │
     ├→ SETTINGS_PAGE → READING_SETTINGS
     ├→ READING_SETTINGS
     ├→ WEATHER_PAGE ↔ WEATHER_CITY_PAGE
     └→ WELCOME_PAGE / LOW_POWER_PAGE / CHARGING_PAGE / SHUTDOWN_PAGE
```

实际流转（`src/main.cpp`）：

- **主页**：`handleMainPage`（`src/epub_screen.cpp:184-215`）只改 `main_option`；真正的跳转在 `handleUserInteraction` 的 `MAIN_PAGE` 分支（`main.cpp:751-787`）：选"打开书库"→`ui_state=SELECTING_EPUB` + `handleEpubList(NONE,true)`；选"进入设置"→`SETTINGS_PAGE`；选"查看天气"→`WEATHER_PAGE`；选"继续阅读"→重建 `EpubReader` 并进入 `READING_EPUB`（`main.cpp:768-781`）。
- **书库**：`handleEpubList`（`main.cpp:485-639`）首次进入时 `new EpubList` 并 `load("/")` 扫描根目录 `.epub`（`EpubList.cpp:48-133`）。`SELECT` 打开目录页：`ui_state=SELECTING_TABLE_CONTENTS`，`new EpubToc`（`main.cpp:623-631`）。
- **目录**：`handleEpubTableContents`（`main.cpp:315-482`）。`SELECT` 后创建 `EpubReader`、`set_state_section(contents->get_selected_toc())`、`load()`、删除 `contents`、进入 `READING_EPUB`（`main.cpp:464-474`）。
- **阅读**：`handleEpub`（`main.cpp:126-313`）。`reader==nullptr` 时用当前 `selected_item` 创建；`UP/DOWN` 翻页；`UPGLIDE` 打开 12 键覆盖层（`main.cpp:297-307`）；覆盖层内 `SELECT` 分派跳页/目录（208-221）/确认（222-231）/书库（232-247）/设置（248-260）；非覆盖层 `SELECT` 清屏删 reader 回主页（279-295）。
- **书库**：书库不直接开书，必须先经目录页（`main.cpp:623-631`），这是当前产品流程。
- **设置**：`handleSettingsPage`（`src/epub_screen.cpp:346-480`）处理触控开关、超时关机、全刷周期、蓝牙、阅读设置入口、确认返回；返回码 0/1/2 由 `main.cpp:843-860` 解读。
- **阅读设置**：`reading_settings_handle_action`（`reading_settings.cpp:366-428`）；退出时若来自阅读页则删 reader、重开、`restore_by_anchor`（`main.cpp:791-814`）。
- **天气**：`handleWeatherPage` / `handleWeatherCityPage`（`epub_screen.cpp:659-939`），依赖 `pan.c` / `wheather.c`。
- **系统页**：`draw_welcome_page`（923）/`draw_low_power_page`（938）/`draw_charge_page`（953）/`draw_shutdown_page`（968）。低电时 `handleUserInteraction` 直接忽略输入（742-746）。

### 2.4 事件与输入

- **动作枚举**：`src/boards/controls/Actions.h:5-22`，把"按键/手势/UI 语义/系统消息"混在一个枚举：`UP/DOWN/SELECT/UPGLIDE/PREV_OPTION/NEXT_OPTION/SELECT_BOX` 与 `MSG_DRAW_*`、`MSG_BATTERY_CHECK` 并列。
- **触摸设备层**：`SF32_TouchControls::tp_rx_indicate`（`SF32_TouchControls.cpp:38-417`）：
  - 旋转映射 `x = LCD_VER_RES_MAX - touch_data.y - 1; y = touch_data.x`（49-50），得到 0..757 × 0..1023 的逻辑坐标。
  - 上滑 >100px 且 `reader && !overlay_active` 时发 `UPGLIDE`（52-91）。
  - 然后按全局 `ui_state` switch（100-408），直接用 `g_area_array` 命中，并读写大量页面全局量（`book_index/toc_index/library_bottom_*` 等）；甚至直接调用 `reading_settings_set_current_item(i)`（386-406）。
  - 阅读页无覆盖层时用**硬编码矩形**判断左右翻页（236-245），中心区域不响应。
  - 书库/目录采用"第一次点选、第二次确认"的两段式（186-203、285-301）。
- **按键层**：`SF32_ButtonControls.cpp`。bc601 构建实际定义 `BSP_USING_BOARD_SF32_OED_EPD_V12`（`project/build_sf32-oed-epd_bc601_hcpu/rtconfig.h:5`），走单键分支（`SF32_ButtonControls.cpp:44-55`、`154-166`）：只初始化 `EPD_KEY1=34`，短按→`UP`，长按→`UPGLIDE`。`EPD_KEY_GPADC/KEY2/KEY3` 只存在于非 V12 分支。
- **主循环**：任何用户动作都走 `touch_controls->renderPressedState`（空实现）→ `handleUserInteraction` → 停字体预热 → 可能睡 SD → 状态栏 → `request_flush()` 整屏刷（`main.cpp:1150-1252`）。**一次点击至少一帧全屏刷，电池消息也会另刷**。

### 2.5 EPUB 引擎接口（必须保留/重点适配）

| 类 | 文件 | 关键接口（行号） | 说明 |
|---|---|---|---|
| `Epub` | `lib/Epub/EpubList/Epub.h:23-64` | `load()`（`Epub.cpp:228-254`，成功 true）、`get_title`、`get_cover_image_item`、`get_item_contents`, `get_spine_item`, `get_spine_items_count`, `get_toc_item(s)`, `get_spine_index_for_toc_index` | 每次 `get_item_contents` 都新开 `ZipFile` 并整文件解压到 PSRAM |
| `EpubReader` | `lib/Epub/EpubList/EpubReader.h:48-91` | 构造 `(EpubListItem&, Renderer*)`、`load/next/prev/jump_pages/render/set_state_section/preheat/continue_layout/has_pending_layout/save_anchor/restore_by_anchor`；overlay 系列 70-90 | **绑定全局 `EpubListItem&`**；内部持有 `Epub*`、`RubbishHtmlParser*`；`render()` 内部调用 `parser->render_page()` 并画页脚（`EpubReader.cpp:234-287`） |
| `RubbishHtmlParser` | `lib/Epub/RubbishHtmlParser/RubbishHtmlParser.h:62-83` | `layout(renderer, epub, target_pages)`、`layout_continue`、`is_layout_done`、`get_page_count`、`render_page`、`get_page_anchor`、`find_page_by_anchor` | 增量排版 + 32KB 后台线程（`EpubReader.cpp:79-84`）；页对象 `Page` 存行引用（`Page.h`） |
| `EpubList` | `lib/Epub/EpubList/EpubList.h:27-51` | `load("/")`（扫 `.epub`、解析标题、按标题排序）、`render()` | 渲染与数据耦合；每次渲染重新 `new Epub` 读封面（`EpubList.cpp:159-204`） |
| `EpubToc` | `lib/Epub/EpubList/EpubToc.h:27-53` | `load()`、`render()`、`get_selected_toc()` | 同样渲染与数据耦合 |
| `EpubListItem` | `lib/Epub/EpubList/State.h:10-17` | `path/title/current_section/current_page/pages_in_current_section` | 阅读位置的唯一载体，`EpubReader` 持引用 |

已知接口陷阱（新 UI 必须处理）：

1. **`EpubReader::load()` 返回值语义反转**（`EpubReader.cpp:115-133`）：内部 `if (epub->load()) { ... return false; } return true;` —— 成功返回 false。`EpubToc::load()` 同样反转（`EpubToc.cpp:45-62`）。所有现有调用方都忽略返回值。
2. **书末翻页会回卷**：`next()` 越过本章后 `current_section++` 并清 parser（`EpubReader.cpp:195-203`），`render()` 再解析时 `Epub::get_spine_item` 对越界索引会放宽到 0（`Epub.cpp:330-353`），导致从书末跳回第 1 节。
3. **页数在后台排版期间是估算值**：`update_page_count()` 在未排完时取 `page_count()-1`（`EpubReader.cpp:29-38`）。
4. **`render_page` 内部先 `clear_screen()` 再按粘滞 gray 标志决定是否额外 flush**（`RubbishHtmlParser.cpp:316-321`）。
5. **`EpubReader::render()` 自带页脚**"x页/y页"（`EpubReader.cpp:263-277`），新 UI 若不改引擎会与自绘页脚打架。
6. **`render_overlay()`（EpubReader.cpp:395-547）是 UI 逻辑**：12 键布局、`add_area`、跳页累积、中心属性，全部塞在引擎类里，新 UI 应移出。
7. **跨章节绝对页码不存在**：引擎按 spine 章节惰性排版，只有"本章第 x/y 页"，全局跳页需按目录近似或逐章扫描。

### 2.6 字体与设置

- `font_ft.c`：FreeType 字形 LRU 缓存上限 3MB（`font_ft.c:66-68`），从 `epub_mem` 6MB PSRAM 池分配；`epd_write_string` 每次 `rt_strdup` 一份字符串（`font_ft.c:458-467`，走系统堆）；`draw_char` 逐像素写 4bpp（`font_ft.c:363-394`）。
- 预热：`epd_font_ft_preheat_async` 复制整章 HTML 后开 16KB/优先级 25 线程扫字填缓存（`font_ft.c:493-549`），与主线程排版共用互斥锁。
- 外部字体：`FT_New_Face` 走 `ft_dfs_bridge.c` 的文件桥（64KB 低区 + 16×4KB LRU 槽，`ft_dfs_bridge.c:26-38`），避免大字体整入 PSRAM。
- `font_manager.c`：index 0 内置；`font_manager_select` 先清缓存再切字体，失败回退内置（`font_manager.c:103-138`）。
- `reading_settings.cpp`：字号 24..48、字重 0/1/2、行距 1.0..2.0、边距 5..20（`reading_settings.cpp:38-56`）；持久化 `/settings.cfg`（122-152）；启动加载（154-236）；应用时 `font_manager_select` + `epd_font_ft_set_size/bold/line_spacing` + `renderer->set_margin_left/right`（434-462）。
- **margin 是全局单例状态**：`renderer->set_margin_*` 在 UI、阅读引擎、设置页共 20 余处被改写（见 `main.cpp:211,235,254,291,643,655,912-914,1018-1020,1067,1135,1301`、`reading_settings.cpp:230-231,460-461`、`EpubReader.cpp:159`、`SF32_TouchControls.cpp:434,458`）。阅读排版依赖它，后台排版线程也会读它，是最大的隐藏耦合。

### 2.7 存储、电源、外设

- SD 卡：`SF32Paper::sleep_filesystem/wakeup_filesystem`（`SF32Paper.cpp:32-54`）直接开关卡电并 `msd_reinit()`。主循环按页面白名单决定是否睡卡（`main.cpp:1173-1180`），并在 500ms 超时时检查后台排版/预热是否在跑来保活 SD（`main.cpp:1256-1268`）。
- 电池：`ADCBattery` 定时器 → 队列 `MSG_BATTERY_CHECK` → 主循环读 ADC/百分比/充电（`main.cpp:1098-1127`）；低电、充电、恢复分别发 `MSG_DRAW_*` 页面消息。
- 超时：`TIMEOUT_SHUTDOWN_TIME=5`（`main.cpp:27`），既用于 5 小时强制关机循环（1058），又传给 `screen_init()`；但 `screen_init(int default_timeout_minutes)` 按"分钟"存（`epub_screen.cpp:92-96`），单位不一致，实际默认熄屏=5 分钟。`epub_screen.h:18-22` 注释又写"小时"。
- 深度睡眠：`prepare_to_sleep()` → `PowerDownCustom()`（`SF32Paper.cpp:116-132`）；无 UI 状态持久化（`hydrate` 路径失效，见 1.3）。
- 蓝牙/PAN：`pan.c` 服务在独立线程初始化（`main.cpp:77-91`），设置页 toggle 时异步启动并整屏刷（`main.cpp:1186-1246`）。
- 天气：`wheather.c` + `pan.c`，仅当 BT/PAN 连接时刷新（`epub_screen.cpp:701-706`）。

### 2.8 现有 UI 的可替换性判定

**纯 UI、可整体替换**：

- `epub_screen.cpp` 的 `render_main_page` / `render_settings_page` / `handleWeatherPage` / `handleWeatherCityPage`。
- `EpubList::render`（`EpubList.cpp:135-295`）、`EpubToc::render`（`EpubToc.cpp:68-204`）、`EpubReader::render_overlay`（`EpubReader.cpp:395-547`）。
- `reading_settings_draw`（`reading_settings.cpp:242-357`）。
- `UIRegionsManager.*` 全局区域表。
- `SF32_TouchControls` 中 `switch (ui_state)` 全部命中逻辑（`SF32_TouchControls.cpp:100-408`）。
- `main.cpp` 的 `handleEpub*` / `handleUserInteraction` / `back_to_main_page` / 系统页绘制。

**必须保留的引擎/板级接口**：

- `Renderer` 抽象与 `EpdiyFrameBufferRenderer` 绘制原语（`Renderer.h:27-64`）。
- `Epub` / `EpubReader` / `RubbishHtmlParser` 的公共方法（见 2.5 表）。
- `EpubListItem` 字段布局（位置持久化兼容）。
- `font_ft.h` / `font_manager.h` 全部 API。
- `Board` / `SF32Paper` / `SF32PaperRenderer` / `epd_display` / `ADCBattery` / `pan_service_*`。
- `epub_mem` PSRAM 池与 FreeType 钩子（`epub_mem.c:96-119`）。

### 2.9 现有实现问题清单（重写依据）

| # | 问题 | 证据 |
|---|---|---|
| 1 | 触控层内嵌页面语义，新增页面需改 `ui_state` + 全局数组 + 触控 switch | `SF32_TouchControls.cpp:100-408` |
| 2 | 区域坐标与绘制坐标不一致：区域表用内容坐标，触摸用屏幕坐标（margin_top=35、left=10 未补偿） | `UIRegionsManager.cpp:16-43` vs `main.cpp:1018-1020`、`EpdiyFrameBufferRenderer.h:146-155` |
| 3 | 粘滞 `needs_gray_flush` 导致每页渲染前多刷一次全白屏 | `EpdiyFrameBufferRenderer.h:25,100-110`、`RubbishHtmlParser.cpp:316-321` |
| 4 | `show_busy()` 打开文件/排版/等页时整屏刷沙漏，闪烁严重 | `EpdiyFrameBufferRenderer.h:69-86`；调用点 `EpubReader.cpp:121,141,181,245`、`EpubList.cpp:55,153`、`EpubToc.cpp:51`、`reading_settings.cpp:210,444` |
| 5 | 每次用户操作都重画状态栏并整屏 flush（即使只是翻一页） | `main.cpp:1247-1252`、`1183` |
| 6 | 进目录/书库/阅读设置时 `delete reader`，返回时重开重排版（慢） | `main.cpp:208-218,232-247,248-260,795-806` |
| 7 | `load()` 返回值反转 | `EpubReader.cpp:115-133`、`EpubToc.cpp:45-62` |
| 8 | 书末 `next()` 回卷到第 1 节 | `EpubReader.cpp:195-203`、`Epub.cpp:330-353` |
| 9 | "继续阅读"不更新 `selected_item`；从阅读页开目录用 `selected_item` 可能打开另一本书 | `main.cpp:768-781`、`215` |
| 10 | 超时单位不一致，默认熄屏 5 分钟而非注释的 5 小时 | `main.cpp:27,1056`、`epub_screen.cpp:64-96` |
| 11 | `hydrate()` 路径 `/fs/` 与挂载点 `/` 不符，且唤醒检测恒 false | `EpdiyFrameBufferRenderer.h:218,241`、`SF32Paper.cpp:210`、`SF32_ButtonControls.cpp:212-216` |
| 12 | `fill_rect(240)` 实为白色（0xF0），却被 `needs_gray` 当灰触发多刷 | `EpubReader.cpp:406`、`epd_driver.c:88-98`、`EpdiyFrameBufferRenderer.h:100-106` |
| 13 | 覆盖层 12 键按钮高 40-80px，触控误触率高；两段式确认反直觉 | `EpubReader.cpp:419-423`、`SF32_TouchControls.cpp:186-203` |
| 14 | 阅读页中心点击无响应；翻页区硬编码 10..200 / 550..750 | `SF32_TouchControls.cpp:236-245` |
| 15 | 单物理键（bc601）短按=UP、长按=UPGLIDE，语义与"确认/下一页"不一致 | `SF32_ButtonControls.cpp:44-55`、`154-166` |
| 16 | 阅读设置页每改一项就整页 `flush_display()` | `reading_settings.cpp:356`（`reading_settings_draw` 末尾） |
| 17 | 书库每页 4 本，每次翻页重新解析 4 个 epub 取封面 | `EpubList.cpp:18,159-204` |
| 18 | 书库最大 20 本（`MAX_EPUB_LIST_SIZE`），且 `is_loaded` 后不再重扫 | `State.h:5`、`EpubList.cpp:50-54` |

### 2.10 现有 `ui_new/` 原型评估

仓库根新增了 `ui_new/`（9 个文件，约 1300 行，未加入构建，`ui_new/README.md` 有完整说明）。它已经验证了以下概念，**应作为新 UI 的起点而不是丢弃**：

- `UiPage` 基类 + 固定深度页面栈 + 延迟出栈（`ui_new/ui_app.h:22-109`、`ui_new/ui_app.cpp:45-140`）：`IGNORED/HANDLED/POP` 语义清晰，回调内安全 `requestPop`。
- overlay 页面：`UiApp::tick` 自底向上绘制，`PageMenu` 只画面板（`ui_new/ui_app.cpp:142-189`、`ui_new/page_menu.cpp:82-167`）。
- 阅读页把正文交给 `EpubReader::render()`，页眉/页脚自绘并以绝对坐标覆盖（`ui_new/page_reader.cpp:43-131`）。
- README 已准确列出 10 条 TODO（书库数据、逐行接口、margin 覆盖、内部刷屏、假局刷、返回键、触控命中、菜单功能、状态栏迁移、overlay 重绘成本），与本文 2.9 的结论一致。

原型的不足（设计需补齐）：

1. 事件仍是 `UIAction`，没有触摸/滑动手势，`SELECT_BOX` 全部 `IGNORED`（`page_home.cpp:257-260`、`page_reader.cpp:202-204`）。
2. `UiApp::tick` 不区分普通页与 overlay，普通页也会把下层页面全部重画一遍（`ui_app.cpp:151-155`），浪费 CPU 且可能改坏下层状态。
3. 页面 `draw()` 里反复 `resetMargins()` / 改 margin，且 `PageReader::draw` 在调用 `EpubReader::render()` 前改 margin（`page_reader.cpp:53-57`），与后台排版线程存在竞态。
4. 没有刷新策略（`preferredRefresh()` 只是页面自报），没有全刷周期/防鬼影策略；`flush_area` 仍是整屏。
5. 没有书库数据层（`PageHome` 直接读 `EpubListState` 占位）、没有目录页、设置页、跳页、系统页、状态持久化。
6. `PageReader` 每帧都调 `m_reader->render()`，而该调用会 `clear_screen()` 重画正文；overlay 打开/关闭时正文被重画多次（README TODO 10）。
7. `PageMenu` 用 `std::string/std::function/std::vector`，每项菜单都会堆分配，菜单频繁开关需注意堆碎片（可接受，但建议静态化常用页）。

**建议**：把 `ui_new/` 迁入 `src/ui/`（或保留目录但加入构建），按本文模块清单扩成正式 UI；`ui_new` 的 `UiApp/UiPage/PageMenu` 直接演进，`PageHome` 拆成 Home + Library，`PageReader` 演进为 ReaderPage，新增事件、刷新、数据与服务层。

---

## 3. 新 UI 架构方案

### 3.1 设计原则

1. **单一事件入口**：所有输入/系统消息进入一个 `UiApp` 队列，由 App 统一翻译、分发、驱动重绘与刷屏；页面不直接接触设备回调、不直接 `flush_display()`。
2. **页面栈路由**：页面通过 `push/pop/replace/reset` 组织，禁止再新增全局 `ui_state` 分支；每个页面自包含绘制、焦点与命中区域。
3. **引擎对象与页面分离**：`EpubReader` 由 `ReadSession`（App 级单例）持有，页面只借用；进设置/目录/菜单不再销毁阅读会话。
4. **绘制与命中同源**：每个页面用同一个 `layout()` 生成 `UiRect` 列表，`paint()` 与 `hitTest()` 都使用它；坐标统一为**屏幕绝对坐标**（0..757, 0..1023），UI 绘制期间 `Renderer` 的 margin 恒为 0。
5. **一帧一刷**：一次事件处理最多一次 `flush_display()`；绘制只在帧末统一提交；禁止页面内部刷屏。
6. **刷新策略集中**：`RefreshPolicy` 根据页面/操作决定 FULL/PARTIAL、防鬼影计数、强制全刷时机；驱动周期设置与之对齐。
7. **单色优先**：常规 UI 只用 0/255（黑/白）与点阵抖动；灰度只用于封面/图片/全刷页面，避免"局部波形+灰度"造成鬼影。

### 3.2 分层与数据流

```
┌─────────────────────────────────────────────────────────────┐
│ src/ui/  UiApp（消息循环 / 页面栈 / 刷新提交）                  │
│   ├─ EventTranslator + GestureDetector  (原始输入→语义事件)     │
│   ├─ Router (push/pop/replace/reset, overlay 语义)             │
│   ├─ RefreshPolicy (FULL/PARTIAL/防鬼影)                       │
│   └─ Pages (Home/Library/Toc/Reader/Menu/Settings/Jump/...)     │
├─────────────────────────────────────────────────────────────┤
│ src/ui/services/                                              │
│   ReadSession   ── 包装 EpubReader + 排版几何 + 锚点 + 位置持久化 │
│   BookRepository── 扫书 + 元数据/封面缓存 + 最近阅读              │
│   SettingsStore ── /settings.cfg 兼容 + 新键值                   │
│   Connectivity  ── PAN/蓝牙/天气（后续）                         │
├─────────────────────────────────────────────────────────────┤
│ 现有引擎（不改或小改）                                           │
│   Epub / EpubReader / RubbishHtmlParser / TextBlock / ZipFile   │
│   Renderer / EpdiyFrameBufferRenderer                          │
│   font_ft / font_manager / ft_dfs_bridge / epub_mem            │
├─────────────────────────────────────────────────────────────┤
│ 板级（保留）                                                    │
│   Board / SF32Paper / SF32PaperRenderer / epd_display          │
│   ADCBattery / touch+button 设备层 / pan                       │
└─────────────────────────────────────────────────────────────┘
```

### 3.3 事件模型

新增 `src/ui/ui_event.h`，把"输入事件 / 系统事件 / 导航命令"从现有 `UIAction` 中解耦：

```cpp
enum class InputKind : uint8_t { KEY, TAP, LONG_PRESS, SWIPE, TOUCH_MOVE };
struct InputEvent {
  InputKind kind;
  uint8_t   key;          // 0=KEY1...
  int16_t   x, y;         // 逻辑屏幕坐标（0..757, 0..1023）
  int16_t   dx, dy;       // swipe 位移
  uint32_t  tick_ms;
};
enum class SystemKind : uint8_t {
  BATTERY_UPDATE, CHARGE_CHANGED, LOW_POWER, CHARGE_OK,
  IDLE_TIMEOUT, SHUTDOWN_DUE, BT_STATE, PAN_STATE, WEATHER_UPDATE,
  STORAGE_LOST
};
struct SystemEvent { SystemKind kind; int32_t a, b; };
```

- **触摸设备层保留**：`SF32_TouchControls` 仍负责 `rt_device_find("touch")`、坐标旋转、上下电；把 `tp_rx_indicate` 里的 `switch(ui_state)` 全部删除，改成记录 DOWN/UP 原始点并 `InputEvent` 入队。
- **手势识别放 UI 层**（`ui_gesture.cpp`）：TAP（位移 <12px、时长 <500ms）、LONG_PRESS（>700ms）、SWIPE（位移 >80px，四方向）、SWIPE_H 用于翻页、SWIPE_D 向下返回。现有阈值 100px（`SF32_TouchControls.cpp:32`）可作为初值。
- **按键映射**（bc601 只有单键，适配层可配置）：
  - 阅读页：短按 = 下一页；长按 = 打开阅读菜单。
  - 列表页：短按 = 焦点下移；长按 = 执行当前项。
  - 菜单：短按 = 焦点下移；长按 = 执行。
  - 全局：连续两次长按 = 返回（兜底）。触控必须覆盖全部功能，按键只是辅助。
- **系统消息**：电池定时器/充电中断保持现有行为（`ADCBattery` 发 `MSG_*`），在集成层翻译成 `SystemEvent` 入 UI 队列；PAN/天气同理。UI 队列元素改为 16 字节的 `UiMessage`，深度 ≥16（现有 `sizeof(UIAction)`、深度 10，`main.cpp:1011`）。
- **分发规则**：App 先处理系统事件（低电/充电/超时优先 push 系统页），否则交给栈顶页面 `handleEvent()`；`HANDLED` 后标脏，帧末统一绘制+刷新。旧 `UIAction` 可在 Phase 0 用适配器保留，Phase 2 后页面全部改为 `InputEvent`。

### 3.4 页面栈与导航

在 `ui_new` 的 `UiApp` 基础上扩展：

```cpp
enum class PageId {
  HOME, LIBRARY, TOC, READER, READER_MENU, JUMP,
  READING_SETTINGS, SETTINGS, WEATHER, WEATHER_CITY,
  SLEEP, LOW_POWER, CHARGING, SHUTDOWN, ERROR
};
class UiApp {
  bool push(UiPage*, const PageArgs& = {});
  bool pop();
  void popTo(PageId);          // 回到最近的某页（若不在栈中则 reset）
  void replace(UiPage*);       // 替换栈顶（书库→阅读可选）
  void reset(UiPage*);         // 清栈只留根
  void post(const InputEvent&);
  void post(const SystemEvent&);
  void renderFrame();          // 清屏(视 overlay) → paint → 状态栏 → flush 一次
};
```

导航约定：

| 从 | 动作 | 到 | 方式 |
|---|---|---|---|
| Home | 继续阅读 | Reader | push（ReadSession 已存在则复用） |
| Home | 书库 | Library | push |
| Library | 选书 | Toc | push（先目录后正文，保持现流程） |
| Toc | 选章 | Reader | replace（目录出栈，返回回书库） |
| Reader | 中心点击/长按 | ReaderMenu | push（overlay，不擦正文） |
| Reader | 左/右滑、左右点击 | 翻页 | 不换页，仅刷新 |
| ReaderMenu | 目录 | Toc | push |
| ReaderMenu | 阅读设置 | ReadingSettings | push |
| ReaderMenu | 书库 | Library | popTo(LIBRARY) |
| ReaderMenu | 点击面板外 | 关闭菜单 | pop（重画被覆盖的正文区） |
| Settings | 返回 | 上级 | pop |
| 任意 | 超时/低电/充电/关机 | 系统页 | App 直接 push/reset，并在 `SystemEvent` 恢复后回到原页 |

- **overlay 语义**：Page 增加 `bool transparentOnPush()`（对应 ui_new 的 `isOverlay`）。push overlay 时**不清屏**，只绘制面板；pop 时对下层页面整页重画（本帧一次）。这样打开菜单不重排、不重绘正文。
- **阅读会话不被页面销毁**：`ReadSession` 挂在 App；ReaderPage 的 `enter/leave` 只改可见性和焦点，不 `delete` reader。只有回书库/主页才 `close()`。
- **状态持久化**：`ReadSession::persist()` 在 500ms 空闲、翻页 2s 去抖、进菜单/设置/睡眠、关机前写入 `/reading.cfg`；字段复用 `EpubListItem`（path/section/page）。不要使用 RTC BKP7R（已被 boot 阶段写阶段码，`sf32-oed-epd_bc601/bc601_board_init.c`），避免覆盖诊断信息。

### 3.5 渲染与坐标约定

- **启动即清零 margin**：`UiApp` 初始化时 `set_margin_top/left/right/bottom(0)`。所有页面绝对坐标绘制，命中矩形同源，彻底消除现存 10/35px 偏差。
- **状态栏归 App**：顶部 0..40px，仅 App 绘制；只有在电量/蓝牙/标题变化时重画。页面不使用顶部 40px。
- **阅读页排版几何**：只有 ReaderPage/ReadSession 会在排版与正文绘制期间设置统一 inset（`left/right=用户边距`、`top=48`、`bottom=52`），并在返回非阅读页前恢复 0。由于 `RubbishHtmlParser` 的后台排版线程会读 `renderer->get_page_width/height`，切换页面必须 `ReadSession::pauseLayout()`（新增引擎方法，见 3.8），或保持阅读 inset 在会话期间不变。
- **布局与命中同源**：每页实现 `onLayout()` 生成 `std::vector<UiHit>{rect, id}` 与焦点数组；`paint()` 复用同一数组。触摸处理只做 `hitTest` + `id` 分派，不再按页面全局变量判断。
- **文本**：复用 `Renderer::draw_text/get_text_width/get_line_height`。UI 固定文案（按钮/标签）建议静态表 + 启动时测宽缓存，避免每次 `get_text_width` 触发字形光栅化（`font_ft.c:396-409` 会逐字 `rasterize_glyph`）。
- **颜色**：黑=0、白=255；分隔线用 `draw_rect(..., 0)` 1px；若需要"灰底"，用 25%/50% 点阵（两行黑一行白等）而不是 0x50，点阵在 12 帧局刷下更稳定。避免 240（=白）这类会被 `needs_gray` 误判的值。
- **图片**：封面/插图用 `draw_image`（JPEG/PNG 解码，`Renderer.cpp:41-50`），只在 FULL 帧使用；图片页前后各安排一次全刷。

### 3.6 刷新策略（RefreshPolicy）

现状：驱动只能在"每次 flush 全屏传输"的前提下，按计数选 FULL/PARTIAL（兜底表量级约 32/12 帧）。新 UI 的策略层先解决"什么时候刷、刷一次还是两次、何时强制全刷"：

```cpp
enum class RefreshKind : uint8_t { NONE, PARTIAL, FULL };
class RefreshPolicy {
  void request(RefreshKind);              // 同一帧内取最高级
  void forceFullNext();                   // 下帧必全刷
  RefreshKind commit(Renderer*);          // 帧末调用一次，返回并执行
  void setPartialPeriod(int n);           // 5/10/20/0(每次)
  int  partialSinceFull() const;
};
```

| 场景 | 刷新 | 说明 |
|---|---|---|
| 开机首帧、页面进入/退出、图片/封面、字体变化、睡眠/关机/低电 | FULL | 全刷波形（兜底表 32 帧量级）+ 闪白，视觉可接受 |
| 阅读翻页（纯文本） | PARTIAL | 局刷波形（兜底表 12 帧量级）；每 N 次（用户设置 5/10/20）或每次(0)自动升级 FULL |
| 菜单打开/关闭（黑白面板） | PARTIAL | 打开只画面板；关闭重画正文一次；若出现鬼影提前全刷 |
| 列表焦点移动/选择高亮 | PARTIAL | 只重画变化行；仍然整屏传输 |
| 状态栏电量/图标变化 | PARTIAL，合并 | 与最近一次交互合并，最多每 60s 一次 |
| 设置值修改 | PARTIAL（行内） | 文字/对勾变化 |
| 阅读设置应用（重排） | FULL | 重排后整页重画 |
| 睡眠唤醒 | FULL | 恢复上次页面或睡眠页 |
| 连续局刷计数达到阈值 | FULL | 由驱动计数或 RefreshPolicy 二者其一统一管理 |

实现注意：

- **只保留一套计数**：当前驱动已有 `reflesh_times % g_part_disp_times`（`epd_display.c:571-582`）。UI 的"每 N 次全刷"直接映射 `set_part_disp_times(N)`，不要在 UI 再计一套，否则双重全刷。
- **强制单次全刷**需要板级小补丁：新增 `SF32PaperRenderer::forceFullNext()`（临时把 `g_part_disp_times` 置 1 并 `reflesh_times=1`，flush 后恢复），或给驱动加 `epd_force_full_next()`。现有 `set_part_disp_times()` 会把计数重置为 1（`epd_display.c:531-535`），副作用要封装。
- **删除 `show_busy()` 的常规使用**：打开书/切章的首帧用"骨架屏 + 一次全刷"，不要沙漏；排版等待超过 300ms 才在状态栏显示"排版中"小字。
- **去掉 render_page 内部 flush**：`RubbishHtmlParser.cpp:316-321` 的 `has_gray()` 分支必须删除或改为由 UI 决定（见 3.8 补丁 1），否则每页双刷。
- **真·窗口局部刷新（Phase 4 预研）**：要改 `epd_display.c` 的 `CopyToMixedGrayBuffer`（344-416）按窗口行范围转换、`LCD_WriteMultiplePixels`（542-704）按窗口行发送，并处理旋转后的物理窗口映射；风险高，先以"整屏传输 + 波形局刷"满足体验。

### 3.7 页面清单与布局建议（758×1024）

统一：顶部状态栏 0..40；左右安全边 16；底部安全边 16。

| 页面 | 布局要点 | 主要交互 | 默认刷新 |
|---|---|---|---|
| **HomePage 首页** | 继续阅读卡片 y64..360（封面 144×192 + 书名 32px + 章节/进度）；下方 4 行入口（书库/阅读设置/系统设置/天气）每行 96px；底部提示 | 点卡片续读；点行进入；按键焦点移动 | FULL |
| **LibraryPage 书库** | 页眉"书库 · N 本"；3×3 封面网格（格 226×266，封面 144×192，书名 2 行 24px，底部 2px 进度）；底部 ‹ 页码 › 72px | 单击开书；滑动/底部按钮翻页；长按按需扩展（删除/详情） | FULL（封面页） |
| **TocPage 目录** | 页眉书名；10 行 × 84px，层级缩进 24px；当前章加粗+左侧竖条+右侧百分比；底部 ‹ 页码 › | 单击跳章；滑动翻页；返回书库 | FULL（整页文字） |
| **ReaderPage 阅读** | 状态栏 40；正文 inset：上 48、下 52、左右=用户边距(默认 12)；页脚"第 x/y 页 · 章名"+2px 进度线；左 0..180 上一页、右 578..758 下一页、中间打开菜单 | 左右点击/滑动翻页；单击中心/长按开菜单；上滑也可开菜单 | PARTIAL |
| **ReaderMenuPage 阅读菜单** | overlay 面板 y620..1024：进度条+"跳转"；4 按钮（目录/阅读设置/书库/全刷周期）；底部提示；点击面板外关闭 | 进度/跳页/目录/设置/回书库 | PARTIAL |
| **JumpPage 跳页** | 顶部显示"本章 第 x/y 页"；数字键盘 3×4（键 180×110）输入目标页；底部取消/确认 | 数字输入；确认跳转（仅本章；跨章走目录） | FULL 或 PARTIAL |
| **ReadingSettingsPage 阅读设置** | 7 行×92px：字体/字号/字重/行距/边距/全刷周期/应用并返回；右侧 `< 值 >`；改动先暂存，应用时统一重排 | 点箭头改值；应用保存+锚点恢复 | FULL（应用后） |
| **SettingsPage 系统设置** | 8 行×92px：触控开关/超时熄屏/全刷周期/蓝牙/阅读设置/存储信息/关于/返回；开关行右侧 ON/OFF 方块 | 行内切换；蓝牙异步显示"启动中" | PARTIAL |
| **WeatherPage / CityPage** | 复用现有卡片，重排为 758 宽；数据来自 `wheather.c` | 返回/刷新/城市选择 | FULL |
| **SleepPage（替换 WELCOME）** | 居中时间 96px、日期、当前书名、"轻触唤醒"；不显示大图 | 任意输入唤醒并回原页 | FULL |
| **LowPower/Charging/Shutdown** | 现有图标重排；低电禁用普通输入；充电页自动刷新电量 | 充电状态变化/长按开机 | FULL |
| **ErrorPage** | SD 缺失/书籍损坏/字体加载失败；显示原因与返回 | 重试/回主页 | FULL |

阅读尺寸估算：字号 32px、行距 1.2 时行高约 38-46px；正文可用高 `1024-40-52-8=924`（约 20-24 行），可用宽 `758-2*12=734`（约 22 个汉字/行），单页约 450-550 字。首页/列表字体 24-28px 以降低光栅化压力。

### 3.8 与引擎的适配（Services）

#### 3.8.1 ReadSession（`src/ui/services/read_session.*`）

职责：持有 `EpubReader` 与其 `EpubListItem`，管理排版几何、锚点、位置持久化、书末判定。

建议 API：

```cpp
class ReadSession {
public:
  bool open(int book_index, const BookMeta& meta);  // 构造 EpubReader，不进 UI
  void close();
  EpubReader* reader();
  EpubListItem& item();
  bool nextPage(); bool prevPage();                  // 含书末保护
  bool atBookEnd() const;                            // 需要新增引擎方法
  void gotoSection(int spine_index);                 // set_state_section + 重载
  bool jumpWithinSection(int target_page);
  void saveAnchor();
  bool restoreAnchor();
  void applyTypography(const Typography&);           // save_anchor → 切字体/字号 → relayout → restore
  void pauseLayout(); void resumeLayout();           // 新增引擎方法
  void setInset(int l, int t, int r, int b);         // 只在会话内固定
  void persist(); void schedulePersist();            // 去抖落盘 /reading.cfg
};
```

`ReadSession` 必须消化引擎陷阱：

- `load()` 返回值反转：忽略返回值，改用 `reader->has_pending_layout()` / `render()` 成功性判断；或新增 `EpubReader::open_book() bool`。
- 书末：`atBookEnd()` 用 `epub->get_spine_items_count()` + 当前节页数判断，在 ReaderPage 里显示"全书完"对话框，不调用 `next()`。
- 排版进行中：UI 显示"…"而不是最终页数；翻页时若下一页未排完，可先用引擎的等待逻辑（`EpubReader::next()` 内已有等待，174-193），但要在状态栏提示。
- 进设置/菜单不销毁 reader；只有回书库才 `close()`。

#### 3.8.2 BookRepository（`src/ui/services/book_repo.*`）

- 扫 `/` 下 `.epub`（沿用 `EpubList` 的扩展名过滤与标题排序，`EpubList.cpp:62-103`），但把结果存 `BookMeta`（path/title/cover_item/last_section/last_page/percent），最多 100 本。
- **元数据缓存**：首次扫描后写 `/reading/books.idx`（文本行：path|title|mtime|size），启动时校验 mtime/size，未变则跳过打开 epub。避免现在每次开机解析全部 zip。
- **封面缓存**：首次显示某书时解码封面到 `/reading/covers/<hash>.raw`（4bpp，144×192 ≈ 13.8KB），内存中 LRU 缓存 3 张；避免每次列表渲染都 `new Epub + get_item_contents + JPEG/PNG 解码`（`EpubList.cpp:159-204`）。
- 打开书：`ReadSession::open(index, meta)`；目录页也可用 `Epub` 元数据（TOC 已由 `Epub::load` 解析）。

#### 3.8.3 SettingsStore（`src/ui/services/settings_store.*`）

- 兼容现有 `/settings.cfg` 键：`font_name/font_size/bold/line_spacing/margin`（`reading_settings.cpp:131-141`），并新增 `refresh_period/timeout_minutes/touch_enabled/bluetooth_enabled/last_book/last_section/last_page`。
- 迁移 `reading_settings_load/save/apply` 逻辑（154-236、122-152、434-462），把"应用"从页面剥离；UI 只调用 `SettingsStore::applyTypography(ReadSession&)`。
- 设置项枚举 `SettingsItem`（`type.h:5-12`）废弃，改用页面内静态行表。

#### 3.8.4 最小引擎/板级补丁清单（建议随 Phase 0-2 分批提交）

| # | 文件:行 | 补丁 | 目的 |
|---|---|---|---|
| 1 | `lib/Epub/RubbishHtmlParser/RubbishHtmlParser.cpp:316-321` | 删除 `has_gray()` 内部 flush；`clear_screen()` 保留 | 消除每页双刷 |
| 2 | `src/boards/SF32PaperRenderer.h:145-160`（hydrate 附近）/flush 后 | `needs_gray_flush = false`复位 | 消除粘滞标志 |
| 3 | `lib/Epub/EpubList/EpubReader.h:48-62` + `.cpp` | 新增 `bool open_book()`（正语义）、`bool at_book_end()`、`void pause_layout()/resume_layout()`、`void set_footer_enabled(bool)` | 适配 ReadSession；页脚改由 UI 画 |
| 4 | `lib/Epub/EpubList/EpubReader.cpp:263-277` | 页脚受 `footer_enabled` 控制 | 避免与 ReaderPage 页脚重叠 |
| 5 | `src/boards/SF32PaperRenderer.h:118-144` | 新增 `force_full_next()`；`flush_area` 注释明确"当前等于整屏" | 刷新策略可强制全刷 |
| 6 | `lib/Epub/EpubList/EpubReader.cpp:115-133` | 修正/新增 load 返回值（保留旧 `load()` 兼容旧 UI） | 消除调用方困惑 |
| 7 | （可选 Phase 4）`src/boards/display_dbi/epd_display.c:344-416,542-704` | 支持窗口转换与窗口行发送 | 真·局部刷新 |

> 补丁 3/4 尽量在 Phase 2 前完成；其余补丁不得改变旧 UI 行为（默认参数保持兼容），便于 `#ifdef UI_NEXT` 双轨回滚。

### 3.9 文件级模块划分（建议最终结构）

将 `ui_new/` 迁入 `src/ui/`（`src/SConscript:17-21` 会自动递归含 `SConscript` 的子目录），保留其 `UiApp/UiPage/PageMenu` 思路：

```
src/ui/
├── SConscript                     # DefineGroup('ui', Glob('*.cpp') + pages/*.cpp ...)
├── ui_app.h / ui_app.cpp          # 页面栈、事件队列、帧循环、状态栏（演进自 ui_new/ui_app.*）
├── ui_page.h                      # UiPage 基类：layout/paint/event/refresh/overlay
├── ui_event.h / ui_event.cpp      # InputEvent/SystemEvent/UiMessage；旧 UIAction 适配器
├── ui_gesture.h / ui_gesture.cpp  # TAP/LONG/SWIPE 识别
├── ui_refresh.h / ui_refresh.cpp  # RefreshPolicy
├── ui_theme.h                     # 尺寸、黑白灰常量、字体档位、触控最小尺寸
├── ui_widgets.h / ui_widgets.cpp  # StatusBar、ListMenu、Button、ProgressBar、Dialog、文字截断
├── services/
│   ├── book_repo.h / book_repo.cpp
│   ├── read_session.h / read_session.cpp
│   ├── settings_store.h / settings_store.cpp
│   └── connectivity.h / connectivity.cpp   # Phase 3 之后接 PAN/天气
├── pages/
│   ├── home_page.h / home_page.cpp
│   ├── library_page.h / library_page.cpp
│   ├── toc_page.h / toc_page.cpp
│   ├── reader_page.h / reader_page.cpp
│   ├── reader_menu_page.h / reader_menu_page.cpp
│   ├── jump_page.h / jump_page.cpp
│   ├── reading_settings_page.h / reading_settings_page.cpp
│   ├── settings_page.h / settings_page.cpp
│   ├── system_pages.h / system_pages.cpp   # Sleep/LowPower/Charging/Shutdown/Error
│   └── weather_page.h / weather_page.cpp   # Phase 4 可选
└── adapters/
    └── input_adapter.h / input_adapter.cpp # touch/button 设备消息 → InputEvent
```

现有文件处置：

| 现有文件 | 处置 |
|---|---|
| `src/main.cpp` | 缩为 `boot → board/fs/font/battery/controls init → UiApp.run()`；保留系统级常量与 `PowerDownCustom` 调用 |
| `src/epub_screen.cpp/.h` | 删除（功能迁移到 pages/settings_store） |
| `src/reading_settings.cpp/.h` | 页面函数废弃；持久化/应用迁移到 `settings_store`；头文件保留过渡期 |
| `src/UIRegionsManager.*` | 删除；由页面 layout/hitTest 取代 |
| `src/type.h` | `AppUIState/SettingsItem` 删除 |
| `src/boards/controls/Actions.h` | 保留 `UIAction` 供旧代码/过渡；新增事件枚举在 `ui_event.h` |
| `src/boards/controls/SF32_TouchControls.*` | 保留设备打开/旋转/上下电；删除页面 switch 与全局区域引用；新增 `setRawMode(bool)` 发 `InputEvent` |
| `src/boards/controls/SF32_ButtonControls.*` | 保留初始化；消息改为 `InputEvent{KEY,...}` |
| `src/boards/SF32PaperRenderer.h/.cpp` | 保留；补丁 2/5 |
| `lib/Epub/...` | 保留；补丁 1/3/4/6 |
| `ui_new/` | 原型保留或迁入 `src/ui/` 后删除；不参与构建 |

---

## 4. 实施计划

### Phase 0 — 骨架与系统页（1 周）

**任务**

1. 建立 `src/ui/` 骨架：`ui_app`、`ui_page`、`ui_event`（UIAction 适配版）、`ui_theme`、`ui_widgets`（StatusBar 最小集）、`SConscript`。
2. 迁移 `ui_new` 的页面栈/延迟出栈/overlay 逻辑；修复 `tick`：非 overlay 只画栈顶，overlay 画"下层一次 + 面板"。
3. 统一坐标契约：App 启动 margin=0；页面绝对坐标；实现 `layout()+hitTest` 基础设施。
4. 实现 HomePage（暂用 `EpubListState` 占位）、Sleep/LowPower/Charging/Shutdown/Error 系统页。
5. `main.cpp` 增加 `#ifdef UI_NEXT`：board/fs/font/battery/controls 初始化后进入 `UiApp::run()`；旧路径原样可编译。
6. 触摸适配器：新 `setRawMode` 发 `InputEvent`（TAP/SWIPE/LONG），删除 `ui_state` switch 的编译分支。
7. 刷新：`RefreshPolicy` 最小实现 + 一次事件一刷；状态栏只在值变化时重画。

**验收**

- 真机开机进入新首页；电量/蓝牙图标正确；四个系统页可进可回。
- 触控命中误差 ≤2px（含状态栏下方目标）；同一位置连续点击判定一致。
- 一次点击只出现一次 `flush_display` 日志；`show_busy` 不再被常规操作调用。
- 旧 UI 路径仍可编译启动（回滚开关有效）。
- 深度睡眠/关机路径与原固件一致。

**风险**：初始化顺序（字体管理器必须先于 UI）、旧代码符号冲突（用宏隔离）、触摸中断上下文入队溢出（队列 32 深度）。

### Phase 1 — 书库与目录（1-2 周）

**任务**

1. `BookRepository`：扫描 `/`、扩展名过滤、标题排序（复用 `EpubList.cpp:62-103` 逻辑）、`/reading/books.idx` 缓存、封面缓存与 LRU。
2. LibraryPage：3×3 封面网格、分页、选中框、单击开书；封面解码失败显示占位。
3. TocPage：目录分页（10 行）、层级缩进、当前章标记、跳章。
4. 书库空态/坏书/SD 缺失错误页（替换 `EpubList.cpp:107-120` 的 10 秒后 `RT_ASSERT`）。
5. 删除对 `EpubList::render` / `EpubToc::render` 的调用（旧 UI 保留）。

**验收**

- 20 本书首次扫描 ≤20s、二次启动（缓存命中）≤3s（目标值，真机校准）。
- 书库翻页只解码当前页封面；连续翻 10 页内存回到基线（PSRAM ±64KB）。
- 打开坏 epub 不崩溃、不 10 秒卡死，显示错误并返回。
- 目录跳章正确进入对应 spine；返回书库保留选中位置。

**风险**：ZipFile 解压整文件到 PSRAM（`ZipFile.cpp:45`）导致大封面/大 HTML OOM；`Epub::load` 在失败时延时 10s（`Epub.cpp:244-253`）；中文文件名/路径长度；封面缓存写 SD 时卡电被睡。

### Phase 2 — 阅读页与阅读会话（2-3 周）

**任务**

1. `ReadSession`：打开/关闭、翻页、书末判定、锚点、位置去抖持久化、排版暂停/恢复。
2. ReaderPage：正文 inset、页眉/页脚、左右点击/滑动翻页、中心/长按开菜单；删除引擎页脚（补丁 3/4）。
3. ReaderMenuPage：进度/跳页/目录/设置/回书库；overlay 打开不重画正文，关闭只重画一次正文。
4. JumpPage：本章页码输入与跳转；跨章提示走目录。
5. 修复双刷（补丁 1/2）；启用 `RefreshPolicy` 的 PARTIAL/FULL 映射到 `set_part_disp_times`。
6. 书末"全书完"对话框；书签/最近阅读位置。
7. 阅读中后台排版空闲轮询、SD 保活策略从旧 main 迁移。

**验收**

- 开机续读恢复到上次章节/页码（±1 页内）；关机重启同样成立。
- 翻页无白屏预刷（日志只有一次刷屏）；PARTIAL 每 N 次出现一次 FULL 的节奏与设置一致。
- 书末不回到第 1 节，显示"全书完"。
- 进目录/菜单/设置再返回，未发生 `EpubReader` 重建（日志无 parse section 重入）。
- 连续翻 200 页无崩溃；PSRAM 空闲 ≥1.5MB（目标）。
- 首章首次打开 ≤5s（32px 字体、后台排版启动）。

**风险**：`EpubReader::next()` 在未排完章节内的等待阻塞（174-193）；字号大时章节页数多、排版耗内存；`render_page` 的 `clear_screen` 与 UI 页眉页脚覆盖顺序；章节超长导致 `std::vector<Page>`/TextBlock 峰值；SD 睡卡期间翻页（需在 `next/prev` 前 wake）。

### Phase 3 — 菜单与设置（1-2 周）

**任务**

1. ReaderMenuPage 完整化 + ReadingSettingsPage 重写（字体/字号/字重/行距/边距/全刷周期/应用）。
2. `SettingsStore`：兼容老 `/settings.cfg`，新增键；应用流程：保存锚点 → `font_manager_select`/`epd_font_ft_set_*` → 重排 → `restore_by_anchor` → FULL 刷。
3. 系统设置页：触控开关、超时熄屏（分钟语义修正）、全刷周期、蓝牙（异步服务化）、关于/存储信息。
4. SleepPage 唤醒回到原页（修复旧 bug：WELCOME 只能回主页，`main.cpp:1156-1162`）。
5. 低频系统消息合并（电池 60s 节流、蓝牙状态变化）。

**验收**

- 字体/字号/行距/边距修改后阅读位置保持 ±1 页；设置持久化，重启后生效。
- 蓝牙打开不阻塞 UI（启动中提示，完成后图标更新）；关闭立即生效。
- 超时熄屏默认 5 分钟、可配 5/10/30/60/不关机；唤醒回原阅读页。
- 设置页所有操作无 `show_busy` 全屏闪烁；翻页/菜单/电源策略不退化。

**风险**：重排期间用户输入（需禁用或排队）；外置字体从 SD 加载时睡卡；`font_manager_select` 失败回退后的 UI 状态一致性；内存峰值（字体缓存 3MB + 排版）。

### Phase 4 — 打磨与驱动级局刷预研（2-3 周）

**任务**

1. 真·窗口局部刷新预研（`epd_display.c` 窗口转换/发送），默认关闭，AB 测试。
2. 防鬼影策略：连续局刷后自动全刷、阅读 N 页后全刷、静态界面 10 分钟全刷。
3. 天气页迁移（PAN/`wheather.c`），蓝牙/天气状态服务化。
4. 状态栏时钟（如 RTC 可用）、阅读统计、字号快速调节（A-/A+）。
5. 深睡截图/状态恢复（修复 hydrate 路径或自建 `/reading/last_frame.z`）。
6. 性能与功耗基线：开机时间、翻页时间、待机电流、PSRAM 水位。

**验收（目标值，真机基线校准）**

| 指标 | 目标 |
|---|---|
| 冷启动到首页 | ≤6s |
| 打开书籍（缓存命中） | ≤3s |
| 阅读翻页（PARTIAL） | ≤800ms |
| 强制全刷（FULL） | ≤2.5s |
| 菜单打开 | ≤500ms（不重排正文） |
| 字体切换 + 重排（单章） | ≤5s |
| 阅读中 PSRAM 余量 | ≥1.5MB |
| 连续翻页 1000 次 | 无崩溃、无明显残影 |

**风险**：驱动时序改动导致花屏/伤屏（只动缓冲转换、不动电压时序，逐行 AB）；局部窗口与旋转映射错误；电量策略回归。

### 阶段依赖与回滚

- Phase 0/1 可并行准备数据层；Phase 2 依赖补丁 1/3/4；Phase 3 依赖 ReadSession 稳定。
- 全程保留 `UI_NEXT` 编译开关：新 UI 出问题时切回旧 `main_task` 路径，设置文件格式保持向后兼容（老键不变，新键可选）。
- 每阶段结束在真机上跑 30 分钟浸泡：开机→书库→目录→阅读→菜单→设置→睡眠→唤醒→关机。

---

## 5. 风险登记

| 风险 | 影响 | 缓解 |
|---|---|---|
| 刷屏闪烁/双刷 | 体验差、耗时 | 补丁 1/2；一次事件一刷；避免 show_busy；菜单仅画面板；全刷只用于页面切换与图片 |
| 局刷假象（整屏传输） | 与真局刷体验差距 | 先优化"刷不刷"；Phase 4 再做窗口传输；UI 预留 `flush_area` 调用 |
| 字体光栅化慢 | 打开/重排卡顿 | 后台预热（font_ft.c:529）；字形缓存 3MB；固定 UI 文案测宽缓存；字号默认 32 而非 40+ |
| PSRAM 紧张/碎片 | 大章节 OOM | 6MB 池（epub_mem.c:6-18）+ 3MB 字形缓存上限；打开书时检查 zip 内 HTML 解压尺寸；及时释放 parser/HTML；避免每帧 `new Epub` |
| 后台排版与 UI margin 竞态 | 排版宽度错乱 | 会话期间固定 inset；菜单/设置页打开前 `pause_layout()`；不跨页面改 margin |
| SD 睡卡时访问 | 打开书/字体加载失败 | `ReadSession`/`BookRepository` 访问前 `wakeup_filesystem()`；后台排版/预热期间保活（沿用 main.cpp:1256-1268 策略） |
| 单键 + 触控可达性 | 某些功能无法触达 | 触控覆盖全部功能；单键短/长映射；菜单内提供"返回" |
| 状态持久化与掉电 | 丢阅读位置 | 翻页去抖写 `/reading.cfg`；关机前强制 persist；不要借用 RTC BKP7R |
| 引擎陷阱（load 反转、书末回卷） | 崩溃/错书 | ReadSession 封装；at_book_end 保护；单测覆盖 |
| 驱动窗口局刷风险 | 花屏/伤屏 | 默认关闭；只改数据转换；逐行校验；保留旧 flush |
| 旧 UI 回滚 | 新 UI 严重问题时 | `UI_NEXT` 宏双轨；设置格式兼容；不删除旧文件直到验收 |

---

## 6. 附录

### A. 关键符号行号索引

**main.cpp**
- 状态/全局：`ui_state` 61、`epub_list_state` 63、`epub_index_state` 65、`g_last_read_index` 68、锚点 71-74、`library_bottom_*` 109-118、`ui_queue` 121
- 页面处理：`handleEpub` 126-313（覆盖层目录 208-221、确认跳页 222-231、书库 232-247、阅读设置 248-260、退出 279-295、UPGLIDE 297-307）、`handleEpubTableContents` 315-482（进阅读 464-474）、`handleEpubList` 485-639（进目录 623-631）
- 状态栏/系统页：`draw_battery_level` 641、`draw_status_bar` 703、`draw_bluetooth_status` 715、`draw_welcome_page` 923、`draw_low_power_page` 938、`draw_charge_page` 953、`draw_shutdown_page` 968
- 主控：`handleUserInteraction` 740-867、`request_flush` 870-874、`back_to_main_page` 895-921、`main_task` 988-1306（字体初始化 1003、队列 1011、margin 1018-1020、控件 1023-1024、初始绘制 1035-1043、`screen_init` 1056、主循环 1058、电池 1075-1149、用户操作 1150-1252、SD 策略 1256-1268、关机 1298-1305）

**epub_screen.cpp**
- 全刷选项 22-55；超时 63-102；主页 110-215；设置页 218-480；天气 659-939

**reading_settings.cpp**
- 选项表 38-56；保存 122-152；加载 154-236；绘制 242-357；按键 366-428；应用 434-462

**渲染/驱动**
- `EpdiyFrameBufferRenderer.h`：构造 45-65、`show_busy` 69、`show_img` 88、`needs_gray` 100、`draw_text` 125、`draw_rect` 146、`fill_rect` 151、`clear_screen` 185、页面尺寸 189-198、`get_line_height` 204、`dehydrate` 210、`hydrate` 238
- `SF32PaperRenderer.h`：帧缓冲 15-29、构造 39-75、`flush_display` 118-124、`flush_area` 133-144、`hydrate/reset` 145-169
- `epd_display.c`：全局计数 95-96、混合缓冲 101-103、`CopyToMixedGrayBuffer` 344、`set_part_disp_times` 531-539、`LCD_WriteMultiplePixels` 542-704、模式选择 571-582、TPS 560-564/684-687、计数自增 692、驱动表 738-755
- `epd_configs_opm060d.c`：兜底 FULL 表 69-71（32 帧）、PARTIAL 表 72-73（12 帧）；C 表取帧 83-99；bin 分支 138-162
- `epd_driver.c`：旋转 49-70、4bpp 像素 72-98、矩形 183-196

**输入**
- `SF32_TouchControls.cpp`：坐标 49-50、滑动 52-91、状态 switch 100-408、构造 418-429、上下电 437-455
- `SF32_ButtonControls.cpp`：V12 单键分支 44-55、初始化 154-166
- `Actions.h`：枚举 5-22
- `UIRegionsManager.h/.cpp`：`MAX_AREAS=30` 16、实现 9-43

**引擎/字体/内存**
- `EpubReader.h`：API 48-91；`EpubReader.cpp`：load 115-133、parse 135-172、next 174-204、prev 206-232、render 234-287、页脚 263-277、布局线程 44-109、锚点 353-389、overlay 395-547、jump_pages 561-604
- `RubbishHtmlParser.cpp`：layout 250-283、layout_continue 287-311、render_page 316-345、layout_one_block 205-245
- `Epub.h:23-64`；`Epub.cpp`：`load` 228-254、`get_item_contents` 312-324、`get_spine_item` 330-353
- `State.h:10-36`；`EpubList.cpp`：load 48-133、render 135-295；`EpubToc.cpp`：load 45-62、render 68-204
- `font_ft.c`：缓存 58-105、`rasterize_glyph` 267-332、`epd_write_string` 458-467、预热线程 493-549
- `font_manager.c`：init 58-91、select 103-138；`ft_dfs_bridge.c` 缓冲 26-38
- `epub_mem.c`：池 6-30、FreeType 钩子 96-119
- `SF32Paper.cpp`：SD 睡/醒 32-54、电源 55-115、prepare 116-132、renderer 133-154、文件系统 155-222、控件创建 227-243

**ui_new 原型**
- `ui_new/ui_app.h:31-109`、`ui_new/ui_app.cpp:45-189`
- `ui_new/page_home.cpp:106-233`、`ui_new/page_reader.cpp:43-231`、`ui_new/page_menu.cpp:82-210`
- `ui_new/README.md`（构建方式与 10 条 TODO）

### B. 现有行为陷阱速查

1. `EpubReader::load()` / `EpubToc::load()` 成功返回 false。
2. `get_spine_item()` 越界钳到 0，书末翻页回卷。
3. `needs_gray_flush` 永不复位，每页多刷一次白屏。
4. `fill_rect(240)` 实际是白色，但仍触发 gray 标志。
5. 区域坐标是内容坐标，触摸是屏幕坐标，默认偏移 (10,35)。
6. 进目录/书库/阅读设置会销毁并重建 reader。
7. "继续阅读"与 `selected_item` 分叉，目录可能打开另一本书。
8. 超时单位混用，默认熄屏 5 分钟。
9. `hydrate` 路径 `/fs/...` 不存在，且唤醒检测恒 false。
10. `render_page` 内部 `clear_screen()`，任何覆盖式页眉页脚必须在它之后画。
11. `show_busy()` 会立即整屏刷；文件打开/排版/等页都会触发。
12. bc601 构建走 V12 单键分支，只有 KEY1 可用。
13. `Epub::load` 失败会 `rt_thread_delay(10s)` 后断言（`Epub.cpp:244-253`）。
14. 书库最多 20 本，`is_loaded` 后不再重扫。
15. `Renderer` margin 是全局单例状态，后台排版线程也读它。

### C. 决策记录（ADR 摘要）

- **ADR-1 页面栈 vs 保留状态机**：选择页面栈。理由：页面数量增长、返回路径复杂、触控命中需要页面私有状态；状态机无法安全表达"阅读会话跨页面存活"。
- **ADR-2 引擎不动 vs 重写引擎**：选择"引擎基本不动 + 6 处最小补丁"。理由：解析/排版/字体链路已在真机跑通，重写风险远大于收益。
- **ADR-3 局部刷新**：先做刷新策略，不做窗口传输。理由：板级 `flush_area` 目前等同整屏，驱动改造属于独立高风险项。
- **ADR-4 灰度使用**：常规 UI 纯黑白 + 点阵；灰度只用于全刷页面。理由：局刷波形帧数少，对灰度过渡不友好，易鬼影。
- **ADR-5 触控架构**：设备层只产原始坐标，页面层自建命中区域。理由：消除现有触控层对 `ui_state`/全局数组的硬编码。
- **ADR-6 起点**：以 `ui_new/` 原型为起点演进，而不是从零开始。理由：页面栈/延迟出栈/overlay 已验证，README 的 TODO 与本文问题清单一致。
