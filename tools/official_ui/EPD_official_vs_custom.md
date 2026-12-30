# BC-601 官方固件 vs 自研固件：EPD 流畅度 / 清晰度 / 残影 差异分析

> 分析日期：2026-12-12
> 对象：官方 v2.4.1（`hcpu.axf` + `ER_IROM1.bin` + `epdui.bin`/`dyn.bin`）与自研 `firmware-sifli`
> 方式：静态反汇编 + 波形数据逐字节比对 + 源码核对；未接设备、未刷机、未改仓库源码
> 证据等级：**高**=反汇编/数据直接证实；**中**=由配置/符号/命名推断；**低**=待设备验证

---

## 0. 摘要

### 最重要的 5 个差异

1. **波形数据版本不同（清晰度/残影的首要原因，证据等级：高）**
   官方运行时是 **CSV 模式、32 帧**（`WAVEFORM_FILE_LOAD_MODE=2`，`DEFAULT_WAVEFORM_FRAME_COUNT=32`）。
   自研内置的是从官方 **bin（30 帧）** 解出的表。两者不是同一套波形：
   - 官方 CSV 全刷 / partial32 的 `0→15`（黑→白）净驱动为 **+15 个推白脉冲**；
   - 自研（=官方 bin）只有 **+10**。
   差异集中在 `new=15` 的 16 个转移上，每个多 1~5 个推白脉冲。这直接决定白底够不够白、黑字够不够黑，以及白转黑后残留是否被推干净。

2. **全刷被做成"双 pass"（流畅度/残影，证据等级：高）**
   自研 `epd_display.c:699-796` 在全刷时执行 `clear_pass` 两遍，每遍都是 30 帧 → **一次全刷 60 帧**；官方单遍 32 帧。
   且 `epd_display.c:708` 的掩码 `&= 0x0F0F0F0F` 与注释"新像素置 0、旧帧值保留"相反：它保留的是 **new**、清掉的是 **old**，等于强制对所有像素使用"从黑出发"的全刷波形，丢弃真实的 old→new 转移。第二遍则是 content→content 的对角波形（又一次整屏闪烁）。净效果：**全刷时间约 2 倍、闪两次、转移历史被丢弃**。

3. **UI 渲染与刷屏调度完全不同（流畅度的首要原因，证据等级：高）**
   - 官方：LVGL 渲染 + **EPIC GPU 渲染任务**（`drv_epic_render_msg_commit @0x2004fe88`、`drv_epic_init @0x2004f34c`、`drv_epic_alloc_op`、letter pool），LVGL 只失效重绘，flush 传**脏矩形**（`lcd_flush_new_api @0x20052340` → `partial_done_cb @0x200544b0` → `drv_lcd_fb_write_send @0x200505d8`），驱动只转换脏区（`0x200418c0` 分支按 X0/Y0/X1/Y1）。
   - 自研：**阅读器 UI 不使用 LVGL、不使用 GPU 渲染任务**（`src/ui` 与 `main.cpp` 中 `lv_` 出现次数为 0；`main.map` 中无 `drv_epic_render_msg_commit`/`lcd_flush_new_api`/`lv_gpu` 符号；EPIC 仅用于逐行波形 LUT），是自绘即时模式渲染器，`m_dirty` 为布尔量，任何变化都**整页重绘**（`ui_app.cpp:176-201`），再**整屏 758×1024 快照 + 整屏转换 + 整屏 30 帧扫描**（`SF32PaperRenderer.h:115-132`、`213-229`）。驱动源码自己注释：逐像素路径整屏填充约 **900 ms**（`lib/epdiy/epd_driver.c:43-44`）。

4. **全刷周期 10 vs 40（流畅度，证据等级：中-高）**
   官方 `epdui.bin` 配置 `FULL_REFRESH_PAGE_COUNT=40`；`dyn.bin` 中该配置键与 NVM 键 `local_data_nvm_epd_partial_mode` 紧邻，驱动 `yzc085_use_full_refresh @0x10232af4` 用 `reflesh_times % s_wave_part_disp_times == 0` 触发全刷。
   自研默认 `g_part_disp_times = 10`（`epd_display.c:106`），UI 选项还是 `{5,10,20,0,-1}`（`epub_screen.cpp:11`，默认 10）。也就是说自研全刷**频次约为官方的 4 倍**，且每次全刷还是 60 帧双闪。

5. **局部波形相位被整体后移 2 帧（残影，证据等级：高，视觉影响中）**
   自研 `yzc085_wave_partial` 的温区 2~13 与官方 bin partial **逐值 100% 相同，但整体后移 2 帧**（自研帧 f = 官方帧 f-2）；
   结果是官方末尾保留的 2 个"零驱动"收尾帧被搬到开头（官方帧 0 本来就是 0，所以开头合计 3 个零帧），**末尾没有 settle 帧**。局部刷新在最后一帧仍在施加驱动，紧接着下一次刷新，容易在行末/边缘留下残影（自研源码自己也在 `epd_configs_opm060d.c:1002-1003` 记录了行末残影问题）。

### 最优先的 3 个改造项

