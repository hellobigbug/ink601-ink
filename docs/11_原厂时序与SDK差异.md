# 自制固件与官方开源的差异盘点

> 记录时间：2026-12-09
> 对比基准：`OpenSiFli/EPD_Reader` 的 `epdiy-epub/`（板级模块与 EPD 驱动来源）、
> `OpenSiFli/SiFli-SDK`（官方 SDK）
> 我方：`firmware-sifli/`，实际编译用 SDK 为 `sifli-sdk` 2.5.0 快照

这份文档回答两个问题：**我们相对官方开源改了什么**，以及**这些改动里哪些是
非改不可的移植，哪些是应该清理的调试脚手架**。

---

## 一、总体结论

偏离集中在四块：

1. **BC-601 板级 bring-up** —— EPD 全部引脚整体换位；没有 TPS 电源芯片，改由
   AW9523B + FP9931 软件 I2C 控制；GT967 触摸；NAND 存储 + 原厂分区布局；
   TF 卡供电与 USB MSC。
2. **启动与链接** —— SBL 栈 8KB→16KB；ftab 增加 bootloader 条目；
   构建期放行原厂布局。
3. **SDK 文件系统与构建** —— elm-fat 支持普通块设备（TF 卡）与多分区；
   增加工程级链接模板钩子。
4. **配置重调** —— NAND / PSRAM / SPI1 MSD、4 个按键、16KB 主线程栈、
   内置波形替代 bin 波形。

另有大量**调试脚手架**（18 条 msh 诊断命令、启动阶段码、BKP 诊断），
占改动量比例不低，交付前应剥离或加编译开关。

时序参数本身**与原厂一致**：12 个字段里 10 个完全相同，2 个不同
（`LDL`、`FDL`）在原厂和我们的代码里都没有读者。真正剩下的几何差异是
**行长 1032 vs 1024**（见 6.5），这是显示异常当前最可疑的一项。

---

## 二、板级与驱动层差异

比较基准：`epdiy-epub/sf32-oed-epd_base`、`sf32-oed-epd_v11/v12`
（v11 与 v12 只差板名符号，BC-601 的结构同时等价于两者）、`epdiy-epub/src/boards`。
忽略空白差异。

### 2.1 `sf32-oed-epd_base/`（9 个文件，只有 2 个有改动）

| 文件 | 改动 | 性质 |
|---|---|---|
| `Kconfig.board` | 为 BC601 增加整套 EPD 引脚条件默认值（LE 9→23、OE 5→19、SPH 6→20、STV 0→14、CPV 1→15、GMODE 3→17、CLK 4→18、D0–D7 7/8/37/39–43→21/22/51/53–57），新增 `TSC_USING_GT967=y` | 必要移植 |
| `bsp_pinmux.c` | BC601 下跳过 `TPS_WAKEUP/TPS_PWRCOM/TPS_PWRUP` 三个引脚（板无 TPS，这三脚被 AW9523B I2C 与 PA44 霍尔占用） | 必要移植 |

其余 7 个文件（`board.h`、`bsp_board.h`、`bsp_init.c`、`bsp_power.c`、
`bsp_lcd_tp.c`、`battery_table.c`、`SConscript`）与官方**完全一致**。
这一点很重要：电源管理、PSRAM、NAND 退出低功耗都是官方实现，没有改。

### 2.2 `sf32-oed-epd_bc601/`（新增板级目录）

