# EPD_Reader / epdiy-epub 多 agent 产出独立验收报告

- 验收日期：2026-12-05
- 验收人：独立验收监督员（只读代码 + 跑构建；未改任何源码、未烧录、未 git 操作）
- 验收对象：
  1. `docs/reader-system-proposals.md`（调研：三版系统方案）
  2. `docs/repo-cleanup-report.md`（重构：前端/驱动分离 + 旧 UI 清理 + 版权清单）
  3. `docs/audit-report.md`（审计：P0×4 / P1×12 / P2×16 / P3×8 + 修复记录）
  4. 修复 agent 代码改动（font_ft 持锁协议、quiesce_layout、USB 守卫、EpubList 边界、封面失效、I2C3 锁、afterTurn debounce）
  5. 主线程改动（SDK dfs_elm.c elmblk0 512e + 独立反弹缓冲、usb_disk.c MSC 代理、TF 双挂载、EpubList 追加扫描）

**总结论：有条件通过**（详见文末；阻塞项 2 条，均为 USB 存储路径新发现的高危残留）。

---

## A. 构建验证 —— 通过（附一次瞬时失败记录）

命令（Git Bash，与任务书一致，-j4）：

```bash
cd D:/code/EPD_Reader/epdiy-epub/project
export SIFLI_SDK="D:\code\sifli-sdk"
export PYTHONPATH="D:\code\sifli-sdk\tools\build;D:\code\sifli-sdk\tools\build\default"
export PATH="/d/code/toolchain/arm-gnu/arm-gnu-toolchain-13.3.rel1-mingw-w64-i686-arm-none-eabi/bin:/c/Python314:$PATH"
export RTT_CC=gcc
export RTT_EXEC_PATH="D:\code\toolchain\arm-gnu\arm-gnu-toolchain-13.3.rel1-mingw-w64-i686-arm-none-eabi\bin"
scons --board=sf32-oed-epd_bc601 --board_search_path=.. --no-sf-pkg -j4
```

| 轮次 | 操作 | 结果 |
|---|---|---|
| 1 | 增量构建 | **LINK 失败**：`ld.exe: warning: ... RWX permissions` 后 `collect2.exe: error: ld returned 1 exit status`，**无任何具体错误文本**（无 undefined reference / region overflow）。疑似宿主瞬时问题（32 位 ld 内存压力或产物文件被占用），非代码错误 |
| 2 | 原命令重跑 | **绿**：`scons: done building targets.`，main.elf 生成 |
| 3 | 删除 main.elf 强制重链接 | **绿**：链接可复现，排除偶然 |

产物与资源（第 2/3 轮一致）：
- `build_sf32-oed-epd_bc601_hcpu/main.elf`（20,863,376 B，含调试信息）；固件 binary **5,882,300 B**；ftab.bin 11,280 B；download.bat / sftool_param.json 正常生成。
- **ROM：6,018,176 / 6,291,456 B（95.7%，余量仅 273,280 B ≈ 267 KB）** —— 后续加功能需警惕 ROM 逼近上限。
- RAM：271,760 / 523,264 B（51.9%）；lcpu binary 7,104 B。
- 唯一链接警告为 RWX LOAD segment（SDK 链接脚本既有行为，历次构建相同）。

结论：**构建绿、可复现**。第 1 轮瞬时链接失败建议留意宿主环境（杀毒/内存），不构成代码阻塞。

---

## B. font_ft 持锁协议复核（P0-2）—— 通过

文件：`lib/epdiy/font_ft.c`（681 行，全文核读）。

### rasterize_glyph 所有返回路径锁状态（:299-369）