1. **把内置波形换成官方 CSV 全刷 + partial32（32 帧，0→15 净 +15）**（改 `epd_configs_opm060d.c` 两个表 + `epd_wave_table_get_frames` 返回值）。收益最大、风险最低、可离线验证。
2. **删掉全刷 `clear_pass` 双 pass，改为单遍真实 old→new**（`epd_display.c:699-712`）。立刻把全刷从 60 帧降到 32 帧，去掉第二次整屏闪烁。
3. **全刷周期默认改 40，并补回 partial 末尾 2 个零帧**（`epd_display.c:106` / `epub_screen.cpp:11` / partial 表整体前移 2 帧）。进一步减少闪烁与行末残影。

---

## 1. 分析范围与方法

- 官方可执行：`D:\code\刷机工具及固件\analysis\bc_601_v10_epd\hcpu.axf`（ELF，Thumb-2，ER_IROM1 基址 `0x10000000`，RAM 运行段在 `0x2004xxxx`）。
- 官方镜像：`ER_IROM1.bin`（基址 `0x10000000`）、`epdui.bin`（含 `/epdui/epdui_config/app_config.ini` 与波形说明）。
- 波形：`.../ex_resource/epdui/epdui_config/waveform/*.csv`、`*.bin`。
- 自研：`D:\code\ink601-ink\firmware-sifli\src\boards\display_dbi\epd_display.c`、`epd_configs_opm060d.c`、`src/boards/SF32PaperRenderer.h`、`lib/epdiy/epd_driver.c`、`src/ui/*`。
- 工具：`arm-none-eabi-objdump.exe`（反汇编/符号）、rizin（字符串）、Python（波形逐值比对）。

> 注意：自研驱动**本身就是官方开源 epdiy 驱动的移植**，底层 EPIC→LCDC→面板的管线与官方几乎同构（同样的 256 项 LUT、`<<3`、2-bit 重打包、old/new 半字节）。因此问题不在"底层驱动写错了"，而在**波形数据版本、全刷策略、UI 渲染/调度**三件事上。

---

## 2. 官方固件刷新架构

### 2.1 总数据流

```
LVGL UI (RGB565)
   │  lcd_flush_new_api @0x20052340            ← 读取脏矩形 area
   ▼
drv_epic_render_msg_commit @0x2004fe88         ← EPIC GPU 渲染任务（drv_epic_init @0x2004f34c）
   │  render_done_sema 等待
   ▼
partial_done_cb @0x200544b0
   │  drv_lcd_fb_write_send @0x200505d8        ← area_intersect，带脏矩形
   ▼
LCD_WriteMultiplePixels @0x200414e8            ← 顶层刷新（RAM 运行，LMA 0x102c70f8，0x608 字节）
   ├─ fp9931_enable + rt_thread_mdelay(50)
   ├─ fp9931_read_temp  → epd_wave_table_get_frames(temp, 1) @0x1008f6b0
   │     ├─ CSV 模式：temp 12→slot1 / 24→slot2 / 45→slot4 / 其他→slot3
   │     └─ full 标志：slot0 (epd_waveform.csv)
   ├─ ColorMode==2 分支 @0x200418c0：RGB565→4bit 灰度，写 mixed_framebuffer = old<<4|new（只转换脏区）
   ├─ drv_gpu_open @0x200501f0 + HAL_EPIC_LayerConfigInit + HAL_EPIC_BlendStartEx（dummy 2 行，锁 GPU）
   └─ for frame in 0..frames-1:                ← 32 帧
        ├─ epd_wave_table_fill_lut(LTab, frame) @0x1008f650   ← 256 项 × (byte<<3)
        ├─ FSL/FBL 时序（寄存器方式，HAL_Delay_us(500/fclk)）
        └─ for line in 0..757:                ← 整屏 758 行
             ├─ mixed_gray_to_epic_out(row) @0x10193374        ← EPIC 按 LUT 生成 2-bit 驱动
             └─ epd_load_and_send_pic(ctx, line_type, buf, 1032) @0x1008f2e4
                  ├─ 把 EPIC 输出 16bit/像素重打包成 2bit/像素
                  └─ LCDC 寄存器发 SPH/LE/CPV，LAYER0_SRC + COMMAND=1
        └─ FEL 时序
   ├─ drv_gpu_release, fp9931_disable + rt_thread_mdelay(10)
   └─ 日志 `[EPD] %s refresh: frames=%u temp=%d take time=%dms wait_lcd=%d(us), lut_copy=%d(us)`
```

### 2.2 模式 → 函数符号 → 数据

| 模式 | 选择条件 | 函数/符号 | 波形数据 | 帧数 |
|---|---|---|---|---|
| 全刷（GC16） | `yzc085_use_full_refresh()` 为真（一次性 `local_data_nvm_full_refresh="true"`，或 `reflesh_times % s_wave_part_disp_times == 0`） | `epd_wave_table_get_frames @0x1008f6b0` → CSV slot 0 | `/epdui/.../waveform/epd_waveform.csv` | 32 |
| 局刷 12 档 | temp == 12 | 同上 → CSV slot 1 | `epd_waveform_partial12.csv` | 32 |
| 局刷 24 档 | temp == 24 | 同上 → CSV slot 2 | `epd_waveform_partial24.csv` | 32 |
| 局刷 32 档 | temp 不等于 12/24/45（含典型 25~35℃） | 同上 → CSV slot 3 | `epd_waveform_partial32.csv` | 32 |
| 局刷 45 档 | temp == 45 | 同上 → CSV slot 4 | `epd_waveform_partial45.csv` | 32 |
| bin 回退 | `WAVEFORM_FILE_LOAD_MODE != 2` | `yzc085_load_bin_into_slot @0x100f2dec` | `epd_waveform*.bin`（14 温区 × 2 表 × 30 帧，2bit 打包） | 30 |