| 文件 | 改动 | 性质 |
|---|---|---|
| `hcpu/Kconfig.board` | 板名 BC601；新增 `TOUCH_IRQ_PIN=26`；新增 `BC601_APP_PURE_XIP`（默认关闭，见 2.4） | 必要移植 |
| `lcpu/Kconfig.board` | 板名 BC601；`rsource` 改指 `../../sf32-oed-epd_base/Kconfig.board` | 必要移植 |
| `hcpu/board.conf` | 新增 I2C3；MPI1 mode3→6、QSPI1 16MB；MPI2 增 mode1、QSPI2 16→128MB；充电中断 26→44；MTD NOR→NAND；新增 USB MSC；SPI1 MSD 去掉插卡检测脚 | 必要移植 |
| `lcpu/board.conf` | LCPU 侧显式关闭 LCD / TOUCHD / LCDC | 必要移植 |
| `SConscript` | 依赖与组名改 BC601，挂 base 组；**无条件追加 `BC601_EARLY_DEBUG`** | 必要移植 + 调试残留 |
| `hcpu/rtconfig.py` | `JLINK_DEVICE` NOR→NAND | 必要移植 |
| `link.jinja2.jinja2` | 工程级链接模板，带 `BC601_APP_PURE_XIP` 开关 | 必要移植（开关默认关闭） |
| `ptab.yaml` | 128MB NAND + 原厂布局（ftab 128KB、SBL@0x60000） | 必要移植 |
| `bc601_epd_power.c` 前段 | 软件 I2C 驱动 AW9523B（电源轨）、FP9931（EPD 电压）、LM3630A 前光、GT967 总线，对外提供 `oedtps_*` | 必要移植 |
| `bc601_epd_power.c` 后段 | 18 条 msh：`awtest/tptest/tpdbg/tprt/awhwtest/light/blreg/touchdbg/touchdump/tpstat/fbhist/fullref/fbdump/fbink/mixdump/fbblack/fptemp/ftglyph` | 调试残留 |
| `bc601_board_init.c` | 复制 SDK 的 `rt_hw_board_init`，每步写 RTC BKP7R 阶段码 | 调试残留 |
| `bc601_early_debug.c` | SystemInit / SBL 最早期 UART1 心跳与 BKP 阶段码 | 调试残留 |

### 2.3 `src/boards/`（官方 41 个文件，我方 45 个）

| 文件 | 改动 | 性质 |
|---|---|---|
| `display_dbi/epd_pin_defs.h` | BC601 下把 `TPS_*` 宏置空 | 必要移植 |
| `display_dbi/epd_tps.c` | BC601 下剔除 TPS65185 实现，改由 `bc601_epd_power.c` 提供 | 必要移植 |
| `display_dbi/epd_configs_opm060d.c` | 用从原厂 `epdui.bin` 提取的 YZC085 14 温度档 × 30 帧波形表替换原表；温度分档与 full/partial 选择重写 | 必要移植 |
| 同上 | 自造 12 帧快刷表 + `fastwave`（默认关闭，注释自认有行末残影） | 实验性，待确认 |
| `display_dbi/epd_display.c` | 尺寸兜底；温度取 FP9931 实测；新增 full/gl16/partial/fast 策略、周期 GC16 清屏、休眠下电；每次刷屏前把 PA20 重新复用为 LCDC DC | 必要移植 |
| `display_dbi/SConscript` | `BSP_USING_BUILT_LCD` 拼写改为 `BSP_USING_BUILTIN_LCD`，否则驱动不参与编译 | 必要移植 |
| `SConscript` | `Glob('*.cpp')` 改为同时收 `*.c` | 必要移植 |
| `SF32Paper.cpp` | PSRAM 异步快照双缓冲 + 完成信号量，主循环不再被 EPD 扫描阻塞；lcd 缺失时判空；挂 SD 前把 SPI 脚复用回 SPI1 | 必要移植 |
| `SF32PaperRenderer.h` | 增加 `m_scan_buffer`、`m_rescan_pending`、`s_scan_sem` | 必要移植 |
| `controls/Actions.h` | 删除旧 UI 动作，新增 `UI_TOUCH_EVENT` | 必要移植 |
| `controls/SF32_ButtonControls.cpp` | 三个实体键：PA34 电源（短按睡眠/唤醒、长按关机）、PA30 下翻、PA38 上翻；不注册 PA33 ADC 键（与 LM3630A 冲突） | 必要移植 |
| `controls/SF32_TouchControls.*` | 改为原始触摸入队 + GT6972 100Hz 去重合并 | 必要移植 |
| `touch/gt967/gt967.c` | 手工 I2C1、地址 0x5D、4 字节地址协议；按点数做按下/抬起门控 | 必要移植 |
| `battery/ADCBattery.cpp` | 补 `CHG_STATUS` 默认 27 | 必要移植 |
| `elm_partition.c` | FatFs `VolToPart[]`：flash0 分区 0、TF 卡 MBR 分区 1 | 必要移植 |
| `tf_power.c` | 开机使能 PMU PERI_LDO3_3V3 给 TF 卡供电，否则块读超时 | 必要移植 |
| `usb_disk.c` | USB MSC 代理块设备 `usbdisk` | 必要移植 |
| `ui_board.cpp` | UI 与板级驱动的函数级桥接层 | 必要移植 |

### 2.4 一个需要纠正的默认值

`BC601_APP_PURE_XIP` 的 Kconfig 默认值原本是 `y`，但**实际编译出的固件是关闭的**：

