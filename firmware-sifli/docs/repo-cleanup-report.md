# 仓库清理报告（前端/驱动分离 + 死代码清理 + GitHub 就绪检查）

日期：2026-12-05
范围：`D:/code/EPD_Reader/epdiy-epub`（板 sf32-oed-epd_bc601）
约束：`src/book2/` 未动；仓库外文件未动；未烧录设备；未 git commit/push。
构建验证：每一批改动后均执行
`scons --board=sf32-oed-epd_bc601 --board_search_path=.. --no-sf-pkg -j8`，
共 8 次（基线 + 分离 + 6 批删除），全部 `scons: done building targets`，无 error。

---

## 1. 前端/驱动分离结果

### 1.1 新增统一接口

- **`src/ui/ui_board.h`**（声明，46 行）：UI 前端唯一允许 include 的板级能力头。
- **`src/boards/ui_board.cpp`**（板级实现，75 行）：唯一函数级桥接点，转发到
  `display_dbi/epd_display.c` 与 `sf32-oed-epd_bc601/bc601_epd_power.c`；
  bc601 专属能力（前光/面板温度）用 `BSP_USING_BOARD_SF32_OED_EPD_BC601` 条件编译保护，
  其他板降级为空操作/默认值（改善多板可链接性）。

| 接口 | 能力 | 底层实现 |
|---|---|---|
| `ui_board_frontlight_apply/sleep/resume` | 前光冷暖双通道、休眠关光/唤醒恢复 | `bc601_frontlight_*`（bc601_epd_power.c） |
| `ui_board_epd_request_full/gl16/partial` | EPD 刷新波形请求（下次 flush 生效） | `epd_display_request_*`（epd_display.c） |
| `ui_board_epd_power_down` | 空闲下电 | `epd_display_power_down` |
| `ui_board_epd_set_full_refresh_period` | 全刷周期→局刷计数 | `set_part_disp_times` |
| `ui_board_panel_temperature()` | 面板温度快照 | `epd_panel_temperature` 变量封装为函数 |

### 1.2 清理的散落 extern

`overlay_quick.cpp`、`overlay_reader_toolbar.cpp`、`page_reader.cpp`、
`page_root.cpp`、`ui_app.cpp`、`main.cpp` 中全部板级 extern
（`bc601_frontlight_apply`、`epd_display_request_*`、`set_part_disp_times`、
`epd_panel_temperature`、`epd_display_power_down`）已删除，改为 include `ui_board.h`。
`ui_app.cpp`/`ui_core.h` 的 `epd_font_ft_*` extern 改为 include 现成的
`lib/epdiy/include/font_ft.h`（带 extern "C" guard）。
`main.cpp` 的 `font_manager_*` extern 改为 include `font_manager.h`。

### 1.3 其余跨层能力的既有约定（未新增接口，确认边界清晰）

- **电池快照**：`UiServices::battery()/batteryPercent()/batteryCharging()`
  （ui_core.h），main 注入 `Battery*`，页面只读。
- **休眠/关机/重绘请求**：`ui_request_sleep/shutdown/redraw` 标志
  （ui_core.h 声明、ui_core.cpp 定义）；按键驱动与快捷面板置位，main 循环消费。
- **USB 状态**：`usb_msc_configured()` 留在 main.cpp（应用编排层），UI 不直接访问。
- **触摸桥**：驱动回调只入队 `ui_touch_queue` 原始坐标，手势识别/命中在主循环。

### 1.4 分离后模块边界（文字图）