- CSV 槽名表：`s_csv_wave_slot_names @0x1027259c`（full/partial12/24/32/45）；
  bin 槽名表：`s_wave_slot_names @0x102725b0`。
- 目录加载入口：`epd_yzc085_waveforms_load_from_directory @0x1008f978`，CSV 解析：`yzc085_load_csv_into_slot @0x100f1468`。
- 官方运行配置（`epdui.bin` 内 `[app]`）：
  `WAVEFORM_FILE_LOAD_MODE=2`、`DEFAULT_WAVEFORM_FRAME_COUNT=32`、`FULL_REFRESH_PAGE_COUNT=40`、`FORCE_FULL_REFRESH_ON_WAKEUP=1`。
- 驱动层没有 A2/DU 枚举：`epd_get_refresh_mode @0x1008f2d8` 直接返回 0，`epd_set_refresh_mode @0x1008f5a6` 是 `bx lr` 空桩；实际"全刷/局刷"由 `yzc085_use_full_refresh` 决定。日志里的 `%s` 只可能是 `FULL`/`PARTIAL`（`0x20041868` 处 `frames > 31 ? "FULL" : "PARTIAL"`）。任务里出现的 `[EPD] FAST ...` 在本版 hcpu 驱动中找不到对应字符串，推测来自动态 App（`dyn.bin`），**证据等级：中**。

### 2.3 温度与波形选择（反汇编核实）

`epd_wave_table_get_frames(temp, 1)` 入口 `r0=temp`：

```
0x1008f7ea  ldr  r1,[r7,#0]      ; r7=0x60bf4004, [0]=温度缓存
0x1008f7ec  cmp  r1,#12 ; beq 0x1008f812 -> r4=1   ; 12℃ → partial12
0x1008f7f0  cmp  r1,#45 ; beq 0x1008f816 -> r4=4   ; 45℃ → partial45
0x1008f7f4  cmp  r1,#24 ; moveq r4=2, movne r4=3   ; 24℃ → partial24，其他 → partial32
```

> **纠正既有文档**：`docs/EPD_TEMP_WAVEFORM.md` 写的是 "12→索引4、45→索引1"，与反汇编相反。实际是 **12→1、45→4、24→2、其他→3**。

- 温度每次刷新从 FP9931 读取：`fp9931_read_temp`（`LCD_WriteMultiplePixels` 0x200415de 调用）。
- 结果写入 FlashDB 键 `local_data_nvm_temp`（格式 `"%d°C"`），读回失败默认 24。
- 全刷走 `yzc085_use_full_refresh @0x10232af4`：
  - 先读键 `local_data_nvm_full_refresh`，若为 `"true"` → 本次全刷并写回 `"false"`（一次性请求）；
  - 否则 `reflesh_times % s_wave_part_disp_times == 0` → 周期全刷。
  - `s_wave_part_disp_times` 来自 NVM 键 `local_data_nvm_epd_partial_mode`，驱动默认值 10（`epd_wave_nvm_settings_invalidate @0x1008f5a8` 写 24/10）；出厂配置 `FULL_REFRESH_PAGE_COUNT=40` 覆盖为 40（`dyn.bin` 中该配置键与 NVM 键紧邻，**证据等级：中**）。

### 2.4 官方 UI 调度

- `lcd_flush_new_api @0x20052340`：从 LVGL draw context 取 area，交 `drv_epic_render_msg_commit`，等 `render_done_sema`（5000 tick 超时），再 `lv_disp_flush_ready`。
- `partial_done_cb @0x200544b0`：把脏矩形交给 `drv_lcd_fb_write_send @0x200505d8`；后者 `area_intersect` 后把消息发到 `lcd_task`，**异步**执行 EPD 扫描。
- 动态 App `dyn.bin` 里有 `skip_lv_refr=%d`、`lv_refr_now begin/done`、`lv_refr_now (preload skip set)`、`epdui_try_main_partial_refresh` 等日志，说明官方在 App 层**手动批量刷新**、能跳过无效刷新。
- 页面缓存：配置 `CACHE_PAGE_ENABLED=1`、`CACHE_PAGE_IDS=bookshelf,settings,main_app`、`CACHE_PAGE_PRELOAD_ENABLED=1`，对整页做快照缓存/预加载。

---

## 3. 自研固件现状

### 3.1 驱动路径

`src/boards/display_dbi/epd_display.c`：

- `LCD_WriteMultiplePixels`（第 616 行起）与官方同构：`prepare_epic_lut` → `mixed_gray_to_epic_out` → `epd_load_and_send_pic`。
- `CopyToMixedGrayBuffer`（406 行起）把 LVGL 的 GRAY4 framebuffer 写成 `mixed_framebuffer = old<<4|new`；**A4 分支只做半字节搬运，不重新做灰度映射**。
- `lock_epic`（244 行起）用 2 行 dummy blend 锁 GPU，和官方 `HAL_EPIC_BlendStartEx` 用法一致。
- 行宽：`DISPLAY_LINE_CLOCKS = LCD_HOR_RES_MAX/4 = 256`（第 77 行），`line_bytes = LCD_HOR_RES_MAX = 1024`（第 694 行），758 行。
- 时序：`epd_get_timing_config`（`epd_configs_opm060d.c:1136`）sclk 24、SDMODE 0、LSL/LBL 0、LDL 256、LEL 1、fclk 83、FSL 1、FBL 3、FDL 758、FEL 5。
- VCOM：`epd_get_vcom_voltage` 返回 1050（`epd_configs_opm060d.c:1126`）。