| 路径 | 锁状态 | 判定 |
|---|---|---|
| 锁前快路径 `!g_font_valid/!g_ft_face` → NULL | 未取锁 | ✓ 一致 |
| 取锁后复查失败 → release + NULL（:307） | 已释放 | ✓ |
| **缓存命中 → 持锁返回**（:311-314） | 持锁 | ✓ 符合新契约 |
| FT_Load_Glyph 失败 → release + NULL（:322） | 已释放 | ✓ |
| FT_Render_Glyph 失败 → release + NULL（:333） | 已释放 | ✓ |
| malloc CachedGlyph 失败 → release + NULL（:342） | 已释放 | ✓ |
| malloc bitmap 失败 → free(g) + release + NULL（:353） | 已释放，无泄漏 | ✓ |
| 成功插入缓存 → 持锁返回（:368） | 持锁 | ✓ |

### 全部调用方用完必释放（rasterize_glyph 为 static，调用方仅在本文件）

- `draw_char`（:395-421）：fallback 二次 rasterize 路径正确（第一次 NULL 不持锁）；取 cg 后无提前 return；绘制完成 release ✓
- `get_char_bounds`（:423-437）：!cg 提前 return 不持锁；测宽完成 release ✓
- `epd_get_glyph`（:376-385）：拷贝进 g_tmp_glyph 后 release ✓
- `epd_font_ft_preheat`（:534-535）/ `preheat_thread_entry`（:565-566）：`if (cg) release` ✓
- `epd_font_ft_debug_glyph`（:623-664）：!cg 提前 return 不持锁；诊断读取全程持锁，末尾 release ✓

### setter / 生命周期

`set_size`（:255-262）、`set_bold`（:265-274）、`cache_clear` 公开接口（:282-287）、`deinit`（:247-254）、`init/init_from_file`（:217-246）：清缓存/cmap 清/face 销毁重建/metrics 重算**全部持 g_ft_mutex**；**preheat_stop 一律在取锁前**（预热线程会取同一锁，锁外调用防死锁）✓。取锁后复查 face 有效性 ✓。

### msh 路径

- `fontstat`（:670-681）：只读 volatile 统计计数与 int 快照，不解引用 glyph 指针，无需持锁（诊断用途可接受瞬时不一致）✓
- `ftglyph` → debug_glyph：全程持锁 ✓

### 残留观察（非阻塞，列入 H）

1. `preheat_stop`（:605-617）仍保留 **5s 超时后继续**分支：超时即 free `g_preheat_text` 并复位 stop=0，若线程未退出存在 text UAF/线程复活窗口（与 P0-3 同类）。概率极低（预热无慢 IO，每字符最多一次光栅化），但建议后续改完成量等待。文件字体场景下若预热超时存活到 USB 卸载后，还会经 FT 文件流访问已卸载 fs（与 D 节 New-1 叠加）。
2. `g_tmp_glyph` 静态单例：当前唯一调用方为主线程 renderer 的 `get_space_width`（EpdiyFrameBufferRenderer.h:202），无跨线程使用；若未来排版线程调 `epd_get_glyph` 会竞态，建议在头文件注明约束。
3. `UiApp::tick` 每 tick `set_bold(top()->fontBold())`（ui_app.cpp:193）：页面栈字重切换可在排版线程运行中清缓存——**UAF 已被持锁协议消除**，但同页可能混排两种字重（视觉问题）+缓存抖动。

---

## C. P0-1 elmblk0 独立反弹缓冲复核 —— 通过

文件：`D:/code/sifli-sdk/rtos/rtthread/components/dfs/filesystems/elmfat/dfs_elm.c:1082-1195`。