```
┌────────────────────────── 应用编排层 ──────────────────────────┐
│ src/main.cpp：主循环/消息泵/系统页(欢迎/低电/充电/关机/USB)/     │
│               进度持久化(book_progress)/PAN 蓝牙开关编排        │
└──────┬───────────────────────────────┬─────────────────────────┘
       │ 注入 renderer/battery         │ ui_board.h（前光/EPD/温度）
       ▼                               │
┌────────────────────────── UI 前端 ───┼─────────────────────────┐
│ src/ui/：UiApp 页面栈 + UiControls 控件表 + UiGestureRecognizer │
│   page_root(书架/文件/设置三栏)  page_reader(沉浸阅读)          │
│   overlay_quick(快捷面板)  overlay_reader_toolbar(阅读工具栏)   │
│   page_reading_settings  ui_covers(封面)  ui_settings(/ui.cfg) │
│   ui_core(UiServices/状态栏/底栏/绘图助手)                     │
│ 依赖：ui_board.h(板级能力) / epub_screen.h(刷新周期策略) /      │
│       reading_settings.h(排版模型) / EpubList(书目加载) /       │
│       EpubReader(正文渲染+跳页覆盖层) / font_ft.h(字形引擎)     │
└──────┬──────────────────────────────────────────────────────────┘
       │ ui_board_* 唯一函数级入口
       ▼
┌────────────────────────── 板级/驱动层 ─────────────────────────┐
│ src/boards/ui_board.cpp（桥接实现）                             │
│ src/boards/：SF32Paper(板工厂) SF32PaperRenderer(帧缓冲渲染)    │
│   display_dbi/epd_display.c(刷新引擎) epd_configs_opm060d.c(波形)│
│   controls/(按键/触摸驱动回调)  battery/(ADC 电量)  touch/(芯片) │
│ sf32-oed-epd_bc601/：bc601_epd_power.c(软件I2C/AW9523B/FP9931/  │
│   LM3630A 前光/诊断 msh)  bc601_board_init.c  ptab.yaml         │
└─────────────────────────────────────────────────────────────────┘
数据层：lib/Epub（EpubList/EpubReader/RubbishHtmlParser/ZipFile）
        lib/epdiy（font_ft 字形引擎）  src/book2（新引擎，移植中，未动）
```

main.cpp ↔ boards 耦合梳理：main 不再 extern 任何板级私有函数；
板级能力全部经 `ui_board.h` 或 `Board` 抽象接口（power_up/get_renderer/
get_battery/get_*_controls/filesystem 休眠）访问。

---

## 2. 死代码清理清单

总计删除约 2500 行，新增约 150 行（接口+桥接+覆盖层矩形自持）。
每批删除前均 grep 确认引用，删除后构建通过。

### 2.1 已删除

