# EPUB 电子书阅读器（SF32-OED-EPD）

## 项目简介

本项目基于 [atomic14/diy-esp32-epub-reader](https://github.com/atomic14/diy-esp32-epub-reader) 进行适配，运行于 SiFli SF32-OED-EPD 系列开发板，用于 EPUB 电子书阅读与低功耗场景。

## 当前功能

### 电子书与文件系统

- 支持从内置文件系统与 TF 卡读取 EPUB（优先使用 TF 卡）。
- `disk/` 目录可打包示例 EPUB 到镜像中。

### 输入与显示

- 支持按键与触控双输入。
- 支持中文/英文显示。
- 为控制资源占用，默认未启用粗体/斜体中文字库。

### UI 架构（src/ui 页面栈）

旧 UI 状态机（AppUIState + handleXxx + 全局触控区域表）已于 2026-12 移除，
当前 UI 为 `src/ui/` 的页面栈架构（真机验证）：

- `UiApp/UiPage`：页面栈（push/pop/延迟出栈）、统一事件入口、集中刷新策略。
- `RootPage`：三栏主页 —— 书架 / 文件 / 设置，底部 Tab + 左右滑动切换。
- `PageReader`：沉浸阅读页，三分区触控（左上一页 / 中工具栏 / 右下一页），
  左右滑动翻页，顶部下拉呼出快捷面板。
- `ReaderToolbarPage`：阅读工具栏（字号/行距/边距/字重/字体步进、刷新模式直选、
  全刷/跳页/更多设置）。
- `QuickPanelPage`：快捷面板（冷/暖光滑条、刷新模式分段、蓝牙/全刷/休眠）。
- `ReadingSettingsPage`：阅读排版设置页。
- 系统页（欢迎/低电/充电/关机/USB 存储）仍由 `main.cpp` 绘制。

前端与板级驱动通过 `src/ui/ui_board.h`（实现 `src/boards/ui_board.cpp`）解耦：
前光、EPD 刷新请求、全刷周期、面板温度等能力统一走该接口。
详见 `docs/ui_architecture.md` 与 `docs/repo-cleanup-report.md`。

### 刷新模式

`极速黑白 / 每5次 / 每10次 / 每次 GC16`：N 次快速局刷后插一次 GC16 全刷清残影；
灰阶内容（阅读页正文）走 GL16 差分波形。设置持久化于 `/refresh.cfg`。

### 阅读设置

字体（内置 + TF 卡 `/fonts`）、字号 24-48px、字重 3 档、行距 1.0-2.0x、
边距 5-20px；工具栏步进器即时生效，持久化于 `/settings.cfg`，
字体不可用时自动回退内置默认字体。

### 动态字体加载

将 `.ttf` 或 `.otf` 字体文件放入 TF 卡的 `/fonts` 目录，开机后将自动被检测并出现在阅读设置的字体列表中（最多支持 64 个外部字体）。

- `Default`：编译时内置的 FreeType 字体（DroidSansFallback，存放于 Flash XIP）。
- 外部字体：FreeType 直接从 TF 卡文件读取。

---

### 跳页覆盖层

阅读工具栏"跳页"呼出 `EpubReader` 覆盖层：刷新周期切换、`-5/-1/+1/+5` 步进、
目标页确认跳转、返回书架、进入阅读设置。按钮命中矩形由 `EpubReader` 自持
（`overlay_get_rect`），新 UI 注册到控件表。

### 电量与低功耗

- 状态栏显示电量与充电状态；系统页（欢迎/低电/充电）沿用旧式状态栏绘制。
- 低电量进入 `LOW_POWER_PAGE` 并抑制普通用户操作。
- 充电状态变化可触发页面刷新（仅在百分比或充电状态真正变化时刷屏，避免无效刷新）。
- 用户无操作达到设置超时后进入 `WELCOME_PAGE`（类似熄屏）。
- 主循环默认 5 小时无交互进入 `SHUTDOWN_PAGE`（常量 `TIMEOUT_SHUTDOWN_TIME`）。

---

## 使用指南

### 硬件连接

- 将开发板与墨水屏通过对应连接器连接，注意排线方向。
- `SF32-OED-EPD_V1.1` 与 `SF32-OED-EPD_V1.2` 可共用 `sf32-oed-epd_base` 软件板级配置。

### 编译与烧录

进入 `epdiy-epub/project` 后执行：

```bash
scons --board=sf32-oed-epd_v11 --board_search_path=.. -j8
# bc_601（必须 --no-sf-pkg，否则包管理步骤会卡死）：
scons --board=sf32-oed-epd_bc601 --board_search_path=.. --no-sf-pkg -j8
```

编译完成后下载：

```bat
build_sf32-oed-epd_v11_hcpu\uart_download.bat
```

按脚本提示输入串口号。

> 卡死 / NAND 读写失败的救砖恢复流程（2026-12-11 实测，含 DAP 强制复位、正确 ram_patch 基址、SysTick 保活与预擦除）：见 [docs/救砖恢复流程_20261211.md](docs/救砖恢复流程_20261211.md)。

参考：[SiFli 官方编译/烧录文档](https://docs.sifli.com/projects/sdk/latest/sf32lb52x/quickstart/build.html)

### menuconfig

```bash
scons --board=sf32-oed-epd_v11 --board_search_path=.. --menuconfig
```

---

## 操作说明

### 按键与触控（bc_601）

- 实体键：PA30 下翻页 / PA38 上翻页 / PA34 电源（单击睡眠/唤醒，长按关机）。
- 触控：驱动回调只入队原始坐标（去重合并），主循环做手势识别
  （TAP / LONG / SWIPE / DRAG），页面控件表逆序命中。
- 阅读页：左右 1/3 区域翻页，中间呼出工具栏；左右滑动翻页；顶部下拉快捷面板。
- 主页：底部 Tab 点击/左右滑动切换三栏；书架行点击打开书籍。

## 目录结构

```
│
├── disk/                           # 内置 Flash，存放少量 EPUB 电子书文件
├── lib/                            # 第三方库与自定义基础库
│   ├── epdiy/                      # EPD 驱动核心库
│   ├── Epub/                       # EPUB 解析专用库
│   │   ├── EpubList/               # EPUB 文件管理模块（含 tinyxml2）
│   │   ├── Renderer/               # 渲染器模块（帧缓冲、字体、图片合成）
│   │   ├── RubbishHtmlParser/      # XHTML 解析模块（TextBlock / ImageBlock）
│   │   └── ZipFile/                # 包内文件寻址（配合 miniz）
│   ├── Images/                     # 内置图片数据（欢迎/低电量/充电/关机页）
│   ├── miniz-2.2.0/                # 轻量级 ZIP 解压库
│   ├── png/PNGdec/                 # PNG 解码库
│   └── tjpgd3/                     # JPEG 解码库
│
├── project/                        # 编译脚本（SCons + Kconfig）
│
├── sf32-oed-epd_base/              # V1.1 与 V1.2 公用板级配置
├── sf32-oed-epd_v11/               # V1.1 板级配置
├── sf32-oed-epd_v12/               # V1.2 板级配置
├── sf32-oed-epd_v12_spi/           # V1.2 + SPI 墨水屏配置
│
├── scripts/                        # 工具脚本（字体生成、图片转换）
│
├── src/                            # 核心业务逻辑
│   ├── boards/                     # 硬件抽象层
│   │   ├── battery/                # 电池管理（ADC 采样 + 电量表）
│   │   ├── controls/               # 输入控制（按键 / 触控 / 动作语义）
│   │   ├── display_dbi/            # DBI 8-bit 并行墨水屏驱动
│   │   ├── display_spi/            # SPI 墨水屏驱动
│   │   └── touch/                  # 触控芯片驱动（FT5446U / FT6336U / GT967）
│   ├── assets/                     # 内置位图资源（C 数组）
│   ├── ui/                         # 新 UI：页面栈/控件表/手势/各页面 + ui_board.h 板级接口
│   ├── book2/                      # 移植中的新引擎层（TTF/排版/EPUB，独立演进）
│   ├── epub_mem.c                  # 嵌入式内存管理
│   ├── epub_screen.cpp             # 屏幕策略（刷新周期/超时/蓝牙 UI 状态）
│   ├── font_manager.c              # 字体管理器（动态加载 TF 卡字体）
│   ├── reading_settings.cpp        # 阅读设置模型 + 持久化
│   └── main.cpp                    # 程序入口（主循环编排 + 系统页）
│
├── tools/                          # 辅助工具（字体转换脚本）
└── waveform/                       # 墨水屏波形文件及解码库
```

---

## 二次开发

### 添加 EPUB

- 少量样书：放入 `disk/`，随文件系统镜像打包。
- 大量书籍：建议使用 TF 卡。

### 添加外部字体

将 `.ttf` 或 `.otf` 文件直接复制到 TF 卡的 `/fonts` 目录，重启后即可在"阅读设置 → 字体"中选用。

### 添加新的屏幕驱动

1. 复制已有屏驱配置文件并改名（建议以 `src/boards/display_dbi/epd_configs_opm060d.c` 为模板，按新屏型号命名）。
2. 根据屏幕波形文档，将波形数据转换为数组，例如：
   - 全刷波形：`static const uint8_t xxx_wave_forms_full[32][256] = {}`
   - 局刷波形：`static const uint8_t xxx_wave_forms_partial[12][256] = {}`
3. 按屏驱文档修改关键函数（波形选择、LUT 转换、时序频率、VCOM）。

#### 3.1 多温区波形选择（可选）

如果波形按温度分段，可组织为多组二维数组，通过温度选择对应波形：

```c
typedef struct {
    int min_temp;
    int max_temp;
    uint32_t frame_count;
    const uint8_t (*wave_table)[256];
} WaveTableEntry;

static const uint8_t te067xjhe_wave_full_0_5[45][256]    = {};
static const uint8_t te067xjhe_wave_full_5_10[45][256]   = {};
static const uint8_t te067xjhe_wave_full_50_100[45][256] = {};

static const WaveTableEntry te067xjhe_wave_forms_full[] = {
    {0,   5,  45, &te067xjhe_wave_full_0_5[0]},
    {5,  10,  45, &te067xjhe_wave_full_5_10[0]},
    {50, 100, 45, &te067xjhe_wave_full_50_100[0]},
};

static const uint8_t *p_current_wave_from = NULL;

uint32_t epd_wave_table_get_frames(int temperature, EpdDrawMode mode)
{
    const WaveTableEntry *wave_table = te067xjhe_wave_forms_full;
    size_t table_size = sizeof(te067xjhe_wave_forms_full) / sizeof(WaveTableEntry);

    for (size_t i = 0; i < table_size; i++) {
        if (temperature >= wave_table[i].min_temp && temperature < wave_table[i].max_temp) {
            p_current_wave_from = (const uint8_t *)(*wave_table[i].wave_table);
            return wave_table[i].frame_count;
        }
    }
    // 默认回退到第一组
    p_current_wave_from = (const uint8_t *)(*wave_table[0].wave_table);
    return wave_table[0].frame_count;
}
```

#### 3.2 波形转换为 32 位 Epic LUT

```c
void epd_wave_table_fill_lut(uint32_t *p_epic_lut, uint32_t frame_num)
{
    const uint8_t *p_frame_wave = p_current_wave_from + (frame_num * 256);
    for (uint16_t i = 0; i < 256; i++)
        p_epic_lut[i] = p_frame_wave[i] << 3;
}
```

#### 3.3 调整时序与频率参数

```c
const EPD_TimingConfig *epd_get_timing_config(void)
{
    static const EPD_TimingConfig timing_config = {
        .sclk_freq = 24,              // 像素时钟，单位 MHz
        .SDMODE = 0,
        .LSL = 0,
        .LBL = 0,
        .LDL = LCD_HOR_RES_MAX / 4,  // 有效数据 clock 数（2bit+8数据线，需除以4）
        .LEL = 1,
        .fclk_freq = 83,              // 行时钟，单位 KHz
        .FSL = 1,
        .FBL = 3,
        .FDL = LCD_VER_RES_MAX,
        .FEL = 5,
    };
    return &timing_config;
}
```

#### 3.4 设置 VCOM 电压

```c
uint16_t epd_get_vcom_voltage(void)
{
    return 2100;
}
```

4. 在 `project/Kconfig.proj` 中新增屏幕宏与 `menuconfig` 选项，并将新配置文件加入编译条件。

#### 板子必须补充的 `Kconfig.proj` 配置

以 `sf32-oed-epd_v12` 为例，新增屏驱后按以下顺序修改：

1. 在 `choice "Custom LCD driver"` 下新增屏幕选项（建议命名带 `V12`）。
2. 在该选项中 `select` 对应触控驱动、EPD 类型宏和总线宏（一般为 `BSP_LCDC_USING_EPD_8BIT`）。
3. 在 `LCD_HOR_RES_MAX` / `LCD_VER_RES_MAX` / `LCD_DPI` 中补上新屏默认值。
4. 若希望 v12 默认选中新屏，在 `choice` 的 `default ... if BSP_USING_BOARD_SF32_OED_EPD_V12` 中切换为新宏。

```kconfig
choice
    prompt "Custom LCD driver"
    default LCD_USING_EPD_YOUR_PANEL_V12 if BSP_USING_BOARD_SF32_OED_EPD_V12

    config LCD_USING_EPD_YOUR_PANEL_V12
        bool "6.x rect electronic paper display(YourPanel 1234x567) for V1.2 board"
        select TSC_USING_GT967 if BSP_USING_TOUCHD
        select LCD_USING_OPM060D
        select BSP_LCDC_USING_EPD_8BIT
endchoice

config LCD_HOR_RES_MAX
    int
    default 1234 if LCD_USING_EPD_YOUR_PANEL_V12

config LCD_VER_RES_MAX
    int
    default 567 if LCD_USING_EPD_YOUR_PANEL_V12

config LCD_DPI
    int
    default 300 if LCD_USING_EPD_YOUR_PANEL_V12
```

完成后建议执行一次以确认新屏选项可见并选中：

```bash
menuconfig --board=sf32-oed-epd_v12 --board_search_path=..
```

参考：[SiFli 屏幕模块适配说明](https://wiki.sifli.com/tools/%E5%B1%8F%E5%B9%95%E8%B0%83%E8%AF%95/%E6%B7%BB%E5%8A%A0%E5%B1%8F%E5%B9%95%E6%A8%A1%E7%BB%84%EF%BC%883%20%E5%A4%96%E7%BD%AE%EF%BC%89.html)



## 致谢

- 上游项目：[atomic14/diy-esp32-epub-reader](https://github.com/atomic14/diy-esp32-epub-reader)
- SiFli SDK 与开发文档支持

---

## 构建环境（2026-12 复核）

本机验证过的组合：

| 组件 | 路径 / 版本 |
|---|---|
| SiFli SDK | `D:/code/sifli-sdk`（含 `middleware/bluetooth` 子模块） |
| ARM GCC | `D:/code/toolchain/gnu_gcc/arm_gcc_14.2.1`（14.2.1 20241119） |
| scons | 4.11.1 |
| Python 依赖 | `jinja2` / `rich` / `scons` |

```bash
export SIFLI_SDK="D:/code/sifli-sdk/"
export RTT_CC=gcc
export RTT_EXEC_PATH="D:/code/toolchain/gnu_gcc/arm_gcc_14.2.1/bin"
export PYTHONPATH="$SIFLI_SDK/tools/build;$SIFLI_SDK/tools"
export PATH="$RTT_EXEC_PATH:$PATH"
export BC601_SKIP_JLINK_SCRIPT=1     # 本板用 sftool 刷机，跳过 JLink 脚本生成

cd project
scons --board=sf32-oed-epd_bc601 --board_search_path=.. --no-sf-pkg -j8
```

### 本仓库相对 SDK 的两处补丁

`BC601_SKIP_JLINK_SCRIPT=1` 时，`tools/build/building.py` 的
`GenDownloadScript()` 会直接返回。原因：SDK 的 PTAB v3 路径在生成
JLink 下载脚本时踩 `'NoneType' has no attribute 'get_ninfo'`，
会把整个构建打断，而 `main.bin` / `ftab.bin` 其实已经产出。
不设这个变量也可以，只要接受构建最后一步报错。
