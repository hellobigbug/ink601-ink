# INK601 自制固件 · 构建与刷写说明

本目录是 **OBOOK BC-601 / SiFli SF32LB52X** 墨水屏阅读器的自制固件产物。
源码在仓库 `firmware-sifli/`，这里只放可直接刷写的二进制。

## 产物

| 文件 | 作用 | 刷写地址 |
|---|---|---|
| `ftab.bin` | 分区表（A/B 各一份） | `0x62000000` 与 `0x62020000` |
| `main.bin` | HCPU 主镜像（含 UI / EPUB 引擎 / EPD 驱动） | `0x620A0000` |

`main.bin` 约 5.3 MiB，`ftab.bin` 约 11 KiB。

## 构建

依赖 SiFli SDK 与 `arm-none-eabi-gcc 14.2.1`。仓库根目录有 `build.ps1`：

```powershell
.\build.ps1                      # 默认 SDK 与工具链路径见脚本 param
.\build.ps1 -Jobs 8
```

编译完成后自动把 `main.bin` / `ftab.bin` 同步到 `release/`。

手动构建：

```bash
export SIFLI_SDK="D:/code/sifli-sdk/"
export RTT_CC=gcc
export RTT_EXEC_PATH="D:/code/toolchain/gnu_gcc/arm_gcc_14.2.1/bin"
export PYTHONPATH="$SIFLI_SDK/tools/build;$SIFLI_SDK/tools"
export PATH="$RTT_EXEC_PATH:$PATH"
export BC601_SKIP_JLINK_SCRIPT=1

cd firmware-sifli/project
scons --board=sf32-oed-epd_bc601 --board_search_path=.. --no-sf-pkg -j8
```

## 刷写

`firmware-sifli/flash.ps1`：

```powershell
.\firmware-sifli\flash.ps1 -Port COM8
```

设备没有磁铁时，脚本会先通过串口发 `reboot` 抢 bootloader 窗口，失败自动重试。

手动：

```bash
# 本固件 ptab.yaml 的 hcpu_flash_code.offset = 0x000A0000
# 换算到 NAND 物理地址：0x62000000 + 0x000A0000 = 0x620A0000
sftool -p COM8 -c SF32LB52 -m nand --connect-attempts 12 --before no_reset \
  write_flash --no-compress --verify \
  release/ftab.bin@0x62000000 release/ftab.bin@0x62020000 release/main.bin@0x620A0000
```

**地址不能和原厂混用**：原厂固件的 app 在 `0x62100000`，我们的在 `0x620A0000`。
bootloader 按 `ftab.bin` 里记的地址跳转，写错地址的表现就是开机全无输出。

## 恢复原厂固件

原厂包（`D:\code\刷机工具及固件\固件\bc_601_v10_epd(2)\bc_601_v10_epd`）
自带 `downfile.ini`，按里面的地址写：

```bash
sftool -p COM8 -c SF32LB52 -m nand --connect-attempts 12 --before no_reset \
  write_flash --no-compress --verify \
  ftab.bin@0x62000000 ftab_b.bin@0x62020000 bootloader.bin@0x62060000 \
  ER_IROM1.bin@0x62100000 sys.bin@0x62080000
```

已实测可恢复，串口能正常输出启动日志。

## 源码 vs 产物

`release/main.bin` 是**最后一次成功编译**并同步的产物。
改了 `firmware-sifli/src` 之后要重新跑一次 `build.ps1`，否则刷到的是旧界面。

## 已知限制

- **EPD 时序引脚未上机核对**：`epd_pin_defs.h` 里
  CLK/LE/OE/SPH/STV/CPV/GMODE = 18/20/21/22/51/53/54，
  来源是 `bc-601_v10` 原厂固件 `BSP_LCD_PowerDown` 的 `movs` 立即数。
  首次上电若花屏/不出图，优先核对这 7 个数。
- 首次进入「书架」会扫描 TF 卡并解析 EPUB，约需 15–20 秒（阻塞 UI）。
  扫描完成后首页的「继续阅读 / 最近在读」才会有内容。
- 16 级灰需要 GL16/GC16 波形驱动，纯黑白区域才走快速局刷。