| 位置 | 删除内容 | 原因 |
|---|---|---|
| `src/main.cpp`（1692→827 行） | `handleEpub/handleEpubList/handleEpubTableContents/handleUserInteraction/back_to_main_page/getCurrentPageName/clear_charge_icon`；旧状态机全局 `epub_list/reader/contents/epub_index_state/library_bottom_*/toc_*/book_index/touch_sel/sel/current_page/start_index/global_index/g_anchor_*/g_state_before_settings/state_before_idle/charge_full`；主循环全部 `!g_ui` 回退分支 | 旧 UI 状态机回退路径；新 UI 已默认且真机验证 |
| `src/epub_screen.cpp`（975→96 行） | `render_main_page/handleMainPage/render_settings_page/handleSettingsPage/settings_selected_idx/main_option/screen_get_main_selected_option/adjust_timeout`；天气页全部（`handleWeatherPage/handleWeatherCityPage` + 卡片/城市选择绘制辅助）；`screen_set/get_full_refresh_idx`（无引用） | 旧 UI 绘制/交互；新 UI 对应页面在 src/ui |
| `src/epub_screen.h`（55→27 行） | `MainOption` 枚举、旧 handler 声明、Renderer/TouchControls 传递 include | 同上 |
| `src/boards/controls/SF32_TouchControls.cpp`（548→131 行） | `g_area_array` 旧命中测试全部分支（主页/天气/书库/目录/设置/阅读设置）、旧滑动检测状态、`g_touch_last_settings_row/dir`、`g_weather_last_button`、`g_weather_city_last_hit`、`render/renderPressedState` 覆写 | 新 UI 触摸只入队原始坐标，命中走 UiControls 控件表 |
| `src/boards/controls/SF32_TouchControls.h` | 旧手势私有成员、旧标记 extern、render 覆写声明 | 同上 |
| `src/reading_settings.cpp`（548→312 行） | `reading_settings_draw/reading_settings_handle_action/reading_settings_set_current_item`、`SettingItem` 枚举、`g_current_item`、`BOLD_NAMES`、`utf8_truncate` | 旧整页绘制/按键处理；新 UI 用步进 API + 自绘页面 |
| `src/reading_settings.h` | 上述三个函数声明 | 同上 |
| `src/UIRegionsManager.cpp/.h`（68 行，整文件删除） | 全局触控区域表 `g_area_array/add_area/static_add_area/clear_areas` | 旧命中机制；新 UI 用 UiControls；跳页覆盖层矩形迁入 EpubReader 自持 |
| `src/type.h`（28→10 行） | `SettingsItem` 枚举；`AppUIState` 旧页面值（SELECTING_EPUB/SELECTING_TABLE_CONTENTS/READING_EPUB/READING_SETTINGS/SETTINGS_PAGE/WEATHER_PAGE/WEATHER_CITY_PAGE/SHUTDOWN_PAGE） | 仅旧 UI 使用；保留 MAIN_PAGE/WELCOME/LOW_POWER/CHARGING（系统页仍用） |
| `src/boards/controls/Actions.h` | `PREV_OPTION/NEXT_OPTION/SELECT_BOX/ENTER_READING_SETTINGS/LAST_INTERACTION` | 仅旧 UI 使用；保留 UPGLIDE（其他板按键路径仍发送）与 MSG_*/UI_TOUCH_EVENT |
| `lib/Epub/EpubList/EpubList.cpp`、`EpubToc.cpp` | `clear_areas/static_add_area` 注册调用与 include | 旧触控命中配套；类本身保留（见 2.2） |
| `src/SConscript` | `UIRegionsManager.cpp` 条目 | 文件已删 |

### 2.2 迁移/保留（仍被新 UI 使用或有参考价值）

- **`EpubReader` 跳页覆盖层**：12 按钮命中矩形从全局区域表迁入
  `EpubReader::overlay_rects`（render_overlay 重建），新增
  `overlay_get_rect()`；`page_reader.cpp` 与 `uzones` msh 诊断改读此接口。
  行为等价（坐标/偏移不变）。
- **保留**：`epub_screen` 刷新周期 API（screen_get/set/cycle/save/load）、
  超时 API（screen_init/screen_get_timeout_shutdown_minutes）、蓝牙 UI 状态全局；
  `reading_settings` 模型/步进/持久化；系统页绘制（welcome/low_power/charge/
  shutdown/usb_storage）及其旧式状态栏；`wheather.c`（pan.c 连接后自动刷新天气
  + msh weather_city，半成品功能保留）；`pan.c` 蓝牙 PAN；`book_progress`；
  `EpubList`（load 仍用）/`EpubToc` 类（Phase 3 目录页参考，暂不被调用）；
  `ui_new/` 原型（docs/ui_architecture.md 明确引用为设计参考，不删）；
  `tools/`、`scripts/`、`project/make_bc601_list.py`、板目录 `diag_cycle.py`、
  诊断 msh（uistate/uitap/uiswipe/uzones/tpstat 等）全部保留。

---

## 3. GitHub 就绪检查

### 3.1 已做

- 新增 **`.gitignore`**：`project/build_*/`（三个构建目录合计约 338MB，含 SDK
  二进制产物）、`*.o/*.d/*.axf/*.elf/*.map/ftab.bin`、`project/flash_*.log`、
  `*.bak`、`__pycache__/`。注意 `project/sf32-oed-epd*_hcpu/`、`dpi-hdk_*` 是
  链接脚本/配置目录（非产物），**不**忽略。
- **README.md** 更新：UI 章节改为新页面栈架构描述，删除旧状态机/旧触控操作
  描述，目录结构补 `src/ui/`、`src/book2/`，编译示例补 bc601 `--no-sf-pkg` 命令。