```
.config:  # CONFIG_BC601_APP_PURE_XIP is not set
main.map: .retm_data  VMA 0x20002c00  LMA 0x10000204   ← 保留了搬运段
```

也就是说，"纯 XIP"方案已经回退（见 `docs/10` 弯路 4），但默认值没跟着改回来。
**如果此时做一次干净构建，会重新打开纯 XIP，产出刷上去不启动的固件。**
本次已把默认值改为 `n`，并改写了注释说明原因。

---

## 三、SDK 补丁 `bc601-sdk.patch`

规模：7 个文件，+189 / −1 行。

| SDK 文件 | 改动 | 性质 |
|---|---|---|
| `example/boot_loader/.../butterflmicro/board/main.c` | SBL 里插 `[SBL:*]` 阶段标记 | 调试残留（可拆出） |
| `example/boot_loader/.../ram_v2/link.jinja2` | SBL 栈 `0x2000`→`0x4000` | 必要移植 |
| `rtos/.../elmfat/dfs_elm.c` | `BC601_RAW_BLOCK_DISK` 下把非 MTD 块设备当 raw 直通 | 必要移植 |
| `rtos/.../elmfat/ffconf.h` | 同一宏下 `FF_MULTI_PARTITION` 0→1 | 必要移植 |
| `tools/build/building.py` | 增加 `BC601_LINK_TEMPLATE` 工程级链接模板钩子 | 必要移植 |
| `tools/build/sdk_resource.py` | `BC601_SKIP_JLINK_SCRIPT=1` 时跳过 JLink 脚本生成 | 必要移植（workaround） |
| `tools/build/validate_ptab_v3.py` | `BC601_ALLOW_FACTORY_LAYOUT=1` 放行原厂布局 | 必要移植 |

### 可应用性核验结果

- 我方 SDK `sifli-sdk`：`git apply --check` 失败（7 个文件均已应用），
  `git apply --check --reverse` **通过**——证明补丁与工作区改动逐字一致。
- 官方 `EPD_Reader_official/SiFli-SDK/` **是未初始化的 git submodule**，
  目录为空，固定在上游 commit `8a1eb8a`。因此「对官方快照做 dry-run」当前做不了。
- 补丁基线文件 `SDK_BASE_COMMIT.txt` 记录的是 `47106e5` / `9dac34e`，
  **这两个对象不在我方单 commit 快照里**，说明补丁实际绑定的是 SDK 2.5.0 快照，
  与上游 `8a1eb8a` 是否一致尚未验证。

**结论**：补丁在我方环境可用且可逆，但对上游的干净应用性**未验证**。
需要时先 `git submodule update --init`，再重做 dry-run。

---

## 四、配置差异（硬件相关）

基准取官方 `project/proj.conf`、`v11/board.conf` 与 Kconfig 默认值。

| 选项 | 官方默认 | 我方实际 | 判断 |
|---|---|---|---|
| 存储介质 | `RT_USING_MTD_NOR=y` | NAND，NOR 关闭 | 必要 |
| MPI / 内存 | MPI1 mode3、QSPI2 16MB | MPI1 mode6/16MB、MPI2 mode1/128MB、QSPI2 128MB、PSRAM1 开、`PSRAM_CACHE_WB=y` | 必要，容量映射待确认 |
| SDIO | 未启用 | 显式关闭；`RT_USING_SPI_MSD=y`、`MSD_SPI_BUS_NAME="spi1"`、检测脚 `-1` | 必要 |
| 文件系统 | `CODE_PAGE=936`、单分区 | `CODE_PAGE=437`、`MAX_SECTOR_SIZE=4096`、`DRIVES=2`、`FF_MULTI_PARTITION=1` | **待确认**（437 可能影响中文文件名） |
| EPD 波形 | `EPD_WAVEFORM_USE_BIN=y` | 关闭，波形烧进 C 表 | **待确认**（与波形替换配套） |
| 触摸 | 按板选 FT5446 / GT967 | `TSC_USING_GT967=y`、`TOUCH_DEVICE_NAME="i2c1"` | 必要 |
| 按键 | `BUTTON_MAX_NUM=3` | `4` | 必要 |
| 主线程栈 | `65536` | `16384` | **待确认**（缩小 4 倍） |
| 低功耗 | choice 默认 `PM_DEEP_ENABLE` | `PM_STANDBY_ENABLE` | **待确认** |
| USB | 未配置 MSC | `RT_USB_DEVICE_MSTORAGE=y`、`usbdisk`、线程栈 8192 | 必要 / 新增功能 |
| 充电中断脚 | 26 | 44 | 必要 |
| I2C | I2C1/2/4 | 增加 I2C3 | 必要 |
| 网络 | LWIP 2.1.2、TCP 栈 4096 | LWIP 2.0.3、TCP 栈 1024 | **待确认** |
| 蓝牙 | 完整 BT 栈（PAN/HID/BTS2） | `BSP_BLE_SIBLES` + BLE 连接管理 | **待确认** |

