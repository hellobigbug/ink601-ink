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
```

补丁内容：
- SBL：入口阶段码、栈从 8KB 增到 16KB（8KB 时 `boot_images_help` 一进函数就栈溢出）
- 构建脚本：允许原厂分区布局、跳过 JLink 脚本生成、使用板级链接模板
- elm-fat：TF 卡这类普通块设备的直通读写，以及 `FF_MULTI_PARTITION`

## 刷写

```powershell
.\firmware-sifli\flash.ps1 -Port COM8
```

脚本先通过串口发 `reboot` 抢占下载窗口，写入后回读三块镜像的头部做校验。

手动：

```bash
sftool -p COM8 -c SF32LB52 -m nand --connect-attempts 12 --before no_reset \
  write_flash --no-compress --verify \
  release/ftab.bin@0x62000000 release/ftab.bin@0x62020000 \
  release/bootloader.bin@0x62060000 release/main.bin@0x620A0000
```

## 恢复原厂固件

用 `firmware-sifli/restore-factory.ps1`：

```powershell
.\firmware-sifli\restore-factory.ps1 -Port COM8 [-FactoryDir <原厂包目录>]
```

原厂包自带的 `downfile.ini` 是权威清单。注意 **应用有两个槽位**，必须都写：

```bash
sftool -p COM8 -c SF32LB52 -m nand --connect-attempts 12 --before no_reset \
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

## 调试

串口 COM 口，1,000,000 波特率。启动时依次输出 `[SBL:...]`（bootloader 阶段）和 `[BOOT] ...`（应用启动阶段）。
msh 诊断命令：`uistate`、`fbhist`（帧缓冲灰阶分布）、`fbink <y0> <y1>`（黑色像素包围盒）、`fillstat`、`uitap <x> <y>`。

## 已知限制

- **屏幕显示尚未验证**。启动链路（SBL → 分区表 → 应用）已在真机确认，
  但屏幕信号引脚映射的修正（官方开发板默认值 + 14）还没上机验证。
  时序参数已与原厂逐字段核对：12 项中 10 项相同，不同的 2 项在两边都没有读者。
  当前最可疑的是**行长**：原厂按 1032 像素/行送数（1024 可视 + 8 哑列），
  我们按 1024。详见 `docs/11_原厂时序与SDK差异.md` 第 6.5 节。
- **应用区余量只剩约 700 KB**（5.31 MB / 6 MB）。超过 6 MB 会撞上
  `dfu_flash_code`（`0x626A0000`），`flash.ps1` 会直接拒绝刷写。
- 首次进入「书架」会同步扫描 TF 卡上的 EPUB，期间界面无响应，约 15–20 秒。
- 启动日志里的 `[SBL:...]` / `[BOOT]` 是调试输出，功能稳定后应移除。

## 排障记录

移植过程中确认的 11 个根因、7 条走过的弯路，以及串口诊断手段，
见 `docs/10_固件移植排障记录.md`。

相对官方开源的改动清单（哪些是必要移植、哪些是调试残留），以及原厂 EPD
时序参数的逆向结果，见 `docs/11_原厂时序与SDK差异.md`。