### 3.2 波形表

`src/boards/display_dbi/epd_configs_opm060d.c`：

- `yzc085_wave_full[14][30][256]`（25 行）与 `yzc085_wave_partial[14][30][256]`（477 行）。
- `epd_wave_table_get_frames`（1007 行）**无论温度/模式都返回 30 帧**；温度只用于 `yzc085_pick_bucket` 选 14 个桶。
- `epd_wave_table_fill_lut`（1025 行）与官方相同：`p_epic_lut[i] = p_frame_wave[i] << 3`。
- 快速表 `yzc085_wave_fast_bw[12][256]`（929-980 行）默认关闭：`epd_wave_fast_source = 0`（1005 行），`get_frames` 里要求 `== 1` 才用（1010 行），所以 UI 的"极速黑白"实际仍是 30 帧 partial。

### 3.3 全刷策略

- 默认 `g_part_disp_times = 10`（`epd_display.c:106`）；UI 选项 `{5,10,20,0,-1}`，默认 10（`epub_screen.cpp:11-14`）。
- `force_full_next / force_gl16_next / force_partial_next` 由 UI 置位（`epd_display.c:133-151`）；触发点包括 `ui_app.cpp:214/228`、`page_root.cpp:1375`、`overlay_quick.cpp:235`、`overlay_reader_toolbar.cpp:198`、`main.cpp:547`。
- 全刷时 `clear_pass=1`，`for (pass=0; pass<=1; pass++)`，每 pass 30 帧 → 60 帧（`epd_display.c:699-796`）。

### 3.4 UI / 渲染

- 自研**不使用 LVGL**：`src/ui/*.cpp` 与 `main.cpp` 中 `lv_` 出现次数为 0；`main.map` 中没有 `lcd_flush_new_api`、`drv_epic_render_msg_commit`、`lv_gpu` 符号。
- `BSP_USING_BUILTIN_LCD` 未开（`.config:852`），`DRV_EPIC_NEW_API` 未开。
- `UiApp::tick`（`ui_app.cpp:176-201`）在 `m_dirty` 时从最近的不透明页开始**整页重绘**，然后 `flush_display`。
- `SF32PaperRenderer::submit_async`（`SF32PaperRenderer.h:115-132`）把整块 758×1024/2 = 388 KB 帧缓冲 memcpy 到 PSRAM 扫描缓冲，再 `draw_rect_async(0,0,W-1,H-1)` 整屏提交；`flush_area(x,y,w,h)` 直接忽略参数（`213-229`）。
- 软件渲染逐像素路径：`epd_draw_pixel` 每点做旋转 switch + 边界检查（`lib/epdiy/epd_driver.c:127-155`）；源码注释自述整屏逐像素填充约 900 ms（`epd_driver.c:43-44`），后来给水平/垂直线和矩形加了快速路径，但文字仍走逐像素。
- 无页面快照缓存/预加载（只有字体 face 预加载）。

---

## 4. 逐项差异

### 4.1 波形数据逐值比对（高）

把官方 bin 解成 `14 温区 × 2 表 × 30 帧 × 256`（表头 `0xe9d7ab1e`，ver=17，主表 @0x18，第二表 @0x69f8，数据 2bit/项、MSB-first 打包），与自研 C 表比对：

| 比对 | 结果 |
|---|---|
| 自研 full vs 官方 bin full | **100% 相同**（7680/7680 项；14 个温区也完全相同） |
| 自研 partial 温区 2~13 vs 官方 bin partial | **100% 相同，但整体后移 2 帧**（自研 f = 官方 f-2） |
| 自研 partial 温区 0 | 70% 相同，人工改过（非零项 4900 vs 4594） |
| 自研 partial 温区 1 | 31% 相同，人工改过（非零项 6773 vs 4592） |

关键净驱动（`2`=推向白，`1`=推向黑；net = #2 − #1）：

| 波形 | 帧数 | 有效帧 | 0→15（黑→白） | 15→0（白→黑） | 15→15 | Σ|net| |
|---|---|---:|---:|---:|---:|---:|
| 官方 CSV full | 32 | 28 | **+15** | -10 | +1 | 695 |
| 官方 CSV partial32（典型温度用） | 32 | 28 | **+15** | -10 | 0 | 694 |
| 官方 CSV partial12 / 45 | 32 | 28 | +10 | -10 | 0 | 652 |
| 官方 CSV partial24 | 32 | 28 | +9 | -7 | 0 | 579 |
| 官方 bin full / partial | 30 | 28 | +10 | -10 | 0 | 652 |
| **自研 full** | 30 | 28 | **+10** | -10 | 0 | 652 |
| **自研 partial** | 30 | 28 | **+10** | -10 | 0 | 652 |

- 官方 CSV full 与 bin full 只有 **16/256 个转移不同，全部是 `new=15` 的行**，CSV 多 1~5 个推白脉冲（最大 `0→15` +5）。
- 也就是说：官方 v2.4.1 的 CSV 波形是**明显加强白端**的调校；自研用的是旧 bin 调校。白底亮度、黑字对比、白转黑的清除程度都会直接受影响。
- 官方 partial 默认槽是 slot3（partial32，+15），因为温度通常不是精确 12/24/45。自研所有常温桶都是 +10。

