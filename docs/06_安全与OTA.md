# 06 安全与 OTA

> 契约锚点：ADR-10（安全基线）、ADR-15（OTA 与 CRC）、ADR-02（分区表）、ADR-13（锁与 DMA）、**ADR-23（救砖通道 + 配置备份）**。
> 代码真源：`svc_sec.c` / `svc_ota.c` / `svc_crc.c` / `svc_ble.c` / `app_table.c` / `tools/ota_pack.py` / `linker/ink_partitions.h`。
> 文档版本：**v1.1 · 2026-12-08**（v1.1 = 落地 ADR-23 的安全边界）

---

## 一、威胁模型与安全目标

### 1.1 资产

| 资产 | 位置 | 泄露 / 篡改后果 |
|---|---|---|
| 用户书籍 | `user` 分区（64 MB） | 隐私泄露；被清空 = 数据丢失 |
| 阅读进度 / 书签 / 笔记 | `user/books/*.inkmeta` | 丢失阅读位置（不可恢复） |
| 系统设置 | `nvm` 分区（2 MB） | 被改写 = 设备行为被劫持 |
| 蓝牙绑定密钥 | `INK_KV_BLE_BOND`（nvm 内） | 冒充设备 / 中间人 |
| **配置备份文件** | `user/backups/ink601-settings.backup`（ADR-23） | **会被用户拷到电脑 / SD 卡**；内含绑定密钥，**明文即等于交出设备身份** |
| 固件镜像 | `app_a/b`、`sysres_a/b`、`sys` | 被替换 = 完全控制设备 |
| 防回滚计数 | `INK_KV_SECURITY_COUNTER` + FTABLE | 被回退 = 重新引入已知漏洞 |

### 1.2 攻击面

| 攻击面 | 入口 | 缓解 |
|---|---|---|
| 恶意升级包 | SD 卡 / USB / BLE | 签名 + 防回滚 + 分区白名单 |
| 恶意书籍文件 | 导入 EPUB / FB2 / MD | 严格 UTF-8 解码；解析器需防 zip-bomb / XXE（**解析器未实现**） |
| 路径穿越 | 书名 / 封面路径 / 导入文件名 | `ink_path_is_safe()` + `ink_path_join_safe()` + 封面路径用 CRC32 哈希 |
| 掉电 / 断电 | 任意时刻 | `ink_fs_write_atomic()`：tmp + fsync + rename |
| BLE 中间人 | 蓝牙传书 | 绑定密钥**加密落盘**；分块 CRC |
| 动态代码加载 | `.so` / `dlopen` | **完全取消**：编译期静态应用表 |
| 调试后门 | finsh / 寄存器读写命令 | 量产裁剪（`INK_BUILD_RELEASE`） |

### 1.3 安全目标

1. **固件不可被替换**：任何升级包必须过 ECDSA-P256 验签；未烧录公钥 → 一律拒绝。
2. **不可降级到有漏洞版本**：`security_counter` 单调递增。
3. **用户数据永不被升级流程触碰**：`user` / `nvm` / `reserved` 出现在清单 → 整包拒绝。
4. **任何写入要么完整要么不存在**：原子写。
5. **不存在「找不到就放行」**：应用 id 找不到就是 `INK_ERR_NOT_FOUND`。

---

## 二、原厂安全发现与 INK601 对策

| # | 原厂发现 | 证据 | 严重度 | INK601 对策 |
|---|---|---|---|---|
| H1 | `rand()` 无 `srand()`，随机数可预测 | 原厂反汇编 | 高 | 全固件**禁用 `rand()` / `srand()`**，熵源只有硬件 TRNG（`ink_sec_random()` → `ink_hal_trng_read()`） |
| H2 | finsh `regop unlock` 可任意内存读写 | 原厂反汇编 | 高 | 量产 `INK_BUILD_RELEASE` → `INK_LOG_MAX = 0`，**不编入 finsh** |
| H3 | 3 处「缺失放行」动态加载（找不到 `.so` 时不报错继续） | 原厂反汇编 | 高 | **取消动态加载**：`g_ink_app_table[]` 编译期静态表，`ink_app_find()` 找不到返回 `NULL` → `INK_ERR_NOT_FOUND` |
| H4 | OTA 无签名、无加密、无防回滚；SD 卡插入即自动刷机 | 原厂反汇编 | 严重 | INKP 包头 64 B ECDSA-P256 签名 + `security_counter` 防回滚 + 必须手动从「系统升级」进入 |
| H5 | `libzip` 按声明大小 `malloc`（zip-bomb） | 原厂源码/反汇编 | 中 | 解析器**尚未实现**；实现时必须按实际解压流式读取并设上限 |
| H6 | `libxml2 2.6.24`（Billion-Laughs / XXE） | 原厂版本号 | 中 | 解析器尚未实现；实现时禁用实体扩展与外部实体 |
| H7 | OTA 会重写 FTABLE / APP / sys / root / dyn / epdui / **nvm** | 原厂 OTA 清单 | 严重 | `g_ink_part_table[]` 的 `ota_writable`：只有 ftable / ftable_b / sys / app_a / app_b / sysres_a / sysres_b 为 `true`；**bootloader 为 `false`**（见 §148） |
| H8 | BLE 绑定密钥**明文**存储 | 原厂反汇编 | 高 | `ink_ble_store_bond_key()`：AES 加密 + nonce 后存 `INK_KV_BLE_BOND` |
| H9 | OTA 包 `version` 字段只打印不校验 | 原厂 `ota_ext_analyze_header @0x10109bd4` | 中 | `ink_ota_parse()` 校验 `format_version == INK_FMT_VERSION`，不符 → `INK_ERR_VERSION` |