- 官方固件二进制混入检查：仓库源码区**无**官方 .bin/.axf 产物；
  `project/build_*/` 为本地构建输出（已 gitignore）。唯一的二进制数据文件是
  `waveform/epd_waveform.bin` 与两个波形 reader 库（见 3.2-b）。
  `src/assets/*.c` 位图为自制转换资源。

### 3.2 版权/许可风险清单（发布前必读）

**a.（高）官方固件提取波形已编入 bc601 固件。**
`src/boards/display_dbi/epd_configs_opm060d.c` 的 `yzc085_wave_full/partial`
14 温区数组，注释明确"从官方 epdui.bin@0x268800（ver17）提取"。
bc601 构建未定义 `EPD_WAVEFORM_USE_BIN`，**该数组就是实际使用的波形**。
官方固件数据无再分发许可，公开仓库即构成再分发。
建议：发布前用屏厂正式波形替换（`tools/waveform_xlsx_to_c.py` 可从 xlsx 生成），
或取得授权；至少在 README 显著声明数据来源与限制。

**b.（中）waveform/ 目录。**
`libepd_waveform_bin_reader_gcc.a`/`_rvds.lib` 路径字符串显示来自
SiFli `sdk_lib_ext/components/waveform_reader`（SDK 扩展组件，Apache-2.0 体系，
随 SDK 许可）；`epd_waveform.bin`（38KB，magic 1eabd7e9）数据来源待确认
（SDK 示例 or 官方固件提取）。bc601 不使用该 bin（仅 v12/lcd 板
`EPD_WAVEFORM_USE_BIN` 构建打包进 wave_table 分区）。发布前确认 bin 来源。

**c.（中）厂商波形表格。**
`tools/TM to SHINEVIEW-20250616.xlsx` 为屏厂/方案商波形资料，可能属厂商保密
材料，公开前确认是否允许分发（`waveform_generated.c` 为其派生数据，同风险）。

**d.（高）disk/no_oebps.epub 非公版。**
内容为 Borges《El Aleph》（作者 1986 年逝世，多数法域保护期至 2056+），
OPF 无 rights 声明。它是"无 OEBPS 目录结构"测试样书，建议发布前替换为
公版书（保留结构测试目的）。其余两本安全：
`oebps.epub` = Gutenberg《Jekyll & Hyde》（OPF 声明 Public domain in the USA）；
`中文显示测试.epub` = 自制测试书。

**e.（低）字体。**
- `font/DroidSansFallback.ttf` 与 `scripts/abc.ttf`（同一字体副本）：
  Apache-2.0（AOSP/Google），`font/DroidSansFallback_NOTICE` 已含许可全文 ✓。
  内置 `epub_ttf_data` 由它经 `Env.ConvertFont` 生成（font/SConscript），合规。
- `scripts/SourceSansPro-*.ttf`：Adobe SIL OFL 1.1（Reserved Font Name），
  **仓库缺 OFL 许可文本**（scripts/LICENSE 是脚本的 MIT，不覆盖字体）→ 需补。
- 注意：`src/book2/ttf_font.c` 头注释一处写"Noto Sans SC Medium subset"，
  与实际内置字体（DroidSansFallback）矛盾，属过时注释（book2 未动，列入遗留）。

**f. lib/ 组件许可表。**

| 组件 | 许可 | 备注 |
|---|---|---|
| 根 LICENSE | MIT（Chris Greening 2021） | 覆盖 Epub/Renderer/RubbishHtmlParser/ZipFile（atomic14 系）与自研部分 |
| lib/epdiy | **LGPL-3.0** | 与根 MIT 不同！静态链接嵌入式分发需满足 LGPL（提供可重链接材料/源码）；整仓源码公开基本满足，但须保留 LGPL 文本并在 README 说明混合许可 |
| lib/Epub/EpubList/tinyxml2 | zlib | Lee Thomason |
| lib/miniz-2.2.0 | MIT | RAD/Valve + Rich Geldreich |
| lib/png/PNGdec | Apache-2.0 | BitBank |
| lib/tjpgd3 | ChaN 宽松许可 | 自由使用/修改/再分发，无担保 |
| lib/Images、src/assets | 自制 | 位图数据 |