- `_elmblk_read`（:1122-1150）/`_elmblk_write`（:1152-1182）**只用 `_elmblk_buf(ss)` 返回的 `_elmblk_bounce`**（独立 rt_malloc，:1111-1120）；全函数无任何 `d->page_buffer` 引用。grep 证实 `page_buffer` 仅出现在 dhara 设备初始化与 `dhara_map_init`（内部 scratch）✓
- **cached 同页优化在独立缓冲下安全**：`dhara_map_write` 签名为 `const uint8_t *data`（SDK dhara/map.c:441），`journal_enqueue` 把数据+meta 拷入内部 page_buf，**不回写调用方缓冲**；`push_meta` 只污染内部 scratch。bounce 中页数据在多次扇区写之间保持干净 ✓
- 读路径：NOT_FOUND memset 0xFF（正常未写扇区语义）；ECC 纠正走 copy_block（内部 scratch）后 nand_read 到 bounce，返回数据干净 ✓
- **GETGEOME 512e 换算正确**（:1091-1098）：ss=1<<log2_page_size=2048，`sector_count = dhara_map_capacity * (ss/512)` = 页数×4，bytes_per_sector=block_size=512 ✓
- `dfs_elm_unmount`（:186-211）只 free FATFS、清 disk[]，**不销毁 dhara map/page_buffer** → 卸载后 elmblk0 仍可用 ✓
- `_elmblk_buf` 尺寸变化时先 free 再 malloc，失败返回 NULL 且读写返回 0（安全失败）；2KB SRAM 常驻开销可接受 ✓

结论：审计 P0-1 描述的别名损坏机制已被正确消除，主线程修法与审计建议方案 1 一致。

---

## D. quiesce / USB 路径复核（P0-3/P0-4、P1-3/4/5/6/7、P2-2）

### 已验证通过项

- **stop_layout_thread 可靠等待**（EpubReader.cpp:101-126）：信号量（构造创建，初值 0，EpubReader.h:58）无限等待 + 循环核对 running（正确消费上一线程迟到的 release）；`start` 在 startup 前置 running=1（:92，消除启动竞态）；线程退出时 `running=0` + release 为最后访问 this 的动作（:72-75）；信号量创建失败兜底为无限轮询。**所有 delete parser 路径（next/prev/render/load/set_state_section/restore_by_anchor/析构）均先经 stop** ✓
- **quiesce_layout = stop + preheat_stop**（:128-132）；`ui_reader_quiesce` 经 s_active_reader 转发（page_reader.cpp:54-62）✓
- **USB 进入守卫**（main.cpp:520-531）：`ui_reader_quiesce()`（阻塞确认）→ `epd_font_ft_preheat_stop()` → `ui_reader_persist()` → `dfs_unmount("/")`，旧 40×50ms 盲等已删除；USB 模式期间主循环 `continue` 不 tick ✓
- **USB 退出**（main.cpp:532-546）：重挂载 flash0 → `epub_list_state.is_loaded=false` → 遍历页面栈 `onStorageExit` → markDirty+全刷。RootPage::onStorageExit（page_root.cpp:1134-1143）：is_loaded 复位 + `ui_covers_invalidate()` + lib/files invalidate ✓
- **ui_covers_invalidate**（ui_covers.cpp:161-174）：64 槽 tried/ok/tw/th 全清 + thumb epub_mem_free ✓
- **P1-5**：next 章节切换前 `current_section+1 >= spine_count` 钳回末页 return（EpubReader.cpp:221-231）✓
- **P1-6**：prev 书首（第 0 章第 0 页）直接 return，uint16 不下溢（:271-273）✓
- **P1-7**：find_page_by_anchor 两处未找到均返 -1（RubbishHtmlParser.cpp:419、:440）；restore_by_anchor `>=0` 才赋值，否则保持原页+告警（EpubReader.cpp:452-460）✓
- **P2-2 afterTurn debounce**（page_reader.cpp:181-198）：sv_idx/sv_sec/sv_page 快照，仅实际变化才 save；leave/USB/休眠走强制落盘不受限 ✓
- **rebuildWithAnchor/leave/openReader/resume 无悬垂**：delete m_reader 经 ~EpubReader（停线程+停预热+删信号量+删 epub/parser）；s_active_reader 在 delete 与重赋值之间的短暂悬垂仅存在于主线程单线程上下文（USB 守卫/quiesce 均在主线程调用），无并发调用方 ✓
- **EpubList::load 边界（P1-2/P1-10）**：写前 `num_epubs >= MAX_EPUB_LIST_SIZE` 即 break 且 delete epub 防泄漏（EpubList.cpp:78-83）；path/title `strncpy(MAX-1)` + 显式补 '\0'（:86-89）✓
- **追加扫描**：ensureLoaded 先 load("/") 再 load("/sdcard")（page_root.cpp:469-472），TF 缺席静默返回 false（EpubList.cpp:109）；load 成功后 apply_saved_progress ✓
- **TF 双挂载**：SF32Paper.cpp:270-290，内部固定挂 "/"，sd0 在则 mkdir+挂 "/sdcard" ✓
- **MSC 代理**：usb_disk.c 每次操作动态选 backend（sd0 优先，无则 elmblk0），control/read/write 全转发 ✓