**原厂 OTA 包格式（不兼容，仅作对比）**：magic `'UFD_'`，16 B 头 + 9 × 72 B 描述表；`version` 字段仅打印。

---

## 三、密码学基线（ADR-10）

### 3.1 CRC32（ADR-15）

| 参数 | 值 |
|---|---|
| 位序 | **MSB-first** |
| 多项式 | `INK_CRC32_POLY = 0x04C11DB7` |
| 初值 | `INK_CRC32_INIT = 0xFFFFFFFF` |
| 终值异或 | **无** |
| 等价标准 | **CRC-32/MPEG-2** |
| 明确不是 | zlib CRC-32（LSB-first + 终值异或 `0xFFFFFFFF`） |

**API**：`ink_crc32(data, len)` 一次性；`ink_crc32_update(crc, data, len)` 续算（分块流式，用于 OTA 包）；`ink_crc32_bitwise()` 逐位参考实现（**测试里交叉验证查表实现**）；`ink_crc32_fast()` 优先走硬件 CRC 外设（`INK_HW_CRC_BASE = 0x50048000`），失败回退软件。

**为什么只保留一套**：原厂两套 CRC 混用是历史坑（ADR-15）。测试同时断言「等于 MPEG-2 校验值」**和**「不等于 zlib 值」，防止有人「顺手改成 zlib」。

**全固件 CRC 用途**：波形 bin（逐温区）、`.inkmeta`（文件头 + 逐段）、NVM TLV、BLE 分块、OTA（清单 / 块 / 分区）、封面路径命名（书路径 CRC32 → `<8hex>.inkc`）、`style_hash`、`ink_font_t.font_id`。

### 3.2 SHA-256 / ECDSA-P256

| 项 | 值 |
|---|---|
| 摘要 | SHA-256（32 B），`ink_sec_sha256()` |
| 签名 | **ECDSA-P256**，签名长度 `INK_OTA_SIG_BYTES = 64`（`r\|\|s`，各 32 B 大端） |
| 公钥 | `INK_OTA_PUBKEY_BYTES = 64`（未压缩点 `X\|\|Y`），存 **OTP / efuse** |
| 签名覆盖范围 | `pkg[0..23]`（**不含 signature 字段本身**）+ 清单区 |
| 验签入口 | `ink_sec_ecdsa_verify(msg, len, sig, pub)` |
| 目标实现 | mbedtls（`mbedtls_sha256` / `mbedtls_ecdsa_verify`，外部符号，不引入源码） |

**★ 未烧录公钥 → 一律拒绝**（`ink_sec_pubkey_present() == false` → `INK_ERR_SIGNATURE`）。**不做原厂那种「假密钥回落」**（ADR-10）。

> **★ 骨架阶段限制**：主机分支的 SHA-256 与 ECDSA 是**桩**——SHA-256 用 4 个不同种子/异或的 CRC 拼出 32 B 摘要，ECDSA 判据是「签名 r 段 == 摘要前 32 B」。它们只保证「调用链正确、策略分支可测」（未烧录公钥必须拒绝、清单被篡改必须拒绝），**不提供密码学强度**。目标构建链接 mbedtls 真实实现。
> **待接线**：`mbedtls_ecdsa_verify` 需要把 `r||s` 拆成两个 MPI，由 BSP 绑定层完成。

### 3.3 熵源

| 项 | 值 |
|---|---|
| 入口 | `ink_sec_random(buf, len)` → `ink_hal_trng_read()` |
| 硬件 | TRNG；基址目前用 **`UART_BASE + 0x100` 占位** |
| 禁用 | 全固件禁用 `rand()` / `srand()`（ADR-10） |

> **待实测（阻塞项）**：TRNG 外设基址需从 datasheet 确认并替换占位；需验证上电后首次读取的熵质量（是否需要预热 / 丢弃前若干字节）。

---

## 四、防回滚

```c
ink_err_t ink_sec_rollback_check(uint32_t pkg_counter, uint32_t device_counter)
{
    if (pkg_counter < device_counter) return INK_ERR_ROLLBACK;
    return INK_OK;   /* 相等放行 */
}
```

**只拒绝更旧，相等必须放行**。理由（`svc_sec.c` 注释）：防回滚的作用是阻止降级到**有已知漏洞的旧版本**，而重刷同一个安全版本是合法的运维操作（救砖、换槽、重新校验）。早期实现写成 `<=` 会让「同版本重刷」被拒，救砖路径直接断掉。