### 4.2 流畅度

| 项 | 官方 | 自研 | 证据 |
|---|---|---|---|
| UI 渲染 | LVGL + EPIC GPU 渲染任务，只失效重绘 | 自绘即时模式，CPU 逐像素，`m_dirty` 布尔量整页重绘 | 官方 `drv_epic_render_msg_commit @0x2004fe88`、`drv_epic_init @0x2004f34c`；自研 `ui_app.cpp:176-201`、`epd_driver.c:43-44` |
| 刷屏区域 | 脏矩形（`lcd_flush_new_api` 取 area → `drv_lcd_fb_write_send` intersect） | 永远整屏 0,0,1023,757（`flush_area` 忽略参数） | `0x20052340`、`0x200544b0`、`0x200505d8`；`SF32PaperRenderer.h:213-229` |
| 全刷帧数 | 32（单遍） | **60（双 pass）** | 官方 `0x200414e8` 单 frame 循环；自研 `epd_display.c:699-796` |
| 全刷频次 | 40（配置） | 10（默认，选项 5/10/20/0） | `FULL_REFRESH_PAGE_COUNT=40`；`epd_display.c:106`、`epub_screen.cpp:11` |
| 页面缓存 | `CACHE_PAGE_ENABLED=1`、预加载 | 无 | `epdui.bin` 配置 |
| 异步扫描 | 有（`drv_lcd_fb_write_send` 消息 → `lcd_task`） | 有（`draw_rect_async` + 完成信号量） | 两者相当 |
| 行宽 | 1032（1024 可视 + 8 哑列） | 1024 | 官方 `0x20041786`/`0x200417a0`；自研 `epd_display.c:77,694` |

结论：自研的 EPD 单帧扫描并不慢（30 帧 < 官方 32 帧），真正拖慢体验的是 **CPU 整页重绘 + 整屏转换 + 每 10 次一次的 60 帧双闪**。

### 4.3 清晰度

| 项 | 官方 | 自研 | 证据 |
|---|---|---|---|
| 波形白端驱动 | CSV full/partial32 `0→15` = +15 | +10 | 逐值比对表 |
| 灰度级数 | 4bit = 16 级（RGB565→4bit luma） | 4bit = 16 级（GRAY4 直接） | 官方 `0x200418c0`；自研 `CopyToMixedGrayBuffer` A4 分支 |
| 灰度公式 | (R*77+G*150+B*29)>>8>>4 | A4 输入不做转换；RGB565 分支同公式 | 两边一致 |
| VCOM | 1050 mV | 1050 mV | 官方 `epd_get_vcom_voltage @0x1008f2dc`；自研 `epd_configs_opm060d.c:1126` |
| sclk/fclk | 24 MHz / 83 kHz | 24 MHz / 83 kHz | 官方 timing @0x1025017c；自研 `1136-1158` |
| 行长 | 1032 | 1024 | 同上 |
| 温度补偿 | 每次刷新读 FP9931 | 开机读一次（默认 26） | 官方 `fp9931_read_temp` 调用；自研 `bc601_epd_power.c:588`、`epd_display.c:650-656` |

> 自研的 14 个温区表在 6~60℃ 完全一样，只有 0~3℃ / 3~6℃ 的 partial 不同；因此"温度分档"目前基本不产生实际差异。官方 CSV 的 partial 也只在 12/24/45 三个精确点切换，典型温度用 partial32（+15）。

### 4.4 残影

| 项 | 官方 | 自研 | 证据 |
|---|---|---|---|
| partial 对角项（未变化像素） | 0（不驱动） | 0（不驱动）；温区 0 的 16 个对角项在 30 帧内总和为 384，非零 | 逐值比对 |
| partial 收尾 | 末尾 2 个零帧（28 有效 + 2 零） | 后移 2 帧，末尾 0 个零帧 | 逐值比对 |
| 全刷 old→new | 真实 old→new | 强制 old=0（掩码与注释相反），第二遍 content→content | `epd_display.c:705-708`；官方单遍 |
| 全刷周期 | 40 | 10 | 配置/源码 |
| 唤醒全刷 | `FORCE_FULL_REFRESH_ON_WAKEUP=1` | 无对应强制 | `epdui.bin` 配置 |
| partial32 白端驱动 | +15 | +10 | 逐值比对 |

残影的主要嫌疑按可信度排序：
1. partial 白端驱动偏弱（+10 vs +15），白转黑/黑转白都"差一口气"；
2. partial 末尾没有 settle 零帧，最后一帧仍在驱动；
3. 全刷强制 old=0 丢弃真实转移历史，第二遍又是 content→content 的整屏闪；
4. 全刷频次是官方 4 倍，但每次双闪，观感上反而更"脏"。

---

## 5. 按收益排序的改造清单

> 工作量按"熟悉该文件的人"估算；风险指引入回归/变砖/花屏的可能；验证均可在不接设备时先做静态/日志验证，再上机。

### P0-1 换波形数据：官方 CSV full + partial32（32 帧，0→15 = +15）
- **改哪里**：`src/boards/display_dbi/epd_configs_opm060d.c`
  - 用官方 `epd_waveform.csv`（32×256）替换 `yzc085_wave_full`；
  - 用官方 `epd_waveform_partial32.csv`（32×256）替换 `yzc085_wave_partial` 的常温桶（2~13）；
  - `epd_wave_table_get_frames` 返回 **32**（`epd_configs_opm060d.c:1022`）。