两处声明与实际不一致，需要修正：

1. `project/proj.conf` 同时写了 `PM_LIGHT_ENABLE` / `PM_DEEP_ENABLE` /
   `PM_STANDBY_ENABLE`，但三者在 SDK 里是 **choice（单选）**，
   最终 `.config` 只剩 STANDBY。要么改成单选写法，要么确认实际想要哪一种。
2. 我方 `project/` 下没有官方那份 `project/Kconfig`。SDK 的 `building.py`
   会在构建目录动态生成，不影响编译，但按官方目录结构对比时会显示缺失。

---

## 五、调试残留与待清理

### 5.1 编译进固件的调试代码

| 位置 | 内容 |
|---|---|
| `project/SConstruct`、`sf32-oed-epd_bc601/SConscript` | 全局 `BC601_EARLY_DEBUG`、`BC601_NO_UART_MARK` |
| `bc601_early_debug.c` | `[M/P/Q/B]` 阶段码、UART1 心跳 |
| `bc601_board_init.c` | BKP7R 阶段码版 `rt_hw_board_init` |
| `bc601_epd_power.c` 后段 | 18 条 msh 诊断命令（`light` / `blreg` 可留作产测） |
| `src/main.cpp` | `[BOOT]`/`[tf]`/PSRAM/字体打印；msh `usbstat/sdtest/pindump/usbdiag/uistate` |
| `epd_configs_opm060d.c` | `fastwave` + 12 帧快刷表（默认不启用） |
| `epd_display.c` | `epd_display_mixed_buffer/size`、`epd_display_set_always_full` |
| `SF32Paper.cpp` | `sf32_fb_histogram/get_px/black_bar(_wave)` |
| `SF32_TouchControls.cpp`、`gt967.c` | `bc601_ui_*` / `bc601_tp_*` 计数 |
| `ui_core.cpp`、`page_reader.cpp` | msh `uitap`/`uiswipe`/`uzones` |
| `lib/epdiy/epd_driver.c`、`font_ft.c` | msh `fillstat`、`fontstat` |
| `sdk-patches/bc601-sdk.patch` | `main.c` 里的 `[SBL:*]` 标记 |

### 5.2 被 git 跟踪的临时文件

```
firmware-sifli/sf32-oed-epd_bc601/diag_cycle.py
firmware-sifli/sf32-oed-epd_bc601/hcpu/board.conf.bak
firmware-sifli/sf32-oed-epd_bc601/ptab.json.nor_disabled
firmware-sifli/sf32-oed-epd_bc601/__pycache__/*.pyc
firmware-sifli/sf32-oed-epd_bc601/hcpu/__pycache__/*.pyc
firmware-sifli/sf32-oed-epd_bc601/lcpu/__pycache__/*.pyc
```

`.gitignore` 已包含 `__pycache__/`，但文件早于规则被跟踪，需要 `git rm --cached`。

### 5.3 建议的清理顺序

1. 先移除被跟踪的 `.pyc` / `.bak` / `nor_disabled`（无引用，零风险）。
2. 给诊断命令统一加 `#if BC601_DIAG` 开关，默认关闭，出问题再打开。
3. 拆补丁：SBL 阶段码单独一份，必要改动单独一份。
4. `bc601_board_init.c` 与 SDK 等价性再确认一次，确认后删除。

### 5.4 槽位与布局重叠

原厂 HCPU 应用有两个槽，我们的表里两个槽指向同一地址：

| | 原厂 | 我们 |
|---|---|---|
| `ftab[4]` 槽 A | `0x62100000`，`0x360000` | `0x620A0000`，`0x600000` |
| `ftab[8]` 槽 B | `0x62460000`，`0x360000` | **`0x620A0000`**，`0x600000` |