> **注释已与实现统一为相等放行**：`svc_sec.c` 与 `ink_svc_ota.h` 的注释已统一为「只拒绝更旧的包，相等放行」——同版本重刷是合法运维操作（救砖、换槽、重新校验）。
> **★ 打包工具文档已同步**：`tools/ota_pack.py` 文件头与 `--counter` 的 help 已改为「`security_counter` 防回滚，**不得小于**设备当前值；**相等放行**」，与固件语义「只拒绝更旧的包，相等放行」一致。工具不会因此出错（它不检查设备当前值），同版本重刷不再被文档判为非法。

**双份持久化**：`INK_KV_SECURITY_COUNTER = 0x0501`（NVM）与 FTABLE 的 `security_counter` 字段。两者不一致时以哪一个为准，**待确认**（建议取两者较大值，并要求升级前先对齐）。

---

## 五、OTA（ADR-15）

### 5.1 分区表（真源 `linker/ink_partitions.h` + `svc_ota.c: g_ink_part_table[]`）

| id | 名称 | 地址 | 大小 | `ota_writable` |
|---:|---|---|---:|---|
| 1 | `ftable` | `0x62000000` | 16 KB | ✅ |
| 2 | `ftable_b` | `0x62020000` | 128 KB | ✅ |
| 3 | `bootloader` | `0x62060000` | 64 KB | ❌ **不参与常规 OTA** |
| 4 | `sys` | `0x62080000` | 512 KB | ✅ |
| 5 | `app_a` | `0x62100000` | 6 MB | ✅ |
| 6 | `app_b` | `0x62700000` | 6 MB | ✅ |
| 7 | `sysres_a` | `0x62D00000` | 12 MB | ✅ |
| 8 | `sysres_b` | `0x63900000` | 12 MB | ✅ |
| 9 | `user` | `0x64500000` | 64 MB | ❌ **永不** |
| 10 | `nvm` | `0x68500000` | 2 MB | ❌ **永不** |
| 11 | `reserved` | `0x68700000` | 25 MB | ❌ **永不** |

所有分区起始按 `INK_PART_ALIGN = 128 KB` 对齐。**C 侧与链接脚本共用同一份真源**（头文件而非 `.ld` 里的魔法数字）。

**★ bootloader 分区不参与常规 OTA**（`svc_ota.c` 里 `ota_writable = false`）：单槽不可回滚，写坏即变砖，只允许走 `sys` 恢复镜像的专用通道。

**★ P3 硬约束**：`user` / `nvm` / `reserved` 出现在清单里 → **整个包作废**（`ink_ota_parse()` 返回 `INK_ERR_DENIED`）。**不做「跳过它继续升级」**——那等于给攻击者一个「把用户书籍清空」的开关。

### 5.2 INKP 包布局（全部小端）

**包头 88 B**（`INK_OTA_HEADER_BYTES`）：

| 偏移 | 类型 | 字段 | 约束 / 校验失败 |
|---:|---|---|---|
| 0 | u32 | `magic` | `0x504B4E49`（`'INKP'`）→ `INK_ERR_FORMAT` |
| 4 | u16 | `format_version` | `== INK_FMT_VERSION (1)` → `INK_ERR_VERSION` |
| 6 | u16 | `part_count` | `1..INK_OTA_MAX_PARTS (8)` → `INK_ERR_RANGE` |
| 8 | u32 | `security_counter` | 防回滚计数，单调不减 |
| 12 | u32 | `manifest_len` | **必须 == `part_count × 28`** → `INK_ERR_RANGE` |
| 16 | u32 | `manifest_crc32` | 覆盖清单区 → `INK_ERR_CRC` |
| 20 | u32 | `total_len` | `<= len` → `INK_ERR_RANGE` |
| 24 | u8[64] | `signature` | ECDSA-P256 `r\|\|s`，覆盖 `pkg[0..23]` + 清单区 |

**清单项 28 B**（`INK_OTA_PART_ENTRY_BYTES`）：`part_id` u32 / `addr` u32 / `raw_len` u32 / `comp_len` u32 / `crc_raw` u32 / `block_count` u32 / `flags` u16 / `reserved` u16。

| flag | 值 | 含义 |
|---|---:|---|
| `INK_OTA_FLAG_COMPRESSED` | `1 << 0` | 走 EZIP 硬件 deflate（基址 `INK_HW_EZIP_BASE = 0x50006000`） |
| `INK_OTA_FLAG_SIGNED` | `1 << 1` | 已签名 |

**块头 16 B**（`INK_OTA_BLOCK_HEADER_BYTES`）：`magic` u32 = `0x424B4E49`（`'INKB'`）→ `INK_ERR_FORMAT` / `comp_len` u32 / `raw_len` u32 / `crc_comp` u32（覆盖压缩后数据）。单块解压后上限 `INK_OTA_BLOCK_BYTES = 0x10000`（64 KB，`apply_part()` 按此开 PSRAM 缓冲）。

