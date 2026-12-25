# INK601「墨芯」—— OBOOK BC-601 自研墨水屏固件

面向 **OBOOK bc_601**（SiFli SF32LB52X 双核 Cortex-M33 / YZC085 758×1024 16 灰阶墨水屏 / 128 MB SPI NAND / 16 MB PSRAM）的自研电子书阅读器固件：可编译烧录的源码工程、界面设计稿与开发文档。

固件基于 [OpenSiFli/EPD_Reader](https://github.com/OpenSiFli/EPD_Reader)（epdiy-epub，MIT）与 SiFli SDK 适配，并完成板级驱动、EPD 刷新波形、EPUB 排版/缓存、蓝牙与一系列界面改造。

---

## 主要功能

- 首页「数字先行」：三格统计（累计阅读 / 书架 / 书签）+ 继续阅读大卡 + 最近在读。
- 阅读页：正常阅读全屏沉浸；翻页采用**清洁灰阶差分 + 水波纹式竖条带错相揭示**（32 条竖带按 1–32 步扫过，默认 8 步，按翻页方向从一侧推到另一侧），白底每页重新落位，无明显黑闪与白字浮影。
- 阅读设置（呼出时顶部出现浮动栏：返回 / 章节名 / 书签 · 目录）：底部 **字体 / 排版 / 显示 / 翻页** 四栏，点击展开。
  - 字体：字号、阅读字体、字重、抗锯齿、笔画微调
  - 排版：行距、段距、段首缩进、左右边距、边距模式、原书样式、阅读线
  - 显示：书内图片、全屏沉浸
  - 翻页：翻页效果、波纹步数（1–32）、全刷间隔、自动翻页、翻页间隔、左右翻转、上下滑动翻页、长按呼出菜单、手势示例图
  - 换字体 / 改排版后自动重排并做一次白场全刷。
- 书签面板：本页添加/取消书签，列表直接「跳转」「删除」；目录两栏；阅读统计；手势示例图（真实比例）。
- 下拉快捷（控制中心式）：蓝牙、背光、刷新模式（灰阶 / 极速 / 官方 / 立即刷新）、亮度、色温、息屏时间，以及重启 / 关机 / 息屏。
- 其他：蓝牙 PAN 联网与校时、蓝牙传文件、HTTP 无线传书、相册、NAND 页缓存/封面缓存、照片灰阶标定等。

---

## 目录

```
ink601/
├── docs/                     开发与调试文档（10–14，见文末「文档」）
├── firmware-sifli/           固件工程（scons + SiFli SDK，BC-601 板级适配，可编译烧录）
├── release/                  最新可刷写固件（main.bin / bootloader.bin / ftab.bin / fontstage.bin）与构建刷写说明
├── official-firmware/        官方固件 NAND 整包与恢复脚本/工具（刷回原厂 / 救砖用；版权归原厂，仅用于恢复自有设备）
└── tools/                    桌面小工具（bt_send_file.py：蓝牙传文件）
```

> `official-firmware/` 中的官方整包与烧录工具版权归原厂所有，随仓库提供仅为方便恢复用户自有设备，**请勿再分发或用于其他用途**。
> `firmware-sifli/` 包含设备运行所需的波形 bin 与 LCPU 镜像等厂商运行时素材，二次分发前请确认你拥有相应授权。

---

## 快速开始

### 环境

- SiFli SDK（给 SDK 打上本仓库的补丁）：
  ```bash
  git -C <sdk> apply firmware-sifli/sdk-patches/bc601-sdk.patch
  git -C <sdk>/middleware/bluetooth apply firmware-sifli/sdk-patches/bluetooth-spp-name.patch
  ```
- `arm-none-eabi-gcc 14.2.1` 工具链
- Python 3（`jinja2`、`rich`；生成字体镜像另需相关依赖）
- `sftool`（SiFli 官方命令行烧录工具）

### 编译

设置环境变量后执行（也可以直接传 `-Sdk` / `-Toolchain`）：

```powershell
$env:SIFLI_SDK = "C:\path\to\sifli-sdk"
$env:SIFLI_RTT_EXEC_PATH = "C:\path\to\arm-none-eabi-gcc\bin"
.\build.ps1
```

编译产物会同步到 `release/`。手动 scons 步骤见 `release/BUILD.md`。

### 刷写自研固件

```powershell
# sftool 通过环境变量 SIFLI_SFTOOL 或 -Sftool 指定
$env:SIFLI_SFTOOL = "C:\path\to\sftool.exe"
.\firmware-sifli\flash.ps1 -Port COMx
```

### 恢复原厂固件 / 救砖

仓库自带 `official-firmware/`：`images/` 是官方九分区 NAND 整包，`restore/` 带 `restore_official.ps1`、`ImgDownUart.exe`、`ram_patch_52X_NAND.bin`、`sig_pub.der` 等工具。

```powershell
# 完整恢复官方整包（九分区全写，会清空用户数据；日志出现 FINAL_PASS 即成功）
.\official-firmware\restore\restore_official.ps1 -Port COMx

# 只恢复官方系统/应用分区并保留用户数据（-WithResources 会一并写 root/epdui 字体与 UI 资源）
.\firmware-sifli\restore-factory.ps1 -Port COMx -WithResources
```

> 恢复官方固件会覆盖 NAND，自研固件、书签、进度与设置会被清除，书籍请先备份 TF 卡。
> 详细调试、完整恢复与深度救砖步骤见 `docs/14_调试_救砖与恢复官方.md`。

---

## 文档

- `docs/10_固件移植排障记录.md`：移植踩坑与根因（启动、引脚、UART、NAND 救援）、弯路教训、TF/USB/字体/EPD 问题
- `docs/11_原厂时序与SDK差异.md`：与官方开源的差异清单、SDK 补丁
- `docs/12_官方固件UI改造与EPD刷新策略.md`：官方固件研究结论（EPUI、字体、刷新策略）
- `docs/13_界面v2改版_20261225.md`：当前界面布局与交互、阅读翻页/开书全刷/蓝牙的设计决策
- `docs/14_调试_救砖与恢复官方.md`：串口调试与 msh 命令、刷机排障、恢复官方固件（含完整整包）与深度救砖步骤
- `firmware-sifli/docs/`：蓝牙传文件、无线传书、NAND 空闲区利用与踩坑、灰阶标定

---

## 许可

- 本项目源码采用 MIT License，见根目录 `LICENSE`。
- `firmware-sifli/LICENSE` 为上游 epdiy-epub 的 MIT 许可（Copyright (c) 2021 Chris Greening）。
- 字体：思源宋体 / 思源黑体（SIL OFL 1.1）、DroidSansFallback 等，许可见各字体目录内声明；其余第三方组件见 `THIRD_PARTY_NOTICES.md`。