- **参考官方**：`epd_wave_table_get_frames @0x1008f6b0`（slot0=full，slot3=partial32）、`epd_wave_table_fill_lut @0x1008f650`、CSV 文件本身。
- **可移植性**：CSV 是纯文本 `0/1/2`，每帧 256 个十进制数，**不依赖闭源二进制**，可直接转成 C 数组。bin 解析器也不需要了。
- **工作量**：0.5~1 天（含脚本生成 C 表、编译、日志核对）。
- **风险**：低。帧数 30→32 只影响刷新时长（+~6%）；波形表是数据，不改逻辑。
- **验证**：`epd_wave_table_fill_lut` 的 LUT 在第 0 帧 `0→15` 项应为 15 个 `2`；日志帧数应为 32；上机看白底/黑字对比与残影。

### P0-2 去掉全刷双 pass，改为单遍真实 old→new
- **改哪里**：`src/boards/display_dbi/epd_display.c:699-712`
  - 删除 `clear_pass` 及 `for (pass...)`，只保留一次 `CopyToMixedGrayBuffer` + frame 循环；
  - 若确实想"先黑后内容"，正确做法是两遍都用真实 old→new，且第二遍用 `mode=FULL` 的 clear 波形；但更推荐直接对齐官方的单遍 GC16。
- **参考官方**：`LCD_WriteMultiplePixels @0x200414e8`（单 frame 循环，无黑 pass）。
- **工作量**：0.5 天。
- **风险**：低。若现有双 pass 是为了掩盖某个残影问题，需上机 A/B。
- **验证**：全刷日志帧数从 60 变 32；全刷耗时减半；不再二次整屏闪；残影不劣化。

### P0-3 全刷周期默认 10 → 40，并补回 partial 末尾 2 个零帧
- **改哪里**：
  - `epd_display.c:106` 默认 `g_part_disp_times = 40`（或 `epub_screen.cpp:11` 选项改为 `{20,40,0,-1}`，默认 40）；
  - `epd_configs_opm060d.c` 的 `yzc085_wave_partial` 整体**前移 2 帧**（把开头多出的 2 个零帧移回末尾），与官方 bin partial 对齐；或直接换成官方 CSV partial32（P0-1 已经会覆盖这项）。
- **参考官方**：`FULL_REFRESH_PAGE_COUNT=40`；官方 bin partial 末尾 2 个零帧；`yzc085_use_full_refresh @0x10232af4`。
- **工作量**：0.5 天。
- **风险**：低。周期变大意味着残影累积更久，若 P0-1/P0-2 未做，可能观感变差；建议与 P0-1 一起上。
- **验证**：40 次翻页只出现 1 次全刷；局部刷新行末残影减轻。

### P1-1 每次刷新读温度（或按阈值缓存）
- **改哪里**：`epd_display.c:650-656`，把 `epd_panel_temperature`（开机值）改为每次调用 `fp9931_read_temp`，或温度变化 ≥2℃ 才更新。
- **参考官方**：`LCD_WriteMultiplePixels` 0x200415de 调 `fp9931_read_temp`；`epd_wave_table_get_frames` 写 FlashDB `local_data_nvm_temp`。
- **工作量**：0.5 天。
- **风险**：低（I2C 读失败要有兜底）。
- **验证**：日志温度随环境变化；低温箱/热风下波形桶切换正确。
- **注意**：当前 14 个温区表大部分相同，P0-1 之前收益很小；P0-1 之后若按官方 4 档 CSV 组织，收益才明显。

### P1-2 行长 1024 → 1032（8 个哑列）
- **改哪里**（缺一处都会错位）：
  - `epd_display.c:77` `DISPLAY_LINE_CLOCKS`，及 `LAYER0_CONFIG` width/`BR_POS`；
  - `epd_display.c:694` `line_bytes`、`mixed_framebuffer` 尺寸/索引；
  - `epd_configs_opm060d.c:1147/1153` `LDL=1032/4=258`、`FDL=1032`（虽然原厂 LDL/FDL 无读者，但为一致性）；
  - `epic_out_buffer[2][1032]`、`lcdc_input_buffer` 尺寸、`epd_load_and_send_pic` 的 1032 长度；
  - `SF32PaperRenderer.h` 的 framebuffer 尺寸与 `draw_rect_async` 的 x1。
- **参考官方**：`LCD_WriteMultiplePixels` 0x20041786 `add r0,r5,#1032`、0x200417a0 `mov r3,#1032`；`LAYER0_CONFIG` width=258（doc 11 §6.5）。
- **工作量**：2~3 天（改动面大）。
- **风险**：中-高（容易花屏/错位）。doc 11 已指出这是"最可疑的一项"，但尚未上机验证。
- **验证**：右边缘 8 列不再有错位/竖纹；整屏几何与官方一致；对比官方同画面截图。

### P1-3 脏区转换 + 局部 UI 重绘
- **改哪里**：
  - `epd_display.c` `CopyToMixedGrayBuffer` 真正按 `Xpos0/Ypos0/Xpos1/Ypos1` 只转换矩形；
  - `SF32PaperRenderer::flush_area` 把 area 传下去，而不是整屏；
  - `UiApp::tick` 从布尔 `m_dirty` 改为矩形/区域失效列表，只重绘变化区域。
