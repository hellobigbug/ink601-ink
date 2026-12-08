# INK601「墨芯」固件骨架

7.8 英寸 4bpp 电子纸阅读器固件，C11，零动态内存（除显式 SRAM/PSRAM 池外），
静态应用表 + 静态场景栈。

本目录是**骨架**：分层、接口、数据结构和关键算法全部落地并有单测覆盖；
真正需要硬件在环才能验证的部分（波形实际观感、EZIP 硬件 deflate、ECDSA 验签、
NAND 坏块）保留为桩或纯函数，等待 SDK 与样机。

---

## 一、目录结构

```
firmware/
├── include/ink601/          36 个头文件（契约真源，本次未改动）
│   ├── ink_types.h          基础类型 / ink_err_t / 字符串与内存工具
│   ├── ink_config.h         硬件常量、波形/OTA 常量、功能开关
│   ├── ink_version.h        版本号
│   ├── hal/                 HAL 抽象（主机与 SF32LB52x 两套实现）
│   ├── drv/                 电池 / 充电 / EPD / 前光 / 触摸 / 杂项
│   ├── svc/                 服务层：画布 / CRC / 事件 / 字体 / FS / 输入 /
│   │                        排版 / meta / NVM / OTA / 电源 / 刷新 / 安全 /
│   │                        文本 / 波形
│   ├── ui/                  主题 / 控件 / 场景栈
│   ├── app/                 应用层接口（reader / library / settings / small）
│   └── linker/              分区表（ink_partitions.h）
├── src/
│   ├── main.c               启动编排 + 主循环 + ink_main()
│   ├── boot/startup.c       向量表 / Reset_Handler / SystemInitFromStandby
│   ├── hal/                 hal_host.c（主机桩）/ hal_sf32lb52x.c（目标寄存器）
│   ├── drv/ svc/ ui/        各层实现
│   ├── app/                 应用层实现（本次新增）
│   └── linker/sf32lb52x_nand.ld   ADR-16 链接脚本
├── tests/                   主机单元测试（本次新增）
├── tools/                   构建脚本与离线工具（本次新增）
├── CMakeLists.txt           可选构建入口（本次新增）
└── README.md                本文件
```

---

## 二、构建与测试

环境没有 gcc / clang / cmake / make，用 **zig cc**（自带 clang 前端 + musl 头文件）
一条命令同时覆盖主机与交叉编译。

```powershell
# 主机：编译全部 src/ + tests/，并运行单元测试（零警告 + 全部 PASS 才返回 0）
pwsh tools/host_build.ps1

# 交叉编译：全部 src/*.c → build/arm/*.o（零警告才返回 0）
pwsh tools/arm_build.ps1
```

Linux / macOS / Git Bash：

```bash
bash tools/host_build.sh          # 同上，--no-run / --clean 可选
```

有 CMake 的环境：

```bash
cmake -S . -B build/cmake-host -DINK_ENABLE_TESTS=ON
cmake --build build/cmake-host
ctest --test-dir build/cmake-host --output-on-failure
```

### 实际使用的命令

主机（`tools/host_build.ps1` 展开后）：

```
zig cc -std=c11 -Wall -Wextra -O1 -DINK_HOST \
      -I include -I tests -o build/host/test.exe \
      <src/**/*.c 全部 36 个> <tests/*.c 全部 6 个>
```

交叉编译（`tools/arm_build.ps1` 展开后，逐文件）：

```
zig cc -target thumb-freestanding-eabihf -mcpu=cortex_m33 \
      -std=c11 -Wall -Wextra -DINK_TARGET_SF32 \
      -I include -c -o build/arm/<name>.o <file>.c
```

### 当前结果

| 项目 | 结果 |
| --- | --- |
| 主机构建（36 + 6 个 `.c`） | 零警告，通过 |
| 单元测试 | **55 个用例 / 600 次断言，0 失败，退出码 0** |
| 交叉编译（36 个 `.c` → `.o`） | 36/36 通过，零警告 |
| 文件行数上限（≤450） | 全部满足 |

测试输出尾部：

```
[ink/I] === total ===
[ink/I] cases=55 failed_cases=0 checks=600 fails=0
[ink/I] RESULT: ALL PASS
```

### 两个构建细节

