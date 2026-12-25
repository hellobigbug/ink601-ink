# INK601 自制固件 · 构建与刷写

目标设备：OBOOK BC-601（SiFli SF32LB52X，128MB SPI NAND，16MB PSRAM，YZC085 758×1024 墨水屏）。
源码在 `firmware-sifli/`，本目录放可直接刷写的二进制。

## 产物与刷写地址

| 文件 | 作用 | 刷写地址 |
|---|---|---|
| `ftab.bin` | 分区表 | `0x62000000`，备份写到 `0x62020000` |
| `bootloader.bin` | 二级 bootloader（SBL），由 SDK 构建 | `0x62060000` |
| `main.bin` | 应用固件（UI / EPUB 引擎 / EPD 驱动） | `0x620A0000` |

布局与原厂一致（SBL 在 `0x62060000`）。NAND 不能就地执行，SBL 会把应用拷到 PSRAM 再跳转。

## 构建

依赖：SiFli SDK（含 `middleware/bluetooth` 子模块）、`arm-none-eabi-gcc 14.2.1`、`scons`，以及 Python 包 `jinja2`、`rich`。

```powershell
.\build.ps1      # 编译并把 main.bin / ftab.bin / bootloader.bin 同步到 release\
```

SDK 必须打上 `firmware-sifli/sdk-patches/bc601-sdk.patch`：

```bash
git -C <SDK> apply <仓库>/firmware-sifli/sdk-patches/bc601-sdk.patch
# 蓝牙子模块：把标准 SPP 服务名从 SPP_TEST 改成 INK601-File
git -C <SDK>/middleware/bluetooth apply <仓库>/firmware-sifli/sdk-patches/bluetooth-spp-name.patch
```

补丁内容：
- SBL：入口阶段码、栈从 8KB 增到 16KB（8KB 时 `boot_images_help` 一进函数就栈溢出）
- 构建脚本：允许原厂分区布局、跳过 JLink 脚本生成、使用板级链接模板
- elm-fat：TF 卡这类普通块设备的直通读写，以及 `FF_MULTI_PARTITION`

## 刷写

```powershell
.\firmware-sifli\flash.ps1 -Port COMx
```

脚本先通过串口发 `reboot` 抢占下载窗口，写入后回读三块镜像的头部做校验。

手动：

```bash
sftool -p COMx -c SF32LB52 -m nand --connect-attempts 12 --before no_reset \
  write_flash --no-compress --verify \
  release/ftab.bin@0x62000000 release/ftab.bin@0x62020000 \
  release/bootloader.bin@0x62060000 release/main.bin@0x620A0000
```

## 恢复原厂固件

用 `firmware-sifli/restore-factory.ps1`：

```powershell
.\firmware-sifli\restore-factory.ps1 -Port COMx [-FactoryDir <原厂包目录>]
```

> 仓库自带 `official-firmware/images/`（九分区官方镜像）与 `official-firmware/restore/`（`restore_official.ps1`、`ImgDownUart.exe`、`ram_patch_52X_NAND.bin`、`sig_pub.der`、清单）。
> 完整整包恢复（九分区全写、清空用户数据）：`.\official-firmware\restore\restore_official.ps1 -Port COMx`。
> 也可用 `-FactoryDir` / 环境变量 `BC601_FACTORY_DIR` 指定别的官方包目录；`sftool` 通过 `-Sftool` 或环境变量 `SIFLI_SFTOOL` 指定。

原厂包自带的 `downfile.ini` 是权威清单。注意 **应用有两个槽位**，必须都写：

```bash
sftool -p COMx -c SF32LB52 -m nand --connect-attempts 12 --before no_reset \
  write_flash --no-compress --verify \
  ftab.bin@0x62000000 ftab_b.bin@0x62020000 bootloader.bin@0x62060000 \
  sys.bin@0x62080000 \
  ER_IROM1.bin@0x62100000 ER_IROM1.bin@0x62460000
```

为什么必须写槽 B：原厂 `ftab` 里 HCPU 应用占 `ftab[4]`（`0x62100000`）和
`ftab[8]`（`0x62460000`）两个槽。跑哪个槽由 `sec_configuration` 末尾的
`running_imgs[CORE_HCPU]` 指针决定，SBL 还会根据 RTC 备份寄存器
`RTC_BACKUP_NAND_OTA_DES` 在槽间切换、失败回滚。我们的 5.3MB 应用写在
`0x620A0000`，覆盖了原厂 `sys` 的后 256KB 和**两个**应用槽；只恢复槽 A 的话，
一旦状态机切到槽 B 就会载到我们的残数据。