- **参考官方**：`lcd_flush_new_api @0x20052340`、`partial_done_cb @0x200544b0`、`drv_lcd_fb_write_send @0x200505d8`、驱动 `0x200418c0` 按 area 转换。
- **工作量**：3~5 天。
- **风险**：中（EPD 仍然整屏扫描，收益主要在 CPU 转换与 UI 重绘；需要保证脏区外的 old==new 不被破坏）。
- **验证**：小面积更新（时钟、进度条）的 CPU 时间显著下降；画面无残影/错位。

### P2-1 渲染器 GPU 化或深度优化
- **两条路**：
  - 接回 SDK 的 EPIC GPU 渲染（`drv_epic_render_msg_commit`/`drv_epic_init`/letter pool），即打开 `BSP_USING_BUILTIN_LCD`/`DRV_EPIC_NEW_API` 并让 LVGL 走 GPU；
  - 或保留自绘渲染器，但做字形缓存、批量 hline/fill、避免逐像素旋转。
- **参考官方**：`drv_epic_init @0x2004f34c`、`drv_epic_render_msg_commit @0x2004fe88`、`drv_epic_alloc_op @0x2004e808`、`drv_epic_set_letter_pool_size`。
- **工作量**：高（1~2 周）。
- **风险**：高（渲染后端替换，回归面大）。
- **验证**：整页重绘时间、翻页帧率、CPU 占用；与官方同页面 A/B。

### P2-2 页面快照缓存/预加载
- **改哪里**：在 `src/ui`/`book2` 增加整页 4bpp 快照缓存（bookshelf/settings/reader），命中时直接 `flush` 快照，跳过重绘。
- **参考官方**：`CACHE_PAGE_ENABLED=1`、`CACHE_PAGE_IDS=bookshelf,settings,main_app`、`CACHE_PAGE_PRELOAD_ENABLED=1`。
- **工作量**：3~5 天。
- **风险**：中（内存占用、缓存失效）。
- **验证**：返回书架/设置页的重绘时间下降；内存余量。

### 不需要改的项
- VCOM 1050 mV：两边一致。
- sclk 24 MHz / fclk 83 kHz / FSL 1 / FBL 3 / FEL 5：两边一致。
- LUT 编码（256 项、`byte<<3`）：两边一致。
- old/new 半字节混合帧缓冲：两边一致。

---

## 6. 不确定项（明确标注）

1. **全刷强制 old=0 的最终视觉后果**：掩码 `0x0F0F0F0F` 保留 new、清 old，这一点是确定的；但它对液晶最终灰阶的影响需要上机 A/B。可能"从黑出发"的全刷对某些中间灰不利，也可能只是多一次闪烁。**证据等级：中**。
2. **行长 1032 是否必须**：doc 11 §6.5 认为这是"最可疑"的几何差异，但尚未上机；官方确实按 1032 工作（反汇编 0x20041786/0x200417a0），自研按 1024。**证据等级：中**。
3. **官方全刷周期到底是 40 还是 32**：配置明确写 `FULL_REFRESH_PAGE_COUNT=40`，`dyn.bin` 中该键与 `local_data_nvm_epd_partial_mode` 紧邻，驱动用后者做模运算；但动态 App 的具体写入路径未完整反汇编。**证据等级：中**。无论 40 还是 32，都远大于自研的 10。
4. **`[EPD] FAST` 日志来源**：本版 hcpu 驱动的格式串只支持 FULL/PARTIAL，未找到 FAST 字符串；推测在动态 App（`dyn.bin`）或另一版固件。**证据等级：中**。
5. **自研 partial 后移 2 帧的原因**：是提取脚本的偏移错误，还是有意对齐，无法从仓库判断（没有生成脚本）。**证据等级：低**。
6. **自研 12 帧快表的行末残影**：源码注释自认"屏幕行末约 20px 出现残影"，但默认关闭；未上机验证具体原因。**证据等级：低**。
7. **官方 partial24 净驱动偏弱（+9/-7）**：这是 CSV 数据本身的特点；在恰好 24℃ 时官方局刷反而比 30℃ 弱。若自研要完全复刻，需要按温度选不同 CSV；但常温用户通常落在 partial32。**证据等级：高（数据），视觉影响低**。
8. **GRAY4 vs RGB565 对文字清晰度的影响**：官方 UI 是 RGB565→4bit luma，自研是 GRAY4 直接输入；两者最终都是 16 级，灰度公式也一致，理论上差异很小。清晰度差异主要来自波形，而不是颜色管线。**证据等级：中**。

---

## 7. 附录：关键地址 / 文件行号速查

### 官方（hcpu.axf）