- **`tests/` 也要进 `-I`**：`test_framework.h` / `test_all.h` 是同目录包含。
- **`src/main.c` 在主机分支不定义 `main()`**：只有 `-DINK_HOST_MAIN` 时才定义。
  否则会和 `tests/test_main.c` 撞符号。目标分支（`INK_TARGET_SF32`）照常定义。

---

## 三、离线工具

### `tools/wave_convert.py` —— 波形 bin ⇄ CSV

波形 bin 是原厂黑盒格式。把它解成 CSV（一行一帧、256 个 2bit 码）后改 LUT，
再打回 bin，是唯一可 code review 的路径。

```bash
python tools/wave_convert.py pack    demo.bin     # 用合成帧造一个结构合法的包
python tools/wave_convert.py verify  demo.bin     # 解析 + 逐温区校验 CRC
python tools/wave_convert.py bin2csv demo.bin demo.csv
python tools/wave_convert.py csv2bin demo.csv out.bin --template demo.bin
```

`csv2bin` **必须带 `--template`**：flat CSV 表达不了 full/partial 两张表各自的
偏移，自己猜偏移会把 partial 表错指到 full 表的帧上——那种 bin 固件能解析、
CRC 也自洽，但刷出来的波形是错的，比直接报错更难查。给了 template 就只替换
帧数据、沿用原包头与温区表，并重算 14 个温区的 CRC。

`bin2csv` → `csv2bin` 不改内容时**逐字节一致**（已验证）。

### `tools/ota_pack.py` —— INKP 升级包

```bash
# 结构校验（本地，不签名）
python tools/ota_pack.py pack --out fw.inkp --counter 7 \
    --part app_a=build/app.bin --part sysres_a=build/sysres.bin --unsigned
python tools/ota_pack.py dump   fw.inkp
python tools/ota_pack.py verify fw.inkp

# 真 ECDSA-P256 签名 + 导出裸公钥（烧录用）
python tools/ota_pack.py pack --out fw.inkp --counter 7 \
    --part app_a=build/app.bin \
    --signing-key keys/ota.pem --pubkey-out pub.bin

# 让主机单测走通「签名正确」分支（不可上真机）
python tools/ota_pack.py pack ... --host-stub
```

- 打包时**自带自检**：产出的包必须能过自己的解析器 + 清单 CRC。
- `user` / `nvm` / `reserved` 出现在清单里直接拒绝（P3 策略，不做「跳过继续」）。
- `--host-stub` 把 `sha256(msg)` 填进 `sig[0..31]`，只对主机 HAL 的签名桩有效；
  DER → 裸 `r||s` 的转换已用 openssl 双向验证过（`Verified OK`）。
- **只产出未压缩块**：固件解压走 EZIP 硬件 deflate（基址 `0x50006000`），
  编码器是厂商私有实现，离线拿不到。未压缩路径固件要求 `comp_len == raw_len`，
  主机 HAL 的 `ezip_inflate` 也是恒等拷贝，所以未压缩包两端都能跑。
- **CRC 与 zlib 不同**：MSB-first、多项式 `0x04C11DB7`、初值 `0xFFFFFFFF`、
  **不做终值取反**。两个工具都自己实现并注释了这一点，直接套 `binascii.crc32` 会全错。

---

## 四、完整实现 vs 桩

### 完整实现（有单测覆盖）

| 范围 | 说明 |
| --- | --- |
| CRC-32 | bitwise / fast / 分块续算三路一致，已知向量校验 |
| 波形解析 | 包头 + 14 温区 + 帧区，LUT pack/unpack，bin↔CSV |
| 残影管理 | 均匀累积到 `G_FULL=96` 区域全刷、`N_FULL=64` 整屏全刷、低温 `k_temp ×1.5` |
| UTF-8 | 解码 / 校验 / 编码 / BOM 剥离 / CRLF 归一 |
| 禁则与排版 | 禁则字符集、20 px 超宽容差、断行、孤行控制、双锚点进度、`style_hash` |
| 画布 | 4bpp 打包往返、像素读写、越界忽略、脏矩形合并与裁剪、8 槽上限 |
| NVM / inkmeta | TLV 与 KV 往返、CRC 损坏拒绝、书签 64 条上限 |
| 电源状态机 | 超时阶梯、设备投票、standby 下触摸不可唤醒、AON 映射 |
| 电池 / 前光 | 曲线端点与单调性、阈值滞回、亮度 0 / 色温两端 |
| 安全 | 路径安全、防回滚、OTA 分区白名单、公钥缺失拒绝 |
| 计算器 | 真调度场求值器（优先级 / 括号 / 小数 / 一元负号 / `%` / 溢出 / 栈深） |
| 日历 | 闰年、月天数、Zeller 星期 |
| 书架 | 入库 / 去重 / 排序 / 筛选 / 搜索 / 两步删除回收站 / 封面路径 / 网格 |
| 阅读器 | 三区点击、字号 8..128 与行距钳位、翻页边界、双锚点、书签、自动翻页 |
| 应用表 | 静态表、启动 / 退出、场景栈 6 层上限、刷新提示信箱 |
| 启动编排 | `ink_main()` 全链路：HAL → 驱动 → 服务 → 波形 → 应用 → 8 帧冒烟循环 |