### 5.3 解析校验链（`ink_ota_parse` → `ink_ota_verify` → `ink_ota_apply`）

```
ink_ota_parse(pkg, len)
 ├─ len < 88                                  → INK_ERR_FORMAT
 ├─ magic != 'INKP'                           → INK_ERR_FORMAT
 ├─ format_version != INK_FMT_VERSION         → INK_ERR_VERSION
 ├─ part_count == 0 或 > 8                    → INK_ERR_RANGE
 ├─ manifest_len != part_count × 28           → INK_ERR_RANGE
 ├─ total_len > len                           → INK_ERR_RANGE
 ├─ manifest_off + manifest_len > len         → INK_ERR_RANGE
 ├─ crc32(清单区) != manifest_crc32           → INK_ERR_CRC
 └─ 逐项 ink_ota_part_allowed(part_id)        → INK_ERR_DENIED   ★ P3 策略关卡

ink_ota_verify(pkg)
 ├─ manifest_len > 8 × 28                     → INK_ERR_RANGE
 ├─ !ink_sec_pubkey_present()                 → INK_ERR_SIGNATURE  ★ 不做假密钥回落
 ├─ ink_sec_get_pubkey() 失败                 → INK_ERR_SIGNATURE
 └─ ecdsa_verify(pkg[0..23] + 清单区)         → INK_ERR_SIGNATURE

ink_ota_apply(pkg, active_slot, active_sysres, device_counter, &new_counter)
 ├─ ink_ota_verify()                          （验签）
 ├─ ink_ota_check_rollback()                  → INK_ERR_ROLLBACK
 ├─ 逐分区 apply_part()
 │    ├─ ink_ota_block_get()   顺序扫块；magic ≠ 'INKB' → FORMAT；crc_comp 不符 → CRC
 │    ├─ rawlen > 64 KB                        → INK_ERR_NOMEM
 │    ├─ COMPRESSED → ezip_inflate()；否则 comp_len != raw_len → INK_ERR_FORMAT
 │    ├─ crc = crc32_update(crc, raw, rawlen)  累加原始数据 CRC
 │    ├─ ink_hal_nand_write(target + written)  （主机构建跳过）
 │    └─ written != raw_len → FORMAT；crc != crc_raw → CRC
 ├─ 失败即中止：★ 旧槽完全没被动过，bootloader 继续用旧槽
 └─ 全部通过 → 写 FTABLE（见 §5.5）并递增 security_counter
```

**块没有索引表**：`ink_ota_block_get()` 只能从 `blocks_off` 起**顺序扫描**。调用方应按分区顺序取块，避免重复扫描（`apply_part` 已按 `blk = 0..block_count-1` 顺序取，但每次调用都会重扫到目标块，复杂度 O(n²)）。**待优化**：加一张块偏移表。

### 5.4 A/B 槽选择

| 函数 | 行为 |
|---|---|
| `ink_ota_target_slot(active)` | `active == APP_A → APP_B`，否则 `APP_A` |
| `ink_ota_target_sysres(active)` | `active == SYSRES_A → SYSRES_B`，否则 `SYSRES_A` |

**永远写非活动槽**：写坏了旧槽还在，bootloader 校验失败可以直接回退。`apply_part` 里 `part_id` 为 `APP_A`/`APP_B` 时**忽略清单里的 `addr`**，改用目标槽地址（`sysres` 同理）——清单里的 `addr` 只是打包时的名义地址。

### 5.5 FTABLE（16 B）

| 偏移 | 类型 | 字段 |
|---:|---|---|
| 0 | u8 | `app_slot`（新活动 APP 槽） |
| 1 | u8 | `sysres_slot`（新活动 SYSRES 槽） |
| 2 | u8[2] | 保留（写 0） |
| 4 | u32 LE | `security_counter` |
| 8 | u32 LE | 保留（写 0） |
| 12 | u32 LE | `crc32`，覆盖 `ftable[0..11]` |

写入流程：`ink_mem_set(ftable, 0, 16)` → 填 `app_slot` / `sysres_slot` / `security_counter` → 算 `crc32(ftable, 12)` 写 `12..15` → `ink_hal_nand_erase(INK_PART_ADDR_FTABLE, INK_HW_NAND_BLOCK_SIZE)`（擦 128 KB）→ `ink_hal_nand_write()`。

> **待实测（安全关键）**：FTABLE 的原子性。擦除后写入前掉电会让设备找不到活动槽。**建议**：写 `ftable_b` 再切指针，或保留双份 + 代数标记。当前实现是**单份**。
> **待接线**：`ftable_b` 分区（128 KB）已划但未使用。
> **待确认**：bootloader 是否校验 FTABLE 的 CRC32 与 `security_counter`；bootloader 本身是否也在升级包内（**已定：不参与常规 OTA**，`ota_writable = false`，只允许走 `sys` 恢复镜像的专用通道）。

### 5.6 打包工具 `tools/ota_pack.py`