| 符号 | 地址 | 作用 |
|---|---|---|
| `LCD_WriteMultiplePixels` | `0x200414e8`（LMA `0x102c70f8`，0x608） | 顶层刷新：上电、读温、选波形、EPIC、逐帧逐行 |
| `epd_load_and_send_pic` | `0x1008f2e4` | 2bit 重打包 + LCDC 时序 |
| `epd_wave_table_get_frames` | `0x1008f6b0` | 温度/模式 → 波形槽 + 帧数 |
| `epd_wave_table_fill_lut` | `0x1008f650` | 256 项 LUT，`byte<<3` |
| `epd_wave_table` | `0x1008f5b4` | 波形表初始化/回退 |
| `mixed_gray_to_epic_out` | `0x10193374` | 逐行触发 EPIC LUT |
| `epd_yzc085_waveforms_load_from_directory` | `0x1008f978` | CSV/bin 目录加载 |
| `yzc085_load_csv_into_slot` | `0x100f1468` | CSV 解析 |
| `yzc085_load_bin_into_slot` | `0x100f2dec` | bin 解析 |
| `yzc085_use_full_refresh` | `0x10232af4` | 一次性/周期全刷判断 |
| `epd_get_vcom_voltage` | `0x1008f2dc` | 返回 1050 |
| `epd_get_timing_config` | `0x1013f480` / 数据 `0x1025017c` | 时序结构 |
| `lcd_flush_new_api` | `0x20052340` | LVGL 脏区 flush → GPU |
| `partial_done_cb` | `0x200544b0` | GPU 完成 → 送 EPD |
| `drv_lcd_fb_write_send` | `0x200505d8` | 脏矩形 intersect + 异步消息 |
| `drv_epic_render_msg_commit` | `0x2004fe88` | GPU 渲染提交 |
| `drv_epic_init` | `0x2004f34c` | GPU 渲染任务初始化 |
| `drv_gpu_open` | `0x200501f0` | 打开 GPU |
| CSV 槽名表 | `0x1027259c` | full/partial12/24/32/45 |
| bin 槽名表 | `0x102725b0` | 同名 .bin |
| 日志格式 | `0x10275f11` | `[EPD] %s refresh: frames=%u temp=%d ...` |
| 温度键 | `local_data_nvm_temp` | FlashDB |
| 全刷键 | `local_data_nvm_full_refresh`（`"true"/"false"`） | 一次性 |
| 周期键 | `local_data_nvm_epd_partial_mode` | 40（配置） |

官方配置（`epdui.bin`）：
`FULL_REFRESH_PAGE_COUNT=40`、`WAVEFORM_FILE_LOAD_MODE=2`、`DEFAULT_WAVEFORM_FRAME_COUNT=32`、`FORCE_FULL_REFRESH_ON_WAKEUP=1`、`CACHE_PAGE_ENABLED=1`、`CACHE_PAGE_IDS=bookshelf,settings,main_app`、`CACHE_PAGE_PRELOAD_ENABLED=1`。

### 自研

| 文件:行 | 内容 |
|---|---|
| `src/boards/display_dbi/epd_display.c:77` | `DISPLAY_LINE_CLOCKS = 1024/4 = 256` |
| `epd_display.c:106` | `g_part_disp_times = 10` |
| `epd_display.c:616` | `LCD_WriteMultiplePixels` |
| `epd_display.c:650-656` | 温度取 `epd_panel_temperature`（开机值） |
| `epd_display.c:689` | `frame_times = epd_wave_table_get_frames(...)` |
| `epd_display.c:699-712` | `clear_pass` 双 pass；掩码 `0x0F0F0F0F` |
| `epd_display.c:714-796` | 30 帧 × 758 行循环 |
| `epd_display.c:694` | `line_bytes = 1024` |
| `src/boards/display_dbi/epd_configs_opm060d.c:25` | `yzc085_wave_full[14][30][256]` |
| `epd_configs_opm060d.c:477` | `yzc085_wave_partial[14][30][256]` |
| `epd_configs_opm060d.c:929-980` | 12 帧快表构建 |
| `epd_configs_opm060d.c:1005` | `epd_wave_fast_source = 0`（默认关闭） |
| `epd_configs_opm060d.c:1007-1023` | `get_frames` 返回 30 |
| `epd_configs_opm060d.c:1025-1030` | `fill_lut` |
| `epd_configs_opm060d.c:1126-1133` | VCOM 1050 |
| `epd_configs_opm060d.c:1136-1158` | 时序（LDL 256 / FDL 758） |
| `src/boards/SF32PaperRenderer.h:115-132` | 整屏快照 + `draw_rect_async` |
| `SF32PaperRenderer.h:213-229` | `flush_area` 忽略参数 |
| `lib/epdiy/epd_driver.c:43-44` | 自述逐像素整屏 ~900 ms |
| `lib/epdiy/epd_driver.c:127-155` | `epd_draw_pixel` 旋转+边界+4bpp RMW |
| `src/ui/ui_app.cpp:176-201` | `m_dirty` → 整页重绘 |
| `src/epub_screen.cpp:11-14` | 全刷周期选项 `{5,10,20,0,-1}`，默认 10 |
| `sf32-oed-epd_bc601/bc601_epd_power.c:42` | `epd_panel_temperature = 26` |
| `bc601_epd_power.c:588` | 开机读 FP9931 温度 |
| `.config:852` | `BSP_USING_BUILTIN_LCD` 未开 |
| `.config` | `DRV_EPIC_NEW_API` 未开 |
| `project/build_.../main.map` | 无 `drv_epic_render_msg_commit`/`lcd_flush_new_api`/`lv_gpu` |

---

## 8. 一句话结论

官方 v2.4.1 的优势不是"底层 EPD 驱动写得更玄"，而是三件工程选择：
**① 用更新的 CSV 波形（白端 +15 vs +10）；② 全刷单遍 32 帧、40 次才一次；③ LVGL + EPIC GPU 渲染 + 脏矩形刷新。**
自研恰好在这三处都用了"旧/简/全量"的做法，并且全刷还多了一倍的双 pass。先把波形数据和全刷策略对齐（P0-1/P0-2/P0-3），就能拿到大部分清晰度与残影收益；流畅度的大头则要等脏区/GPU 化（P1-3/P2-1）。