### 新发现（审计与修复记录均未覆盖）

**[New-1｜高] 文件字体 fd 悬垂跨 dfs_unmount → USB 路径 UAF**
- 链路证实：`font_manager_select`（非内置字体，font_manager.c:123）→ `epd_font_ft_init_from_file` → `FT_New_Face` → SDK ftsystem 端口（external/freetype/lib_interface/ftsystem.c:266 调 ft_fopen）→ 本仓 `src/ft_dfs_bridge.c` 的 ft_fopen **持有 dfs fd 常驻**（main.map 证实 ft_fopen/ft_fread 已链接）。
- `dfs_unmount` 不关闭已打开 fd（SDK dfs_fs.c:378-418 证实），elm unmount free FATFS 后，fd 对应 FIL 的 fs 指针悬垂。
- USB 守卫只停排版/预热线程，**不处理 FT face 的打开 fd**。卸载后紧接的 `draw_usb_storage_page()`（main.cpp:530）绘制"USB 存储模式/电脑正在读写本书库"等字形，大概率缓存未命中 → FT_Load_Glyph → ft_fread → 对悬垂 fd lseek/read → **UAF**。退出重挂载后 face 永不重建，之后任何缓存未命中同样踩悬垂 fd。
- 触发条件：用户选择了 /fonts/*.ttf 文件字体（换字体是既有真实用法）+ 插 USB。内置字体（memory face）不受影响。
- 该问题在修复前即存在（旧代码同样卸载），非本轮引入的回归；但修复记录"无 dfs 并发访问"的结论只覆盖了线程并发，未覆盖悬垂句柄访问。
- 建议：USB 进入前若当前为文件 face 先 `epd_font_ft_deinit()`（退出后重 select 当前字体）；或字体整文件读入 PSRAM 走 FT_New_Memory_Face。

**[New-2｜高] TF 在位时 USB 卸载/重挂载不完整 → 陈旧 FAT 损坏风险**
- 证实：`RT_USING_SPI_MSD=1`（rtconfig.h:96），spi_msd.o 已链接；开机有卡则注册 sd0（无检测脚，生命周期开机固定）。usb_disk.c 优先暴露 sd0 → **TF 在位时 PC 读写的是 TF**。
- 但 USB 守卫只卸载 "/"（内部存储，此时并未暴露给 PC），**/sdcard 的 elm 挂载全程存活**；PC 经 MSC 直写 TF 后，设备侧 FatFs 的 FAT 缓存（fs->win）陈旧。退出时只重挂 "/"，**/sdcard 永不重挂** → 设备后续读 TF 新书走错簇链、写 TF 时可能把陈旧 FAT 写回 → 静默损坏（与 P0-1 同级别的坏库风险，只是发生在 TF 上）。
- 无 TF 时路径正确（暴露 elmblk0 + 卸载 "/"）。
- 建议：USB 进入时卸载 MSC 后端对应卷（TF 在位卸 /sdcard；内部卷可保留），退出时统一重挂全部；或双卷同卸同挂。