| 子命令 | 作用 |
|---|---|
| `pack` | 打 INKP 包；自检（打出的包必须能过自己的解析器 + 清单 CRC） |
| `dump` | 打印包结构 |
| `verify` | 逐块重算 CRC；校验结构与全部 CRC（**不验签**） |

**签名模式（必须且只能选一个）**：

| 模式 | 行为 | 用途 |
|---|---|---|
| `--signing-key PEM` | 调 `openssl dgst -sha256 -sign` 做真 ECDSA-P256；DER 签名转裸 `r\|\|s`（**高位补 0 到 32 B**） | 量产 |
| `--host-stub` | `sig[0..31] = sha256(msg)` | 只对主机签名桩有效，**不能上真机** |
| `--unsigned` | 签名全 0 | 真机必然验签失败；仅本地结构校验 |

**压缩**：`ota_pack.py` **只产出未压缩块**（flags 不带 `COMPRESSED`）——固件解压走 EZIP 硬件 deflate，编码器是厂商私有实现，离线环境拿不到。压缩包需用厂商工具打。

**打包期提前失败**：`user` / `nvm` / `reserved` 出现在 `--part` 里时工具直接 `DENIED`，比让设备在升级中途拒绝要好。

### 5.7 与原厂 OTA 的对比

| 项 | 原厂 | INK601 |
|---|---|---|
| 签名 | **无** | ECDSA-P256 + SHA-256，64 B 签名 |
| 加密 | **无** | 无（不需要：包内容是公开的固件） |
| 防回滚 | **无** | `security_counter` 单调不减 |
| 触发方式 | **SD 卡插入即自动刷机** | 必须手动进「系统升级」应用 |
| 可写分区 | FTABLE / APP / sys / root / dyn / epdui / **nvm** | 仅 ftable / ftable_b / bootloader / sys / app_a / app_b / sysres_a / sysres_b |
| 版本校验 | `version` 字段只打印不校验 | `format_version == INK_FMT_VERSION`，否则 `INK_ERR_VERSION` |
| A/B | 有 APP/sysres 双槽 | 同（沿用分区布局） |
| 失败恢复 | 不明 | 写非活动槽 + 失败即中止，旧槽未被触碰 |
| 包格式 | `'UFD_'` + 16 B 头 + 9×72 B 描述表 | `'INKP'` + 88 B 头 + 28 B 清单项 + 16 B 块头 |

---

## 五·二、救砖通道的安全边界（ADR-23，**待接线**）

救砖通道是**唯一允许绕过常规 OTA 流程**的路径，因此它的安全边界必须比常规 OTA 更明确。三条通道（详见 docs/05 §八·四）：

| # | 通道 | 安全边界 |
|---:|---|---|
| 1 | **网页刷机**（WebSerial，Chrome / Edge） | ① **必须进 BOOT 下载模式**才能刷；② 可识别当前版本与分区布局；③ **分区布局一致时只更新主程序、保留设置与字体** |
| 2 | **SD 卡整片镜像**（写 `0x0`） | ① **整片擦除前必须提示备份**；② 会**清除机身设置与机内字体** |
| 3 | **sys 恢复镜像** | 两槽均验签失败时**自动进入**；无用户选择，因此无额外交互边界 |

### 五·二.1 网页刷机的三条硬边界

| 边界 | 要求 | 理由 |
|---|---|---|
| **BOOT 下载模式** | 刷机前设备**必须**处于 BOOT 下载模式；普通运行态不接受 WebSerial 写指令 | 运行态固件被攻破时，攻击者不应能通过 USB 直接改写 flash；BOOT 模式是物理上独立的入口 |
| **分区布局识别** | 网页工具先读取当前版本与分区布局，**布局一致才允许「只更新主程序」** | 分区布局不一致时「只更新主程序」会把新固件写到旧布局的错误地址上 |
| **保留设置与字体** | 布局一致时**只更新主程序**，**保留设置（`nvm`）与机内字体（`user/fonts/`、`sysres` 字体）** | 救砖的目标是「让设备重新能用」，不是「把设备变回出厂」 |

### 五·二.2 整片擦除前的备份提示（**强制**）

SD 卡整片镜像会写 `0x0`，**覆盖整片 flash**。因此：

| 项 | 要求 |
|---|---|
| **擦除前必须提示备份** | 明确告知「会清除机身设置与机内字体」，并引导到 **设置 → 维护 → 配置备份导出**（`user/backups/ink601-settings.backup`） |
| 提示必须是**阻塞式** | 用户确认前**不得**开始擦除 |
| 备份是用户责任 | 固件**不能**替用户自动备份（备份文件在 `user/backups/`，而整片镜像会连 `user` 一起擦） |

> **★ 备份文件本身会被整片镜像擦掉**：备份存在 `user/backups/`，而整片镜像写 `0x0` 覆盖整片 flash。因此提示必须说清楚「**请先把备份文件拷到电脑或 SD 卡**」，只导出到机身是不够的。