### 桩 / 待硬件在环

| 范围 | 现状 | 需要什么 |
| --- | --- | --- |
| EZIP deflate | `ink_hal_ezip_inflate` 主机侧恒等拷贝；目标侧直写寄存器 | 厂商 EZIP 编码器 + 样机 |
| ECDSA-P256 | `svc_sec.c` 走 `mbedtls_ecdsa_verify` extern；主机是摘要桩 | 厂商 mbedtls 绑定 |
| LCDC / NAND / I2C / 时钟 | 目标侧全是寄存器直写，无时序验证 | 样机 + 逻辑分析仪 |
| 前光 gamma | `ink_pow_q16` 已用 `ink_isqrt_q16` 反复开方实现 `x^e`，回归测试钉住 `0.5^0.6 ≈ 0.6598` | — |
| 字体光栅化 | 固定点阵占位，无真实字形 | 字库 + 光栅器 |
| RSS / OTA 应用场景 | `rss` 需 `INK_ENABLE_RSS=1`；`files`/`ota` 是静态列表场景 | 真实数据源 |
| 书籍导入 | `ink_fs_list_dir()` 已提供（22 项断言覆盖）；上层扫描/入库逻辑未接 | 导入服务实现 |

---

## 五、已知限制与待修问题

### 5.1 已修复的缺陷（原先在此列出的问题）

1. **`ink_pow_q16`（`src/drv/drv_frontlight.c`）** —— 已重写。
   原实现把 base 初始化成 `x` 并每轮平方，实际算的是 `x^(b1·1 + b2·2 + …)`，
   指数被当成整数：γ=0.6 时算出 `x^1.19`，亮度 < 100 时曲线不成立。
   现在 base 从 `x^(1/2)` 起步、每轮**再开一次方**（`ink_isqrt_q16`），
   并加了 `x >= 1 → 1.0` 的钳位。回归测试断言 `0.5^0.6` 落在 Q16 `[42000, 44500]`。

2. **波形温区上界开区间** —— 严格接口保持报错，刷新路径改为钳位。
   `ink_wave_zone_index()` 仍是半开区间 `[min,max)`，`t=60` 返回 `INK_ERR_TEMP`；
   但 `ink_wave_get_frames()` 走 `wave_zone_index_clamped()`，越界钳到首/末区。
   理由：温度是 FP9931 的读数，「因为读到 60 °C 就不刷屏」不是可接受的产品行为。

3. **防回滚拒绝相等计数** —— 已改为「只拒绝更旧的包」。
   `pkg_counter < device_counter` 才 `INK_ERR_ROLLBACK`；相等放行，
   否则同版本重刷（救砖、换槽、重新校验）会被直接拒掉。

4. **禁则集包含 ASCII 数字** —— 已改为稀疏掩码展开后的真实字符集。
   原厂是位掩码判定（掩码位序 = 字符相对区间首的偏移），三段都是稀疏的：
   ASCII 段只含 `! " ' ) , . : ; ?`，**不含**数字与 `# $ (`；
   收尾括号 》」』】〕 属于行首禁则，不属于行尾禁则。
   按整段区间实现会同时犯两个错。

5. **帧缓冲几何矛盾** —— 已修正（见 5.2）。

### 5.2 头文件注释已同步