**[New-3｜中] EpubList::load 重扫不清槽位进度字段**
- load 只写 path/title（EpubList.cpp:86-89），`current_section/current_page/pages_in_current_section` 保留旧值；apply_saved_progress 只修正 progress.cfg 命中的书。PC 增删书后，新书可能继承同索引旧书的位置（错误起始页）。这是 P1-3 修复启用重扫后暴露的副作用。建议 `!is_loaded` 时清零槽位进度字段。

**[New-4｜低] PageReader 无 onStorageExit**
- USB 期间 PC 删除正在阅读的书：退出后 reader 仍持旧路径，render 走坏书路径（P1-8 未修，RT_ASSERT/空指针）。建议 reader 页在 onStorageExit 校验书本存在性或失效回书架。

**[New-5｜低] usb_disk.c 注释与实现不符**
- 注释称"支持运行中插拔后的重新枚举"，实际无检测脚、无 USB 重枚举机制，backend 开机固定。运行中物理拔卡只会让 PC 侧 IO 报错（不会中途换盘，实际比注释更安全）。建议修正注释，避免后续维护者误以为有热切换保护。

结论：**清单内修复项全部验证通过**；但 USB 存储路径存在 New-1/New-2 两条高危残留，真机 USB 回归前必须先修（见文末阻塞项）。

---

## E. 前端/驱动分离完整性 —— 通过

- `grep src/ui` 板级私有符号 extern（bc601_frontlight_*/epd_display_request_*/set_part_disp_times/epd_panel_temperature/oedtps_*）：**零命中**（仅 ui_board.h 注释提及）✓
- `src/ui/ui_board.h`（统一接口声明，含 extern "C" guard）与 `src/boards/ui_board.cpp`（桥接实现）在位；main.cpp 经 ui_board.h 访问板级能力 ✓
- 旧 UI 残留 grep（UIRegionsManager/g_area_array/handleEpubList/render_main_page/reading_settings_draw/static_add_area）：**零命中**；构建绿从链接层面证明无悬垂引用 ✓
- 行数抽查与清理报告一致：epub_screen.cpp **96**、SF32_TouchControls.cpp **131**、reading_settings.cpp **312**（main.cpp 现 833 行 vs 报告 827，差值为修复 agent 后续新增，合理）✓
- 未误删：`tools/`（waveform xlsx + waveform_xlsx_to_c.py 等）、`scripts/`、`src/book2/`（book_txt/book_layout 等 20+ 文件）、`ui_new/` 原型、`project/make_bc601_list.py`、板目录 `diag_cycle.py`、`ptab.json.nor_disabled` 全部在位 ✓

---

## F. 文档质量 —— 通过

### reader-system-proposals.md
- 三版方案（A 精简稳定 / B 完整体验 / C 差异化）功能清单、优先级、架构图、分期路线、风险对策齐全。
- **硬件约束**：§3.1 能做 / §3.2 有条件（PDF 走 PC 预渲染、PAN 低带宽、OTA 单槽+回滚）/ §3.3 明确排除（无 WiFi/无音频/无环境光传感器/无源笔）✓
- **预算**：§3.4 物理事实（388KB 前缓冲/776KB 混合缓冲/dhara 写放大禁忌）；§4.4 A 版 PSRAM 峰值 ~13.3MB + NAND 分区表；§5.4 B 增量峰值 ~15.5MB 超限 → 互斥纪律 ≤14MB；§6.4 C 带宽预算 20-100KB/s ✓
- 调研来源可溯（GitHub API 快照 + 本地参考），并如实声明抓取受限范围 ✓

### repo-cleanup-report.md 版权清单（逐项核实，actionable）
- 3.2-a 波形官方提取：**属实**，epd_configs_opm060d.c:8 注释"从官方 epdui.bin@0x268800（ver17）提取"，且 bc601 实际使用该数组 ✓
- 3.2-d El Aleph：`disk/no_oebps.epub` **已列入 .gitignore** ✓（另两本样书结论与 OPF 一致）
- 3.2-e 字体：scripts/LICENSE 为 MIT（Mr. PK 2017），**SourceSansPro OFL 文本确实缺失**；font/DroidSansFallback_NOTICE 在位 ✓
- 3.2-f lib/epdiy/LICENSE = **LGPL-3.0 全文在位**；README 目前无混合许可说明（报告已列为发布前动作，状态一致）✓
- .gitignore 覆盖 build_*/产物/日志/bak/__pycache__，且正确保留链接脚本配置目录 ✓

