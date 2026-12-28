# OBOOK BC-601 第三方测试固件

面向 **OBOOK bc_601**（SiFli SF32LB52X 双核 Cortex-M33 / YZC085 758×1024 16 灰阶墨水屏 / 128 MB SPI NAND / 16 MB PSRAM）的第三方测试固件：可编译烧录的源码工程与开发文档。

固件基于 [OpenSiFli/EPD_Reader](https://github.com/OpenSiFli/EPD_Reader)（epdiy-epub，MIT）与 SiFli SDK 适配，并完成板级驱动、EPD 刷新波形、EPUB 排版/缓存、蓝牙与一系列界面改造。

## 分支

| 分支 | 内容 |
|---|---|
| `main` | 稳定版：四标签底栏（首页 / 书架 / 文件 / 设置）与旧版界面，已真机验证 |
| `ui-experiment` | **UI 变更实验**（未在真机验证）：新版全局 UI（三段胶囊底栏 + 翻页胶囊、新阅读设置面板等） |

> `ui-experiment` 覆盖了 `main` 的界面：三段胶囊底栏 + 翻页胶囊、书架首页（正在阅读卡 + 4×2 书封）、文件页直接列根目录、快捷设置/阅读设置新布局。`main` 不受影响。

---

## 界面预览

**main（稳定版）**（首页数字先行、四标签底栏）

![main UI](docs/images/ui-main.png)

**ui-experiment（UI 变更实验版）**（书架首页 + 三段胶囊底栏 + 翻页胶囊、新阅读设置面板）

![ui-experiment UI](docs/images/ui-experiment.png)

---

## 主要功能

- 书架首页（`ui-experiment`）：正在阅读卡（封面 + 书名/章节/已读/进度条 + 继续阅读按钮）+ 4×2 书封；底栏 ∧ 进入下一页 4×3 书封（`main`：首页「数字先行」）。
- 底栏（`ui-experiment`）：三段胶囊（书架 / 文件 / 设置，选中黑底白字）+ 细竖线 + 上下翻页胶囊（`main`：四标签底栏）。
- 阅读页：正常阅读全屏沉浸；翻页采用**清洁灰阶差分 + 水波纹式竖条带错相揭示**（32 条竖带按 1–32 步扫过，默认 8 步，按翻页方向从一侧推到另一侧），白底每页重新落位，无明显黑闪与白字浮影。
- 阅读设置（呼出时顶部出现浮动栏：返回 / 章节名 / 书签 · 目录）：
  - `ui-experiment`：整块圆角面板，标题行是 **字体 / 排版 / 显示 / 翻页** 四段胶囊 + 收起按钮，默认展开「翻页」，行高 64
  - `main`：底部四栏胶囊，点击展开对应分栏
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
├── docs/                     开发与调试文档（10–14，见文末「文档」）与界面预览图（docs/images/）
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

编译产物会同步到 `release/`，同时生成字体外置暂存镜像（黑体 `release/fontstage.bin`，随固件一起刷到 NAND fontstage 区）。手动 scons 步骤见 `release/BUILD.md`。

### 刷写第三方测试固件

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

> 恢复官方固件会覆盖 NAND，第三方测试固件、书签、进度与设置会被清除，书籍请先备份 TF 卡。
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

- 本项目源码采用 **MIT License + NO CLAUDE**，见根目录 `LICENSE`：MIT 授予常规使用、修改、再分发权限；**NO CLAUDE 附加条款禁止将本软件（包括任何片段、修改版或衍生版）用于训练、微调、评估或构建任何人工智能/机器学习模型（包括 Anthropic Claude 及任何其他 AI/LLM/模型）**。
- `firmware-sifli/LICENSE` 为上游 epdiy-epub 的 MIT 许可（Copyright (c) 2021 Chris Greening）。
- 字体：思源宋体 / 思源黑体（SIL OFL 1.1）、DroidSansFallback 等，许可见各字体目录内声明；其余第三方组件见 `THIRD_PARTY_NOTICES.md`。