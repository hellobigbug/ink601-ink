# TF/SD 卡块读失败分析（READ-ONLY）

## 一、结论速览

1. **【已确认，运行期主因】PA24/PA25/PA28/PA29 运行期实际是 GPIO 下拉，不是 SPI1。**
   上一轮“pindump func=106/107/110/111 已复用为 SPI1”判断有误：本 SDK 中
   106/107/110/111 = `GPIO_A24/A25/A28/A29`，SPI1 是
   `326=SPI1_CLK / 327=SPI1_CS / 328=SPI1_DI / 329=SPI1_DIO`（枚举由
   `drivers/cmsis/sf32lb52x/bf0_pin_const.h` 中 `pin_function` 顺序计算，共 872 项）。
   实测 `pindump`：`38/39/42/43 → func=106/107/110/111 mode=3(PULLDOWN)`。
   即 MISO(PA25) 被内部下拉 = 恒读 0x00；运行期 `msd_reinit` 在 CMD0 就超时、USB MSC 读 6s 超时、
   `sdtest` 永远 n=0 都可由此完全解释。
   断线源：`src/main.cpp:691` 进入 UI 即调用 `board->sleep_filesystem()`；主循环 500ms 无 UI 消息
   (`main.cpp:958-961, 977-980`) 再次调用；`src/boards/SF32Paper.cpp:96-101` →
   `sf32-oed-epd_base/bsp_lcd_tp.c:155-162 SD_card_power_off()` 把四根线切成 GPIO 下拉。
   **凡 UI 空闲 >0.5s 时抓到的 SD 测试数据都无效。**
   醒来路径 `SF32Paper.cpp:103-118` 会 `SD_card_power_on()`，但 `msd_reinit` 以
   `rt_pin_read(27)` 为条件；`硬件手册.md:235` 记载检测脚是 **PA33**，项目 BSP 写成 PA27
   (`bsp_pinmux.c:139`)，读 27 恒为“无卡”，醒来后经常不重初始化。

2. **【高概率，启动期主因】SPI 模式/控制器复位与官方不一致。**
   官方固件全程 **Mode 3**：`rt_msd_init@0x101c4988` 起始配置字节 `0x807`（mode=3,width=8），
   max_hz=400000（字面量 `0x101c4d58`）；读完 CSD 后在 `0x101c545e-0x101c546c` **再次**
   `rt_spi_configure`（0x807 + `TRAN_SPEED-8MHz`，常量 `0x101c55f8=0xFF85EE00`）。
   由于此时 `bus->owner==device`，该调用会真正下发 → 走 `HAL_SPI_Init`，把控制器/FIFO/状态机复位。
   本项目 `spi_msd.c:614` 用 Mode 0，且 `spi_msd.c:1309-1320` 的二次配置被 `#if 0` 关掉——控制器在
   16B CSD 传输后从不复位。驱动其余逻辑（`_send_cmd`/`_read_block`/`_wait_ready`/CS 的
   HOLD_FRAME_LOW=0x4000、PM 计数、`_msd_idle_enter`）与官方逐条一致（官方 `spixfer@0x101e35d8`、
   `_send_cmd@0x1010c574`、`_read_block@0x10102794`、`_wait_ready@0x1015728c`），差异只在配置与复位。

3. **【中，电气/时序】官方 TF 上电比本项目更“厚”。**
   `BSP_TF_Pinmux@0x20042704`：func 0x149/0x148/0x146/0x147=329/328/326/327，pull 0/0x30/0/0，
   随后 **DS0=1 且 DS1=1（12mA）**；`BSP_TF_Power_Up@0x200427d6` 再开 LDO3。
   `pwr_ctrl_tf@0x20055770`：上电→`mdelay(50)`→`msd_request_reinit`；
   `_msd_reinit_entry@0x1002fc68` 重试 3 次、间隔 300ms。
   本项目只有 DS0（8mA），无 50ms/重试。注意 `HAL_PMU_ConfigPeriLdo` 对 A4/B4（IDR&0xff==7/0x0F）
   直接 no-op，**“bit16=1”回读不能证明轨已稳定**，需读 `0x5000b004` 确认芯片版本。

MSC 确认：`_function_enable@0x1002d698` 打开 `"sd0"`（字符串 `0x1028711c`）并做
`RT_DEVICE_CTRL_BLK_GETGEOME`——U 盘后端就是 SPI MSD，读失败与 USB 栈无关。

PM 已排除：`pm.c:882-906` 的 `rt_pm_hw_device_start/stop` 只是计数器；`drv_spi.c:928-931/1116-1122`
仅在每次 xfer 前后 request/release IDLE；SPI 未注册 PM suspend ops，boot 后不会关 SPI1。
官方 CMD17/CMD18 差异（`rt_msd_sdhc_read@0x101c57b0` 用 CMD18）与本故障无关。

## 二、根因排序

