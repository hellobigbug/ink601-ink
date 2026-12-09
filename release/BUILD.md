# INK601 自制固件 · 构建与刷写说明

本目录是 **OBOOK BC-601 / SiFli SF32LB52X** 墨水屏阅读器的自制固件产物。
源码在仓库 `firmware-sifli/`，这里只放可直接刷写的二进制。

## 产物

| 文件 | 作用 | 刷写地址 |
|---|---|---|
| `ftab.bin` | 分区表（A/B 各一份） | `0x62000000` 与 `0x62020000` |
| `main.bin` | HCPU 主镜像（含 UI / EPUB 引擎 / EPD 驱动） | `0x620A0000` |

`main.bin` 约 5.6 MiB，`ftab.bin` 约 11 KiB。

## 构建

依赖 SiFli SDK（`sifli-sdk`）与 `arm-none-eabi-gcc 13.3`。

```bash
export SIFLI_SDK=/path/to/sifli-sdk/
export RTT_EXEC_PATH=/path/to/arm-gnu-toolchain-13.3.rel1.../bin
export RTT_CC=gcc
export PYTHONPATH=$SIFLI_SDK/tools/build:$SIFLI_SDK/tools
export PATH=$RTT_EXEC_PATH:$PATH

cd firmware-sifli/project
scons --board=sf32-oed-epd_bc601 --board_search_path=.. --no-sf-pkg -j8
```

产物落在 `build_sf32-oed-epd_bc601_hcpu/`：

- `output/main.bin`
- `ftab.bin`（由 `main.bin` 的分区定义生成）

## 刷写

`sftool` 需要在设备进入下载窗口的瞬间连接。没有磁铁时，
先用串口发 `reboot` 再立刻起 `sftool`：

```bash
sftool -p COM9 -c SF32LB52 -m nand --connect-attempts 12 --before no_reset \
  write_flash --no-compress --verify \
  build/ftab.bin@0x62000000 build/ftab.bin@0x62020000 build/output/main.bin@0x620A0000
```

`--before no_reset` 很关键：不要复位设备，否则会错过 bootloader 窗口。

## 源码 vs 产物（必读）

`release/main.bin` 是**最后一次成功编译**的产物。
`firmware-sifli/src` 里的改动若比产物新（见 `git log`），
需要在本机跑一次上面的构建命令再刷，否则会刷到旧界面。

## 这一版（v5）包含什么

- 首页改为设计稿的三段式：**64..384 时钟带 / 404..628 继续阅读 / 648..916 最近在读**
  - 时钟 104 px，日期与「本地时间」按原型基线排布
  - 继续阅读：灰承托框（G12）+ 内嵌白卡（G11 发丝描边）+ 封面 + 进度条 + 环形进度
  - 最近在读：4 本等分封面，每本带书名、进度条、百分比
- 底栏按原型重做：浅灰圆角导航区 + 深灰实心当前项（60 高 / 20 圆角），标签为
  `首页 / 书架 / 文件 / 设置`
- 状态栏 48 px，去掉横贯全屏的分割线
- 圆角梯统一为 `R_LG=32 / R_MD=20 / R_XS=10`，页边距 32；
  `UiTheme::RADIUS` 别名已删除，所有转角必须落在三级之一
- 共用控件层：`ui_back_key` / `ui_drag_handle` / `ui_segment_bar` /
  `ui_slider` / `ui_progress` / `ui_ring`，各页不再自己拼一套
- 设置页三个分组各一张承托框；书架/存储/设置标题左对齐 + 加粗
- 书架翻页、阅读排版改动走 GL16 差分（原来每次翻页都整屏黑闪）
- **修复切页整屏黑闪**：含灰阶的帧改为请求 GL16 差分波形，
  不再被 `flush_display()` 无条件升级成 GC16 全刷；残影交给每 12 帧一次的周期 GC16

## 已知限制

- **本版已编译通过**（ARM GCC 14.2.1 + SiFli SDK）：`main.bin` 5,556,364 B，
  LCPU 6,608 B，`release/` 下的产物与 `firmware-sifli/src` 同步。
- **EPD 时序引脚是从反汇编推的，未上机核对**：`epd_pin_defs.h` 里
  CLK/LE/OE/SPH/STV/CPV/GMODE = 18/20/21/22/51/53/54，来源是
  `bc-601_v10` 原厂固件 `BSP_LCD_PowerDown` 的 `movs` 立即数。
  首次上电若花屏/不出图，优先核对这 7 个数。
- 首次进入「书架」会扫描 TF 卡并解析 EPUB，约需 15–20 秒（阻塞 UI）。
  扫描完成后首页的「继续阅读 / 最近在读」才会有内容。
- 16 级灰需要 GL16/GC16 波形驱动，纯黑白区域才走快速局刷。