跑哪个槽由 `sec_configuration` 末尾的 `running_imgs[CORE_HCPU]` 指针决定
（两份表都是 `0x62001400` → `imgs[2]` → `ftab[4]` → 槽 A），SBL 的
`select_boot()` 再按 RTC 备份寄存器 `RTC_BACKUP_NAND_OTA_DES` 做切换与回滚。

**B 槽同址不是配置错误**：`tools/build/gen_ftab.py` 里写死

```python
entries[PartitionIndex.HCPU_IMAGE]      = (base_addr, size, xip_addr, 0)
entries[PartitionIndex.HCPU_IMAGE_PONG] = (base_addr, size, xip_addr, 0)
```

SDK 没有提供第二个地址的入口。本方案不走 OTA，没必要为此改 SDK 生成器。

**真正的影响是覆盖**。我们的应用区 `0x620A0000..0x626A0000`：

| 原厂区域 | 范围 | 被覆盖 |
|---|---|---|
| `sys`（384KB） | `0x62080000`–`0x620E0000` | 后 256KB |
| 应用槽 A | `0x62100000`–`0x62460000` | 全部 |
| 应用槽 B | `0x62460000`–`0x627C0000` | 前 1.5MB |

所以：

1. 刷过我们固件的设备，NAND 里没有可运行的原厂镜像。屏幕上如果还显示完整
   原厂界面，那是墨水屏保留的上一幅画面，不是从 NAND 跑起来的。
2. 早期"进了原厂固件但字体全是方块"的现象，地址算术对得上：原厂 app 还在
   `0x62100000` 跑，而 `sys` 里 2/3 的资源已被我们的应用写坏。
3. 恢复原厂时必须**同时写回 `sys.bin` 和两个应用槽**，只写槽 A 不够——
   状态机一旦切到槽 B，载到的是我们的残数据。

已修正：新增 `firmware-sifli/restore-factory.ps1`（按 `downfile.ini` 写全六个
区域并回读校验），`BUILD.md` 的手工命令补上 `ER_IROM1.bin@0x62460000`，
`flash.ps1` 增加应用区大小上限检查（超出 6MB 直接拒绝）。

---

## 六、原厂 EPD 时序参数（已逆向确认）

### 6.1 数据来源与方法

- 符号 `epd_get_timing_config` 在 `factory_hcpu.axf` 的 `0x1013F480`，
  函数体只有 `ldr r0,[pc,#0]` + `bx lr`，返回静态实例
  `epd_get_timing_config.timing_config @ 0x1025017C`（大小 `0x30`）。
- DWARF 的 `EPD_TimingConfig` 字段顺序与我们 `epd_configs.h` **完全一致**。
- 48 字节原始内容（文件偏移 `0x2501BC`）：

```
18000000 00000000 00000000 00000000
bd000000 01000000 00000000 53000000
01000000 03000000 08040000 05000000
```

### 6.2 逐字段对比

| 字段 | 原厂 | 我们 | 一致 |
|---|---:|---:|---|
| `sclk_freq` | 24 | 24 | ✓ |
| `SDMODE` | 0 | 0 | ✓ |
| `LSL` | 0 | 0 | ✓ |
| `LBL` | 0 | 0 | ✓ |
| `LDL` | **189** | 256 | ✗ |
| `LEL` | 1 | 1 | ✓ |
| `GSTA` | 0 | 0（隐式） | ✓ |
| `fclk_freq` | 83 | 83 | ✓ |
| `FSL` | 1 | 1 | ✓ |
| `FBL` | 3 | 3 | ✓ |
| `FDL` | **1032** | 758 | ✗ |
| `FEL` | 5 | 5 | ✓ |
| VCOM | 1050 | 1050 | ✓ |

原厂 `LDL = 758/4 = 189`（面板短边），`FDL = 1032`（长边物理值）；
我们按"横屏 HOR/VER"的命名填成了 `1024/4` 和 `758`，语义对调了。

**但这两项不影响波形输出**：原厂的 `epd_load_and_send_pic` 只读
`+0x00/+0x04/+0x08/+0x0C/+0x14/+0x1C`，`LCD_WriteMultiplePixels` 只读
`+0x04/+0x1C/+0x20/+0x24/+0x2C`。`LDL`、`GSTA`、`FDL` 在原厂 ELF 里
**没有任何读者**，我们自己的送图路径同样不读。所以这两个字段不一致只是
表象，不是显示异常的原因。

### 6.3 sclk / fclk 的最终落点