- **H1（确认）** 休眠路径拔线：运行期 0x00/CMD0 超时全部由此解释。
- **H2（最可疑）** Mode 0 + 缺 CSD 后 `rt_spi_configure`（HAL 复位）。若控制器在 CSD 尾段残留帧状态，
  下一次 xfer 收不到卡的 0xFE，表现为 MISO=0；是否发生取决于复位相位，符合“整芯片复位偶好、
  `reboot` 恒坏”。
- **H3（中）** 卡供电/驱动强度不足 + 无重试，症状与项目自己注释“不上 LDO：init/CSD 过、块读必超时”同形。
- **H4（低）** 软重启前卡被 CS 长时间拉低（GPIO 下拉）但未掉电，卡状态延续；官方 power-down 会同时关 LDO3。

## 三、推荐补丁（按验证顺序，diff 可直接套用）

**Step 1（验证 H1，不改驱动）**
```diff
--- a/src/main.cpp
+++ b/src/main.cpp
@@
-static int sdtest(int argc, char **argv){
+extern "C" void SD_card_power_on(void);
+static int sdtest(int argc, char **argv){
@@
-  bc601_tf_power_cycle();
+  SD_card_power_on();          /* 先复用 SPI1，再 reinit */
+  rt_thread_mdelay(50);
   rt_kprintf("sdtest: msd_reinit=%d\n", (int)msd_reinit());
```
`pindump` 增加名字判断：`f==GPIO_A24/A25/A28/A29` 时打印 `! not SPI1`。

**Step 2（验证 H2，改 SDK 驱动；第一轮先只测 400k 复位，单变量）**
```diff
--- a/rtos/rtthread/components/drivers/spi/spi_msd.c
+++ b/rtos/rtthread/components/drivers/spi/spi_msd.c
@@ rt_msd_init 初始配置
-        cfg.mode = RT_SPI_MASTER | RT_SPI_MODE_0 | RT_SPI_MSB;
+        cfg.mode = RT_SPI_MASTER | RT_SPI_MODE_3 | RT_SPI_MSB;
@@ 读完 CSD 之后
-#if 0
     {   /* 与官方一致：CSD 后重配 = HAL_SPI_Init 复位控制器 */
         struct rt_spi_configuration cfg_d;
         cfg_d.data_width = 8;
-        cfg_d.mode = RT_SPI_MASTER | RT_SPI_MODE_0 | RT_SPI_MSB;
-        cfg_d.max_hz = CARD_AUTO_HZ_runtime;
+        cfg_d.mode = RT_SPI_MASTER | RT_SPI_MODE_3 | RT_SPI_MSB;
+        cfg_d.max_hz = 400 * 1000;      /* 通过后再换官方公式 */
         cfg_d.frameMode = RT_SPI_MOTO;
         rt_spi_configure(msd->spi_device, &cfg_d);
     }
-#endif
```
第二轮再 `max_hz = min(csd_hz, 48MHz) - 8MHz`（官方算法）。对照实验：仅把 Mode 改 3 不开二次配置，
可区分“模式敏感”还是“控制器未复位”。

**Step 3（H3）**
```diff
--- a/src/boards/tf_power.c
+++ b/src/boards/tf_power.c
@@
-    HAL_PIN_Set_DS0(PAD_PA24, 1, 1);
+    HAL_PIN_Set_DS0(PAD_PA24, 1, 1); HAL_PIN_Set_DS1(PAD_PA24, 1, 1);
     ...（PA25/PA28/PA29 同）
+    rt_thread_mdelay(10);
```

**Step 4（H1 正解）**
```diff
 void SF32Paper::wakeup_filesystem() {
     SD_card_power_on();
-    int card_state=rt_pin_read(27);
-    if(card_state == 0) msd_reinit();
+    rt_thread_mdelay(5);
+    msd_reinit();      /* 内置卡无需检测脚；检测脚应为 PA33 而非 PA27 */
 }
```
并建议 `sleep_filesystem()` 不再无条件拔线：保留 CS 高（先 `rt_spi_release` 再改 GPIO），任何读之前
惰性 remux；否则后台/msh/USB 任何访问都会命中 H1。

## 四、验证计划（COM8 @1000000）

1. 醒态断言：改动后先 `pindump`，四根必须 `func=329/328/326/327` 且 mode≠3；若仍 106-111，
   说明仍在休眠，先禁用 `sleep_filesystem` 再测。
2. `sdtest` 期望：`msd_reinit=0` → `read n=1` → `sig=55AA` → `mount r=0`；`read@100` 与
   `read2(CMD18)` 均 n>0。
3. 3 次 msh `reboot` + 3 次冷启重复，记录好坏率；与 Step2 前后对比。
4. 寄存器佐证（临时加 msh 读或打印）：`0x5000b004`(IDR/rev，A4/B4 则 LDO API no-op)、
   `0x500ca05c`(PERI_LDO)、`0x50095000`(SPI1 TOP_CTRL，Mode3 要求 bit10 SPO 与 bit11 SPH 均为 1)、
   `0x5009503C`(CLK_CTRL 分频)。
5. USB MSC：醒态下 PC 读目录/文件，确认不再 6s 超时（H1 修复后的回归项）。