### 五·二.3 ★ 不要把应用包当完整镜像写到地址 0

| 项 | 应用包（`INKP`，ADR-15） | 整片镜像 |
|---|---|---|
| 清单 | `part_count` 个 28 B 清单项，含 `addr`（名义地址） | 整片线性镜像 |
| 地址语义 | `apply_part()` 对 `APP_A`/`APP_B`/`SYSRES_A`/`SYSRES_B` **忽略清单里的 `addr`、改用目标槽地址**（§5.4） | 从 `0x0` 起顺序写入 |
| `user` / `nvm` / `reserved` | **出现在清单里 → 整包拒绝**（`INK_ERR_DENIED`，P3 硬约束） | 整片覆盖，**不保护**用户数据 |
| bootloader | `ota_writable = false`，**不参与常规 OTA** | 会被覆盖 |

> **为什么这条是安全边界而不只是使用提示**：把应用包写到 `0x0` 会覆盖 `0x62000000` 起的 FTABLE / BOOTLOADER 区域，而 bootloader 是**验签与选槽的唯一执行者**。它被覆盖后，设备失去「校验失败回退旧槽」的能力 —— 这是**不可恢复的变砖**，且攻击者若能写 `0x0`，就能用未签名镜像替换 bootloader，从而绕过 ADR-10 的「固件不可被替换」。
> **网页刷机的地址由网页清单安排**：网页工具**不是**「把包写到 0」，它会按清单安排地址。UI 上必须区分「网页刷机（按清单）」与「SD 整片镜像（写 0x0）」两个入口，不能合并成一个「刷机」按钮。

### 五·二.4 待确认（契约未明确）

| # | 项 | 说明 |
|---:|---|---|
| 1 | 网页刷机 / SD 整片镜像**是否强制 ECDSA-P256 验签** | ADR-23 未明确；但 ADR-10 安全目标 1 是「固件不可被替换：任何升级包必须过 ECDSA-P256 验签；未烧录公钥 → 一律拒绝」。**建议**：救砖通道同样验签，否则它会成为绕过签名的后门 |
| 2 | `bootloader` 分区在救砖通道中的可写性 | 常规 OTA 为 `ota_writable = false`（单槽不可回滚，写坏即变砖，只允许走 `sys` 恢复镜像的专用通道）。救砖通道是否例外需明确 |
| 3 | 整片镜像的容器格式 | 是否复用 `INKP`；`INKP` 的 `part_count ≤ 8` 与 P3 白名单（`user`/`nvm`/`reserved` 拒绝）**与整片镜像语义冲突** |
| 4 | `sys` 恢复镜像自身的签名 | `sys` 分区（`0x62080000` / 512 KB）存放恢复镜像与工厂校准数据；其内容是否验签需明确 |
| 5 | BOOT 下载模式的进入方式 | 硬件只有 1 个电源键（PA34）；进入 BOOT 下载模式的按键组合 / 时序需定义 |

---

## 六、路径安全与原子写（ADR-10）


### 6.1 `ink_path_is_safe(path)`