- **sclk 24 MHz**：`LCD_Init` 把 `sclk_freq × 1e6` 写进 `Init.freq`，
  `SetFreq` 按 `pw = ceil(HCLK/24MHz)` 算分频写进 `LCD_IF_CONF`。
  240 MHz 时 `pwl=pwh=5`（字段值 `0x5140`），144 MHz 时 `0x30C0`，
  48 MHz 时 `0x1040`——**三种档位下 DBI 时钟都是 24 MHz**。
- **fclk 83 kHz 不是寄存器**：它只参与软件延时 `500/83 = 6 µs`，
  用于 GMODE / STV 脉冲间隔。两边的算法相同。

### 6.4 刷新帧数

原厂 `EpdDrawMode` 是 `AUTO / GC16 / GC16_LOCAL / DU`，数值上对应我们的
`FULL(2) / PARTIAL(3)`。帧数不写死在代码里，来自波形文件表项：

| 来源 | 全刷 GC16 | 局刷 GC16_LOCAL |
|---|---:|---:|
| `epd_waveform.bin`（14 温区） | 30 | 30 |
| `epd_waveform.csv`（slot0） | 32 | — |
| `partial12/32/45.csv` | — | 32（文件名与内容不符） |
| `partial24.csv` | — | 24 |

出厂 `app_config.ini` 是 `WAVEFORM_FILE_LOAD_MODE=2`（CSV 优先），
所以原厂实际是**全刷 32 帧**、局刷 32 帧（NVM 选 24 时才是 24）。
我们内置表是 30/30，对应的是原厂 **bin 模式**的数值。
这属于刷新观感差异，不影响正确性。

### 6.5 更可疑的一处：行长 1032 vs 1024

原厂整条链路按 **1032 像素/行** 工作（1024 可视 + 8 哑列），我们按 1024：

| 项 | 原厂 | 我们 |
|---|---|---|
| `LAYER0_CONFIG` | `0x10204FFC`，width = `(>>13)&0x1FFF` = **258**（1032/4） | `0x10200FFC`，width = **256**（1024/4） |
| `LAYER0_BR_POS` / `CANVAS_BR_POS` | `0x101`（257） | `DISPLAY_LINE_CLOCKS-1` = 255 |
| 每行长度 | `mov.w r3,#1032`，行步进 `0x408` | 1024，步进 1024 |
| 行数 | 758 | 758（相同） |

每行少 8 个像素时钟，面板控制器的数据与 LE 会对不齐；如果引脚映射已经改对
而画面仍异常，**这一项比时序结构体更可能是原因**。

若要改，需要一起动的地方（缺一处都会错位）：

1. `LCD_HOR_RES_MAX` 1024 → 1032（或单独引入"行时钟数"常量，可视区仍是 1024）
2. `epd_display.c` 里 `LAYER0_CONFIG` 的 width 字段、`BR_POS`
3. `epd_load_and_send_pic` 的每行长度与行步进
4. `mixed_framebuffer` / `epic_out_buffer` 的分配大小与索引
5. 波形 LUT 的输入位宽（4bpp 时每行 258 × 4bit）

**尚未实施**：这项改动面较大，且当前设备不在线，无法验证。

### 6.6 未能确定的项

- 原厂 `lcdc_int_cfg` 的静态初值（`lcd_itf`、`color_mode`）落在
  `0x60BF5908`–`0x60BFAA60` 的空洞里，**没有文件镜像**，读不出来。
  第 6.3 节的 DBI 8-bit 分支是按我方源码的接口类型推断的；若是 DBI16/AHB，
  改写的寄存器不同，但实际时钟仍是 24 MHz。
- 具体局刷帧数取决于设备 NVM 的 `local_data_nvm_epd_partial_mode`，
  以及 TF 卡 `/sd0/.waveform` 是否覆盖内置表。

---

## 七、复现方式

```bash
# 板级差异
diff -r <官方>/epdiy-epub/sf32-oed-epd_base firmware-sifli/sf32-oed-epd_base
diff -r <官方>/epdiy-epub/src/boards firmware-sifli/src/boards

# 补丁状态
git -C <SDK> apply --check --reverse sdk-patches/bc601-sdk.patch   # rc=0 表示已应用

# 跟踪的临时文件
git ls-files | grep -E '__pycache__|\.pyc$|\.bak$|nor_disabled'

# 原厂时序表
arm-none-eabi-objdump -t factory_hcpu.axf | grep -i timing_config
arm-none-eabi-objdump -s --start-address=0x1025017C --stop-address=0x102501AC factory_hcpu.axf
```