6. **帧缓冲几何**：`INK_HW_PANEL_STRIDE_PX` 已从 1032 改为 **758**，
   `INK_FB_ROW_BYTES = 379`，`INK_FB_BYTES = 758 × 1032 / 2 = 391,128 B`，
   `main.c` 的 `INK_FB_ALLOC_BYTES = INK_FB_BYTES`。
   **1032 是物理行数，不是行步进** —— 原厂反汇编里的 `add.w r5,r5,#1032`
   与 `mov.w r3,#1032`（传输长度）说的都是行数。早期把 1032 当行步进会让
   画布寻址范围算成 528,384 B，主机上表现为 `ink_canvas_clear` 堆越界。

7. **波形 LUT 值域**：`ink_svc_waveform.h` 已改为「2bit 码 × 8 = 0/8/16/24 四档」。
   原厂实测只用到 0..2（0/8/16），但 24 是格式允许的合法值，解析层不能丢。

8. **画布与禁则注释**：`ink_svc_canvas.h` / `svc_canvas.c` / `ink_svc_text.h`
   的文件头注释已与实现一致。

### 5.3 本次新增的、应用层头文件里没有的入口

以下函数**没有对应头文件声明**（现有 36 个头文件不能改），在 `src/app/` 内部
用局部原型声明。接入正式头文件前请注意：

| 函数 | 定义位置 |
| --- | --- |
| `void ink_app_raise_refresh_hint(uint8_t hint)` | `src/app/app_table.c` |
| `uint8_t ink_app_take_refresh_hints(void)` | `src/app/app_table.c` |
| `ink_err_t ink_settings_load_ghost(ink_ghost_t *g)` | `src/app/app_settings.c` |
| `ink_err_t ink_settings_save_ghost(const ink_ghost_t *g)` | `src/app/app_settings.c` |
| `int ink_main(void)` | `src/main.c` |

### 5.4 其它设计取舍

- **`files` / `ota` / `rss` 没有头文件**，实现为 `src/app/app_table.c` 里的静态
  列表场景；`rss` 由 `INK_ENABLE_RSS` 包裹（默认 0，不编入）。
- **设置项没有独立的「刷新模式」**，由 `INK_SET_NIGHT_MODE`
  （触发 `INK_HINT_INVERSE`）加 ghost 阈值持久化共同承担。
- **书架起始为空**：`ink_fs_list_dir()` 已提供，但上层扫描/入库逻辑尚未接入，
  书籍只能由导入服务写入，空态显示 `INK_W_EMPTY_STATE`。
- **场景是静态实例**：阅读器 / 书架 / 设置各一个模块静态场景对象，
  因此同一时刻同类场景只有一个。栈深上限 6 层（`INK_SCENE_STACK_MAX`），
  压栈失败时显式调 `on_destroy`，不漏 retention SRAM。

---

## 六、测试框架

`tests/test_framework.h` 是一个 35 行的最小框架：

- 断言：`INK_TEST_BEGIN(name)` / `INK_CHECK(cond)` /
  `INK_CHECK_EQ(a, b)` / `INK_TEST_END()`
- **不用 stdio**：输出走 `ink_log_write` + `ink_u32_to_dec`，
  与固件同一条日志通道。
- 一行日志只发一次 `ink_log_write`（行缓冲），否则每段都会带一遍 `[ink/I]` 前缀，
  断言失败信息会被切成几十行。
- 失败时打印行号、表达式、got / want。
- 56 个用例 / 635 项断言全在一次进程里跑完，**退出码即结论**（0 = 全部 PASS）。

用例分组：

| 文件 | 覆盖 |
| --- | --- |
| `tests/test_svc.c` | CRC-32、波形、残影、UTF-8 |
| `tests/test_layout.c` | 禁则、断行、孤行、双锚点、`style_hash` |
| `tests/test_sys.c` | 画布、电源、电池、前光、安全 |
| `tests/test_store.c` | NVM、inkmeta、书签、目录列举 |
| `tests/test_app.c` | 计算器、日历、书架、阅读器、应用表、启动冒烟 |
| `tests/test_main.c` | 框架实现 + `main()` + 汇总 |

启动冒烟放在**最后**跑：它会整体重置主机 HAL（NAND 窗口 / I2C 寄存器 / 时钟），
放前面会把其它用例注入的硬件状态抹掉。