### audit-report.md 修复记录与代码一致性（抽查 9 条，超出要求的 3 条）
P0-2（持锁协议 + 工具栏 1 处/设置页 3 处 commit 前 quiesce）、P0-3（信号量 + 创建即 running）、P0-4（守卫序列）、P1-2/10（>=MAX break + delete epub + strncpy MAX-1）、P1-3/4（is_loaded 复位 + 封面失效）、P1-5/6/7（三处边界）、P1-9（I2C3 事务级 + RMW 级锁，失败路径均释放，调度器临界区建锁）、P2-2（afterTurn 快照）——**全部与代码一致**。
"遗留未修"清单亦属实：P1-12 load() 返回值取反仍在（EpubReader.cpp:149-153）、P1-8 RT_ASSERT 仍在（EpubList.cpp:122）、P1-11 双状态机仍在（main.cpp 系统页路径）。

---

## G. 真机回归必测清单（按风险排序）

1. **大章节排版中调字号/字重/字体**（工具栏 + 设置页共 4 个 commit 入口）：不崩溃、锚点保位、无混排字重。
2. **USB 插拔 + 拷书（内置字体）**：进入不崩、进度落盘、退出书架重扫、封面正确、新书可开可读、progress.cfg 无坏值。
3. **USB 插拔 + 拷书（先选 /fonts 文件字体）**〔New-1〕：**当前预期崩溃，必须先修再测**。
4. **TF 在位时 USB 模式**〔New-2〕：PC 拷书进 TF → 退出后设备可读新书、再写 TF 不坏 FAT；**当前预期有陈旧 FAT 风险，必须先修再测**。
5. **书末/书首翻页**：末章末页 next 停末页、进度不回绕；首章首页 prev 不下溢 65535；重启后位置正确。
6. **锚点失配恢复**（改字体/字号后）：保持原页 + 告警，不静默跳第 0 页。
7. **TF 插拔**（开机带卡/不带卡两态）：书架追加扫描、FilesTab /sdcard 浏览、USB 后端选择正确。
8. **电源键/空闲休眠/唤醒**：前光关/恢复、休眠前进度落盘、唤醒键丢弃不误触。
9. **前光并发刷屏**（I2C3 锁）：亮度/色温滑条拖动同时翻页刷新，无闪烁、无电源轨错乱、AW 端口不丢位。
10. **20 本满 + TF 追加**：不越界、截断行为可接受（提示缺失为 P2 遗留）。
11. **USB 期间 PC 删除正在阅读的书**〔New-4〕：退出后行为（当前预期走坏书 assert，需观察）。
12. **排版线程快速 start-stop**（连续切章/退阅读页/重建）：无 UAF（信号量路径）。
13. **长时间稳定性**：fontstat 观察字形缓存 LRU（3MB 上限）命中/逐出、无内存泄漏；翻页 debounce 生效（位置不变时不重写 progress.cfg）。

---

## H. 遗留问题汇总

### 未修（与修复记录声明一致，已核实仍在）
- **P1-1** JPEG/PNG helper 跨线程单例（含图书籍排版/渲染并发 → 花屏/崩溃）
- **P1-8** 坏书/缺 fs RT_ASSERT 重启（Epub.cpp / EpubList.cpp:122）
- **P1-11** 系统页双状态机（低电/充电页触摸门控卡死）
- **P1-12** EpubReader::load() 返回值取反（地雷，当前调用方忽略返回值）
- **P2 其余 15 项**（空闲超时 int 溢出、触摸超时不 drain、overlay 强制 GC16、白屏闪、图片重读 zip、封面同步阻塞、QuickPanel 全重绘、FilesTab 截断、大字号压底栏、mm_wait_te 忙等、温度只读一次、g_epd_power_on 恒 0、/fs 路径存疑、gt967 校验丢 UP、force_full 竞态）
- **P3 全部 8 项**