**g.（中）SiFli SDK 代码的领域限制。**
`src/boards/display_dbi/epd_display.c` 等带 SiFli BSD 风格许可，第 4 条
"must only be used with a Sifli integrated circuit"（仅限 SiFli 芯片使用）。
本项目目标即 SF32，合规；但公开仓库需保留该声明，且不能宣称可用于其他芯片。
SDK 本体为外部依赖（SIFLI_SDK），不在仓库内 ✓。

### 3.3 遗留问题（不阻塞发布，建议后续处理）

1. `EpubList::render`/`EpubToc` 整类不再被应用层调用（保留作 Phase 3 目录与参考）。
2. 应用态 extern（`epub_list_state`/`g_last_read_index`/`save_reading_progress`/
   `apply_saved_progress`）仍散落在 ui 各文件——属 ui↔main 应用层耦合（非板级），
   建议后续收敛到一个 `app_state.h`。
3. 系统页（欢迎/低电/充电/关机/USB）仍用旧式状态栏绘制，与新 UI 风格并存。
4. `docs/ui_architecture.md` 为清理前设计文档，部分描述已过时（保留作设计参考）。
5. `src/book2/ttf_font.c` 字体注释矛盾（见 3.2-e）；book2 整体移植中，未动。
6. `SF32_ButtonControls::did_wake_from_deep_sleep()` 恒 false、
   `get_deep_sleep_action()` 恒 NONE——main 的 hydrate 分支实为死路径，
   作为板级 API 保留。
7. `TouchControls` 基类 `render/renderPressedState` 空虚函数保留（接口兼容）。
8. 本地保留未入库：`project/flash_*.log`（调试记录）、`*.bak`、
   `ptab.json.nor_disabled`（回滚参考）、`src/assets/menuconfig.png`（无引用，
   疑似设计参考图，保留）。
9. 发布前动作清单：处理 3.2-a/b/c/d 四项风险 → 补 SourceSansPro OFL 文本 →
   README 增加混合许可说明（MIT + LGPL-3.0 + SiFli 限制条款）→ git init 首提交。

---

## 4. 构建验证记录

| 批次 | 内容 | 结果 |
|---|---|---|
| 0 | 基线（改动前） | 通过 |
| 1 | ui_board.h/.cpp + ui/main extern 收敛 | 通过 |
| A1 | SF32_TouchControls 旧命中删除 | 通过 |
| A2 | main.cpp 旧状态机删除 | 通过 |
| A3 | epub_screen 旧页面 + reading_settings 旧绘制删除 | 通过 |
| A4 | UIRegionsManager 删除 + 覆盖层矩形迁入 EpubReader | 通过 |
| A5 | type.h/Actions.h 枚举清理 | 通过 |
| A6 | 无引用刷新索引 API 删除 + 模块注释更新 | 通过 |

命令（Git Bash）：
```bash
cd D:/code/EPD_Reader/epdiy-epub/project
export SIFLI_SDK="D:\code\sifli-sdk"
export PYTHONPATH="D:\code\sifli-sdk\tools\build;D:\code\sifli-sdk\tools\build\default"
export PATH="/d/code/toolchain/arm-gnu/arm-gnu-toolchain-13.3.rel1-mingw-w64-i686-arm-none-eabi/bin:/c/Python314/Scripts:/c/Python314:$PATH"
export RTT_CC=gcc
export RTT_EXEC_PATH="D:\code\toolchain\arm-gnu\arm-gnu-toolchain-13.3.rel1-mingw-w64-i686-arm-none-eabi\bin"
scons --board=sf32-oed-epd_bc601 --board_search_path=.. --no-sf-pkg -j8
```

真机回归由主线程负责（本报告不涉及烧录）。建议回归点：三栏切换、阅读翻页/
工具栏步进、快捷面板滑条、跳页覆盖层 12 键命中、空闲休眠/唤醒、USB 存储模式、
低电/充电系统页、蓝牙开关。