同理，`sys.bin` 也必须一并刷回：我们的应用区从 `0x620A0000` 开始，切掉了
原厂 `sys`（`0x62080000`，384KB）的后 2/3。


> 调试、深度救砖与完整恢复官方整包的详细步骤见 `docs/14_调试_救砖与恢复官方.md`。

## 界面与刷新

阅读页与系统浮层为纯黑白全局主题：顶部浮动栏（返回 / 章节名 / 书签 · 目录，只在阅读设置打开时出现，
正常阅读全屏）、书签面板（列表直接 跳转 / 删除）、阅读设置（底部 字体 / 排版 / 显示 / 翻页 四栏，
点击展开）、下拉快捷（控制中心排布，含立即刷新 / 重启 / 关机 / 息屏）、目录；状态栏电池瘦身；
首页为「数字先行」排布（三格数字块 + 继续阅读卡 + 无框最近在读列表）。
翻页默认走清洁灰阶差分 + 水波纹式竖条带错相揭示，`/ui.cfg` 的 `ripple_steps`（1–32，默认 8）控制扫过步数；
打开书籍首帧、换字体 / 改排版后的首帧做一次白场全刷。旧底部五按钮工具栏已移除。
说明见 `docs/13_界面v2改版_20261225.md`。

## 调试

串口 COM 口，1,000,000 波特率。启动时依次输出 `[SBL:...]`（bootloader 阶段）和 `[BOOT] ...`（应用启动阶段）。
msh 诊断命令：`uistate`、`fbhist`（帧缓冲灰阶分布）、`fbink <y0> <y1>`（黑色像素包围盒）、`fillstat`、`uitap <x> <y>`。

**刷之前先听，不要先写。** 当前的刷写链路依赖应用里的 msh 收 `reboot`
来抢下载窗口；应用没起来时这条路整体失效，而固件里**还没有独立的 BOOT 入口**。

```powershell
# 1) 先监听 30 秒，看有没有 [SBL]/[BOOT]
#    有输出 → 固件在跑，别刷，直接查
#    无输出 → 进第 2 步
# 2) 再读回 64 字节，跟 release/ 比对
sftool -p COMx -c SF32LB52 -m nand --before no_reset --connect-attempts 6 `
  read_flash "$env:TEMP\probe.bin@0x62000000:00000040"
# 3) 读得到 → 芯片活着，可以安全重刷
#    读不到 → 才考虑硬件入口（CH340 的 DTR/RTS 是否接复位脚、板上有无 BOOT 焊盘）
```

两种失败报错含义不同，别混淆：

| 报错 | 含义 |
|---|---|
| `Failed to connect to the chip` | 芯片没响应同步包，卡在更早的位置 |
| `Timeout("waiting for shell prompt")` | **stub 已发进去**，在等芯片回提示符——更靠后一步 |

另外：`write OK` 只代表 `sftool` 退出码为 0，**不等于写进去了**。
真正的证据是脚本末尾的回读逐字节比对；没跑到那一步就说明未被验证。

## 已知限制

- **真机验证**：当前界面与翻页刷新已在 OBOOK BC-601 实机验证通过（2026-12-25）；早期移植记录仍见
  `docs/10_固件移植排障记录.md`（部分结论已随后续修复过期）。
- **应用区余量有限**（约 6 MB 上限）：超过 6 MB 会撞上 `dfu_flash_code`（`0x626A0000`），
  `flash.ps1` 会直接拒绝刷写；当前 `main.bin` 约 3.6 MB。
- 首次进入「书架」会扫描 TF 卡上的 EPUB，书较多时会有短暂等待。
- 启动日志里的 `[SBL:...]` / `[BOOT]` 是调试输出。

## 排障记录

移植过程中确认的 11 个根因、7 条走过的弯路，以及串口诊断手段，
见 `docs/10_固件移植排障记录.md`。

相对官方开源的改动清单（哪些是必要移植、哪些是调试残留），以及原厂 EPD
时序参数的逆向结果，见 `docs/11_原厂时序与SDK差异.md`。