### 本轮验收新发现（详见 D 节）
- New-1（高）文件字体 fd 悬垂跨 USB 卸载 —— **阻塞**
- New-2（高）TF 在位时 /sdcard 不卸不重挂 —— **阻塞**
- New-3（中）重扫后槽位进度残留
- New-4（低）PageReader 无 onStorageExit
- New-5（低）usb_disk.c 注释失实
- 另：preheat_stop 5s 超时分支（B 节）、ROM 余量仅 ~267KB（A 节）

### 发布前版权动作（已核实状态）
1. **波形表**：官方 epdui.bin 提取数组为 bc601 实际使用波形，公开仓库即再分发 → 换屏厂正式波形（tools/waveform_xlsx_to_c.py 可生成）或取得授权（高）
2. waveform/epd_waveform.bin 来源确认 + 厂商 xlsx 分发许可确认（中）
3. El Aleph（disk/no_oebps.epub）**已 gitignore，无需额外动作**，保持即可 ✓
4. **补 SourceSansPro OFL 1.1 许可文本**（scripts/ 下缺失，现 LICENSE 为脚本 MIT）
5. README 增加混合许可说明：MIT（根）+ **LGPL-3.0（lib/epdiy，静态链接嵌入式分发需保留许可文本并提供可重链接材料/源码）** + SiFli BSD 第 4 条芯片限制声明
6. book2/ttf_font.c 过时字体注释修正（低）

---

## 验收结论

**有条件通过。**

- 五类产出中声明的全部修复/重构/文档内容**与代码实际一致**（抽查 9 条修复记录全中），构建**可复现绿**，分离完整性与文档质量通过。修复 agent 与主线程的清单内工作质量合格。
- **阻塞项（真机 USB 回归与发布前必须修复）**：
  1. **New-1**：文件字体 FT face 的 dfs fd 跨 `dfs_unmount("/")` 悬垂 —— USB 存储页绘制或退出后任何字形缓存未命中即 UAF。修法：卸载前 deinit 文件 face（退出后重建），或字体改内存 face。
  2. **New-2**：TF 在位时 MSC 暴露 sd0，但设备侧 /sdcard 挂载不卸载、退出也不重挂 —— PC 写 TF 后设备侧陈旧 FAT 可致静默损坏。修法：按 MSC 后端卸载对应卷并在退出时重挂。
- 非阻塞建议尽快处理：New-3（槽位进度残留）、New-4（reader onStorageExit）、preheat_stop 超时分支改完成量、ROM 余量监控。
- G 节 13 项真机回归全部通过、H 节版权动作完成前，不得对外发布。

（本报告仅新增 docs/acceptance-report.md 一个文件；未改动任何源码/SDK/构建配置，未烧录，未 git 操作。构建日志留存于宿主 /tmp/acceptance_build{,2,3}.log。）
---

## 阻塞项修复复核（主线程，验收后追加）
- New-1 已修：main.cpp USB 进入前若 font_manager_get_current()>0 → epd_font_ft_deinit + init_builtin(原字号)；退出重挂载后 reading_settings_load 重建文件 face。
- New-2 已修：进入时 dfs_unmount("/sdcard") + dfs_unmount("/")；退出时 flash0→/ 与 sd0→/sdcard 双卷重挂。
- New-3 已修：EpubList::load  fresh scan 清零槽位 current_section/current_page/pages_in_current_section。
- New-4 已修：PageReader::onStorageExit stat 书本路径，缺失则 delete reader；主循环退出守卫 popToRoot。
- New-5 已修：usb_disk.c 注释更正（无热切换保护）。
- 构建：scons -j4 绿。待真机回归 13 项。