| 拒绝项 | 理由 |
|---|---|
| `NULL` / 空串 | 无意义 |
| `..` 段 | 目录穿越 |
| 控制字符 `0x01..0x1F` / `0x7F` | NUL 截断攻击变体；某些 FatFs 配置会把它们当分隔符 |
| 反斜杠 `\` | Windows 语义分隔符，FatFs 上是「看起来像普通文件名其实逃出沙箱」的载体 |
| 冒号 `:` | Windows 盘符 |
| 路径长度 ≠ `strlen` | NUL 截断 |

### 6.2 `ink_path_join_safe(base, rel, out, cap)`

校验 `base` 与 `rel` 都安全 → **拒绝绝对路径 `rel`**（`rel[0] == '/'` 时拼接等于「忽略 base 直接写根」）→ 去掉 `base` 尾部 `/` → 容量不足返回 `INK_ERR_OVERFLOW` → 拼 `base + '/' + rel`。任何不安全返回 `INK_ERR_PATH`。

**使用点**：封面路径（`user/covers/<crc32 8hex>.inkc`）、`.inkmeta` 路径、`ink_fs_write_atomic()`。

### 6.3 `ink_fs_write_atomic(path, data, len)`

```
1. ink_path_is_safe(path)                     → INK_ERR_PATH
2. tmp = path + ".tmp"（长度不足 → INK_ERR_OVERFLOW）
3. ink_fs_open(tmp, INK_FS_WRITE) → write → ★ ink_fs_sync()
4. 写入字节数 != len                           → INK_ERR_IO
5. 失败 → ink_fs_unlink(tmp)，原文件保持不变
6. ink_fs_unlink(path) → ink_fs_rename(tmp, path)
```

**为什么 fsync 必须在 rename 之前**：掉电后 tmp 要么完整、要么不存在，**绝不能出现「半个新文件 + 半个旧文件」**。

**为什么先 unlink 再 rename**（`svc_sec.c` 注释）：FatFs 的 `f_rename` 不会覆盖已存在的目标。这引入一个「目标短暂不存在」的窗口，但**绝不会产生损坏文件**——相比「原子但可能留下坏数据」，这个取舍对阅读器更安全。

**与原厂的对比**：原厂 `.rdpos` 用 `O_TRUNC + fsync`，断电在 truncate 后 / write 前会同时丢书签和排版缓存（报告 17）。

---

## 七、量产裁剪

| 项 | 量产（`INK_BUILD_RELEASE`） | 开发 |
|---|---|---|
| 日志 | `INK_LOG_MAX = 0` | 全量 |
| finsh 调试 shell | **不编入** | 可用 |
| `dlopen` / `dlsym` / `.so` | **不存在** | 不存在（开发也不允许） |
| 应用注册 | 编译期静态表 `g_ink_app_table[]` | 同 |
| OTA 签名 | 强制 | `--host-stub` 可用于主机单测 |

**静态应用表的三个收益**（`app_table.c` 注释）：启动时不需要遍历文件系统、不需要签名校验、不存在「找不到就放行」这类攻击面（原厂 3 处）。

---

## 八、BLE 绑定密钥

| 项 | 值 |
|---|---|
| KV 键 | `INK_KV_BLE_BOND = 0x0601` |
| 存储格式 | `nonce[4] + 密文[32]`，共 `INK_BLE_BOND_KV_BYTES = 36` B |
| 上限 | `INK_BLE_BOND_MAX = 32` 条 |
| 写入 | `ink_ble_store_bond_key(plain, len)` |
| 读取 | `ink_ble_load_bond_key(out, cap, &out_len)` |
| 设备密钥 | 目标上应来自 OTP / efuse；骨架阶段用 TRNG 兜底 |

> **★ 骨架阶段限制（安全阻塞项）**：`ks_derive()` 用 **CRC 派生密钥流**，**不提供密码学强度**；目标上必须替换为 mbedtls AES-CTR。存储格式（nonce + 密文）在骨架阶段就已成立，替换算法不影响布局。

### 八·二、配置备份中的绑定密钥（ADR-23，**必须加密**）

| 项 | 要求 |
|---|---|
| **加密存储** | 配置备份里的蓝牙绑定密钥**必须加密存储，不得明文** |
| 格式 | 与 `INK_KV_BLE_BOND` 一致：`nonce[4] + 密文[32]`（`INK_BLE_BOND_KV_BYTES = 36`），上限 `INK_BLE_BOND_MAX = 32` 条 |
| 设备密钥 | 目标上应来自 **OTP / efuse**；骨架阶段用 TRNG 兜底 |
| 导入 | 导入备份时**逐条解密并重新封装**写入 `INK_KV_BLE_BOND`，**不在备份文件里留存明文副本** |
| 导出 | 导出时**直接复制已加密的 `nonce + 密文`**，**不要**先解密再重新加密（避免明文在内存中多停留一次） |

> **★ 为什么备份里的密钥比 nvm 里的更危险**：`nvm` 分区在机身内，攻击者需要物理接触或已攻破固件；**备份文件会被用户主动拷到电脑、SD 卡、网盘**，脱离设备保护。明文绑定密钥 + 已知设备标识 = 可冒充设备（ADR-10 / 原厂安全发现 H8）。
> **★ 加密不等于安全**：骨架阶段 `ks_derive()` 用 **CRC 派生密钥流，无密码学强度**。即使备份文件里的绑定密钥是「加密的」，用 CRC 派生密钥流等于**明文**。**目标必须换 mbedtls AES-CTR**（安全阻塞项，见 §十）。
> **建议（待契约确认）**：备份文件是否需要**整体加密**（而不仅是绑定密钥字段）。ADR-23 只要求「绑定密钥加密存储」；但备份还含「设置 + 阅读记录索引」，阅读记录会泄露用户在读什么书。若要整体加密，需要一个**用户口令或设备密钥派生**的方案 —— 设备密钥派生的备份只能在同一台设备上导入（会削弱「换机恢复」能力），需权衡。
> **与路径安全的关系**：备份文件路径 `user/backups/ink601-settings.backup` 是**固定路径**（ADR-23 约定优于配置），不来自用户输入，但仍应过 `ink_path_is_safe()` / `ink_path_join_safe()`；落盘一律走 `ink_fs_write_atomic()`。


---

## 九、内存与 DMA 安全（ADR-06 / ADR-13）

| 项 | 规则 |
|---|---|
| DMA 可见缓冲 | 必须显式 `ink_hal_dcache_clean()`（CPU 写 → 外设读）或 `ink_hal_dcache_invalidate()`（外设写 → CPU 读） |
| 帧缓冲 | 送显前 `ink_hal_dcache_clean(fb, INK_FB_ALLOC_BYTES)`；HAL 的 `ink_hal_lcdc_send()` 再 clean 一次（防御性） |
| 字形位图 | dcache 维护**封装在 `ink_font_glyph()` 内部**（命中 → invalidate，未命中 → clean），调用方不可能漏掉 |
| D-Cache 实现 | Cortex-M33 无 `dc` 指令，走 SCB：`DCIMVAC = 0xE000EF60` / `DCCMVAC = 0xE000EF6C`，行 32 B，末尾 `dsb sy` |
| 共享状态 | 4 把锁：`ink_cache_mutex` ✅ / `ink_nvm_mutex` ✅ / `ink_fs_mutex` **待补** / `ink_pm_mutex` **待补** |
| 路径拼接 | 一律 `ink_path_join_safe()`，禁止 `strcpy` / `sprintf`（ADR-10 精神：`ink_str_copy` 带容量） |

> **待实测**：是否需要 MPU 保护（例如把 `user` 分区映射为只读、把 `.pm_ctx` 段设为不可执行）；当前代码**没有 MPU 配置**。

---

## 十、待实测 / 待接线清单

| 项 | 状态 |
|---|---|
| **TRNG 基址** | `UART_BASE + 0x100` 占位，需 datasheet 确认；需验证上电首次读取的熵质量 |
| **`ks_derive()` → mbedtls AES-CTR** | **安全阻塞项**；CRC 派生密钥流无密码学强度 |
| **`ink_svc_ota.h` 防回滚注释** | **已解决**：注释已与实现统一为相等放行 |
| **`ota_pack.py` 文档** | **已解决**：已改为「不得小于；相等放行」，与固件语义（只拒绝更旧的包，相等放行）一致 |
| **FTABLE 原子性** | 单份 16 B；擦除后写入前掉电会找不到活动槽。建议双份 + 代数标记，或先写 `ftable_b` |
| **`ftable_b` 分区** | 已划 128 KB，未使用 |
| **bootloader 是否可升级** | **已解决**：`ota_writable = false`，bootloader 分区不参与常规 OTA，只允许走 `sys` 恢复镜像的专用通道 |
| **`security_counter` 双份不一致** | NVM（`0x0501`）与 FTABLE 各一份；不一致时以哪个为准，需定义 |
| **bootloader 校验** | 是否校验 FTABLE CRC32 与 `security_counter`；未烧录公钥时是否拒绝启动 |
| **块偏移索引表** | `ink_ota_block_get()` 顺序扫描，复杂度 O(n²) |
| **mbedtls `r\|\|s` → MPI 拆分** | 由 BSP 绑定层完成 |
| **MPU 配置** | 当前无；建议把 `user` 分区只读映射、`.pm_ctx` 不可执行 |
| **EPUB/FB2/MD 解析器安全** | 未实现；实现时必须防 zip-bomb（流式解压 + 上限）与 XXE（禁用实体扩展） |
| **OTA 中断恢复** | 升级中途掉电的恢复路径未定义 |

### 10.1 v1.1 新增（ADR-23）

| 项 | 状态 | 关联 |
|---|---|---|
| 网页刷机必须进 BOOT 下载模式 | **待接线**；进入 BOOT 模式的按键组合 / 时序**需契约定义**（硬件只有 1 个电源键 PA34） | ADR-23 / §五·二.1 |
| 网页刷机识别分区布局；布局一致时只更新主程序、保留设置与字体 | **待接线** | ADR-23 / §五·二.1 |
| 整片擦除前必须提示备份（阻塞式确认） | **待接线**；提示必须说明「备份文件本身也会被擦掉，请先拷到电脑或 SD 卡」 | ADR-23 / §五·二.2 |
| 「不要把应用包当完整镜像写到地址 0」提示 | **必须写进提示页**；网页刷机与 SD 整片镜像必须是两个入口 | ADR-23 / §五·二.3 |
| 救砖通道是否强制 ECDSA-P256 验签 | **需契约确认**：ADR-23 未明确；ADR-10 安全目标 1 要求「任何升级包必须过验签」 | ADR-10 / ADR-23 / §五·二.4 |
| `bootloader` 在救砖通道中的可写性 | **需契约确认**：常规 OTA 为 `false` | ADR-15 / ADR-23 / §五·二.4 |
| 整片镜像容器格式是否复用 `INKP` | **需契约确认**：`INKP` 的 `part_count ≤ 8` 与 P3 白名单（拒绝 `user`/`nvm`/`reserved`）与整片镜像语义冲突 | ADR-15 / ADR-23 / §五·二.4 |
| `sys` 恢复镜像自身的签名 | **需契约确认** | ADR-23 / §五·二.4 |
| 配置备份里的 BLE 绑定密钥**必须加密存储、不得明文** | **安全要求**；导出时直接复制 `nonce + 密文`，不先解密 | ADR-10 / ADR-23 / §八·二 |
| 备份文件是否整体加密 | **需契约确认**：ADR-23 只要求绑定密钥加密；阅读记录会泄露用户在读什么书 | ADR-23 / §八·二 |
| `ks_derive()` → mbedtls AES-CTR | **安全阻塞项**（与 §十 原有条目同一条）：CRC 派生密钥流使「加密的备份密钥」等价于明文 | ADR-10 / §八·二 |
