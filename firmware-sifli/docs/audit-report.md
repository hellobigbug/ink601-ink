# EPD_Reader / epdiy-epub 固件只读审计报告

审计日期：2026-12-05
审计范围：`D:/code/EPD_Reader/epdiy-epub`（新 UI `src/ui`、主循环 `src/main.cpp`、板级 `src/boards`、引擎 `lib/Epub`、字体 `lib/epdiy/font_ft.c`、bc601 电源 `sf32-oed-epd_bc601/bc601_epd_power.c`）以及 SDK 补丁 `D:/code/sifli-sdk/.../elmfat/dfs_elm.c` + dhara。
审计方式：纯静态代码阅读，未修改 / 未构建 / 未烧录。

严重度定义：
- **P0** 崩溃 / 数据损坏（静默坏文件系统、UAF、越界写）
- **P1** 功能错误（可恢复崩溃、状态错乱、位置丢失、并发竞态）
- **P2** 体验 / 可靠性（卡顿、磨损、残影、边界退化）
- **P3** 优化空间

统计：**P0 ×4，P1 ×12，P2 ×16，P3 ×8**。

> 头号问题：USB MSC 的 `elmblk0` 反弹缓冲与 dhara 内部 scratch 复用同一块 `page_buffer`，PC 写书时会**静默损坏 NAND 上的 FAT 数据**（P0-1）。这是唯一会直接坏用户书库的问题，必须最先修。

---

## P0 — 崩溃 / 数据损坏

### P0-1　elmblk0 反弹缓冲与 dhara scratch 别名 → MSC 写盘静默损坏 FAT
文件：`D:/code/sifli-sdk/rtos/rtthread/components/dfs/filesystems/elmfat/dfs_elm.c:1108-1162`（`_elmblk_read` / `_elmblk_write`），`:1302`（`dhara_map_init(..., dhara_dev->page_buffer, ...)`）；`dhara/journal.c:815-866`（`push_meta`）。

机制（确凿）：
- `dhara_map_init` 把 `dhara_devs[0].page_buffer` 同时作为 **map 内部 scratch**（`j->page_buf`）。
- `_elmblk_write` 又把 **同一块 `d->page_buffer` 当作读写数据缓冲**：
  ```
  if (page != cached) dhara_map_read(&map, page, d->page_buffer); // 读整页
  memcpy(d->page_buffer + off, src + i*512, 512);                 // 改 512B
  dhara_map_write(&map, page, d->page_buffer);                    // 写整页
  ```
- 每次 `dhara_map_write → dhara_journal_enqueue → push_meta` 都会 `memcpy(j->page_buf+offset, meta)`（journal.c:827），checkpoint 对齐时还写 header magic/epoch/tail（:842-848）。**即 `page_buffer` 在每次写后被元数据覆盖。**
- NAND 页 2048B → `spp=4`，一个 dhara 页含 4 个 512B 扇区。`cached` 优化使同页后续扇区**不再重读**。于是第 2/3/4 扇区写入时，`page_buffer` 里未被本次 memcpy 覆盖的区域已是 `push_meta` 的元数据垃圾，最终整页 prog 把垃圾写回 NAND。

触发条件：PC 进入 USB 存储模式后写任何 ≥2 个落在同一 NAND 页的 512B 扇区（Windows MSC 通常 64KB 批量写 = 128 扇区，必然命中）。`_elmblk_read` 在 ECC 纠正路径（`dhara_map_read → copy_block → raw_gc → push_meta`）同样会把 scratch 垃圾当页数据返回。

后果：拷进的书 / FAT 表 / 目录项静默损坏，拔线重挂载后书打不开或文件系统错乱。注释“elm 已卸载，无并发”只考虑了线程并发，**忽略了单线程内的缓冲别名**。

建议修法（任选其一，推荐第 1）：
1. 给 `elmblk0` 单独分配一块页大小反弹缓冲 `elmblk_bounce`（≠ `map` 内部 `page_buf`），读写都用它；
2. 去掉 `cached` 优化，每个扇区写前都 `dhara_map_read` 重读整页（慢但正确）；
3. 最佳：按页聚合——把同页 4/8 个 512B 扇区先拼进独立缓冲，每页只做一次 `dhara_map_write`。
读路径同理用独立缓冲。

---

### P0-2　字体缓存 cache_clear 无锁且未停排版线程 → glyph UAF
文件：`lib/epdiy/font_ft.c:245-249`（`set_size`）、`:252-257`（`set_bold`）、`:240-244`（`deinit`）、`:109-113`（`cache_clear`）、`:274-342`（`rasterize_glyph` 释放锁后返回 cg）；触发点 `src/ui/overlay_reader_toolbar.cpp:209-214`。

机制：
- `rasterize_glyph` 在 `g_ft_mutex` 保护下查/插缓存，但**返回 cg 指针时已释放锁**（:285/:341），调用方 `draw_char`/`get_char_bounds` 在锁外读 `cg->bitmap_4bpp`。
- `set_size`/`set_bold`/`deinit` 调 `cache_clear()`（逐出并 `epub_mem_free` 所有 glyph）**完全不持 `g_ft_mutex`**，也只 `preheat_stop()`，**不停排版线程**。
- 工具栏步进器顺序：`reading_settings_commit(r)`（→`apply`→`set_size`→`cache_clear`）**先于** `m_page->rebuildWithAnchor()`（→`delete reader`→`stop_layout_thread`）。若此时 `PageReader` 后台排版仍在跑（大章节常见），排版线程正在 `rasterize_glyph`/持 cg → 主线程 `cache_clear` 释放同一 glyph → **UAF**。
- 另：`UiApp::tick` 每次 `epd_font_ft_set_bold(top()->fontBold())`，从阅读页（bold=用户值）压入设置页（bold=1）时若字重变化即 `cache_clear`，而阅读页排版线程未停 → 同样竞态。

触发条件：阅读大章节（后台排版进行中）时调字号/字重/字体，或页面栈字重切换。

建议修法：
- `cache_clear`/`cmap_cache_clear`/`recalc_metrics` 全部纳入 `g_ft_mutex`；
- `set_size`/`set_bold` 在清缓存前先停排版线程（或让排版线程也持 `g_ft_mutex` 读 cg，即“返回前不释放锁、由调用方在锁内拷贝/绘制”）；
- 工具栏 relayout 改为**先 `rebuildWithAnchor`（停线程）再 `commit`**，或 commit 内显式停排版。

---

### P0-3　stop_layout_thread 超时 / 启动竞态 → delete parser 时线程仍在跑（UAF）
文件：`lib/Epub/EpubList/EpubReader.cpp:94-110`（stop）、`:75-92`（start）、`:51-73`（thread_func）；调用方 `next():199-204`、`prev():213-219`、`~EpubReader():23-28`、`render():252-258`。

机制：
- `stop_layout_thread` 置 `m_layout_stop=1`，最多等 5s（500×10ms）`m_layout_running` 清 0；**超时只打印错误就继续**，随后 `m_layout_thread=NULL; m_layout_stop=0`。调用方紧接着 `delete parser`。若单个 `block->layout`（大图解码 / 慢 SD 读）>5s，线程仍在 `parser->layout_continue` 内 → **UAF**，且 `m_layout_stop` 被复位 0 后线程循环条件复活。
- 启动竞态：`rt_thread_startup` 后线程未必已运行（`m_layout_running` 仍 0）。此刻若调 stop，`m_layout_thread!=NULL` 进入等待，但 `running==0` 使等待立即退出 → 置 `stop=0`、`thread=NULL`；随后线程才真正运行，`while(!m_layout_stop && parser...)` 中 stop 已被复位、parser 可能已删 → UAF。

触发条件：排版线程被慢 IO 阻塞 >5s 时切章/退阅读页；或 start 后极短时间内 stop。

建议修法：
- 用信号量/完成量让线程**退出时通知**，stop 无限等待（或等待后强制 `rt_thread_delete` 并保证不再访问 parser）；
- `m_layout_running` 改为线程入口前置 1（创建即视为 running），消除启动窗口；
- 超时分支绝不能继续 delete parser；应阻塞到线程确认退出。

---

### P0-4　USB 卸载与排版线程 FS 访问竞态
文件：`src/main.cpp:1249-1257`（USB 进入：等 40×50ms=2s 后 `dfs_unmount`）；`lib/Epub/RubbishHtmlParser/blocks/ImageBlock.h:34`（layout 线程 `get_item_contents`→miniz→dfs 读）。

机制：进入 USB 模式仅 `for(i<40 && ui_reader_pending_layout()) mdelay(50)` 等 2s，**超时即卸载**。排版线程的 `ImageBlock::layout`/`TextBlock` 仍可能经 `ZipFile::read_file_to_memory → mz_zip_reader_init_file`（fopen/dfs）访问 `/`、`/sdcard`。`dfs_unmount` 释放 elm/dhara 结构时线程持有打开的 FILE* / 正在 `disk_read` → **elm/dhara UAF / 坏盘**。2s 不是保证。

触发条件：阅读含图书籍、后台排版未完成时插 USB。

建议修法：卸载前**强制停排版线程并确认退出**（`stop_layout_thread` 改可靠版，见 P0-3），停 preheat，`ui_reader_persist` 后再卸载；或卸载失败/超时时不进入 USB 模式并提示。退出重挂载后还需复位 `is_loaded`（见 P1-3）。

---

## P1 — 功能错误 / 并发竞态

### P1-1　共享 JPEG/PNG helper 单例跨线程竞态
文件：`lib/Epub/Renderer/Renderer.cpp:18-39`（`jpeg_helper`/`png_helper` 缓存单例）、`:41-64`；`ImageBlock.h:35`（layout 线程 `get_image_size`）vs `:55`（主线程 `draw_image`）。
机制：helper 含可变状态（`JPEGHelper::m_data/m_data_pos/renderer/x_pos/...`，`PNGHelper::PNG png/tmp_rgb565_buffer`）。排版线程 `get_image_size` 与主线程 `render_page→draw_image` 并发用**同一单例** → 解码器状态/行缓冲互踩 → 花屏/崩溃。
修法：helper 改为每次调用栈/堆局部实例，或给 helper 加锁，或排版线程只做尺寸解析（独立轻量路径）不碰渲染单例。

### P1-2　EpubList::load 追加模式静态数组越界
文件：`lib/Epub/EpubList/EpubList.cpp:53`（`if(!is_loaded) num_epubs=0`）、`:76-83`（先写 `epub_list[num_epubs]` 再 `++`，`== MAX_EPUB_LIST_SIZE(20)` 才 break）。
机制：`LibraryTab::ensureLoaded` 先 `load("/")` 再 `load("/sdcard")`（追加，`is_loaded` 已 true → `num_epubs` 不清 0）。若根目录已 20 本，追加时 `num_epubs==20`，写 `epub_list[20]`（数组仅 0..19）**越界**，且 break 条件是 `==20` 而非 `>=20`，`++` 到 21 后永不命中 → 连续越界写直到 readdir 结束 → 静态区内存损坏。
修法：写前判 `if(num_epubs>=MAX) break;`，break 用 `>=`；追加模式也要边界保护。

### P1-3　is_loaded 永不复位 → USB 退出后书架不刷新
文件：`src/ui/page_root.cpp:460-478`（`ensureLoaded` 判 `!epub_list_state.is_loaded` 才重载）；`is_loaded` 仅在 `EpubList.cpp:127` 置 true，全 src 无置 false。
机制：`RootPage::onStorageExit→m_lib->invalidate()` 只清 `m_loaded`，但 `ensureLoaded` 内层判全局 `is_loaded`（仍 true）→ 跳过重载。PC 增删书后书架仍是旧列表（FilesTab 用自己的 rescan 反而正常，二者不一致）。
修法：`onStorageExit`/`invalidate` 同时 `epub_list_state.is_loaded=false`（并清封面缓存，见 P1-4）。

### P1-4　封面缓存无失效 → 书变更后封面错位
文件：`src/ui/ui_covers.cpp:27`（`s_slots[64]`）、`:79-133`（extract 按 book_index 缓存，tried/ok/thumb 永不失效）。
机制：缓存按索引存，USB 退出/书增删排序后索引→书映射变化，旧封面贴到新书上；且 thumb 只增不减（无 eviction）。
修法：提供 `ui_covers_invalidate()`，在 `onStorageExit`/书架重载时清空所有 slot 并 free thumb。

### P1-5　next() 章节 ++ 无上界 → 回绕 + 非法进度
文件：`lib/Epub/EpubList/EpubReader.cpp:196-204`（`state.current_section++` 无 spine 上界检查）；`Epub.cpp:330-355`（`get_spine_item` 越界回绕 0）。
机制：最后一章末页再 next → `current_section=spine_count`（越界），render 时 `get_spine_item` 回绕到第 0 章显示，但 `state.current_section` 仍是越界值并被 `save_reading_progress` 落盘；下次开书 `set_state_section(越界)` 又回绕 → 章节号/进度错乱。
修法：next 前判 `current_section+1 < epub->get_spine_items_count()`，到书末停在末页（或明确提示“已是最后一章”）。

### P1-6　prev() 书首 current_page-- 下溢并落盘
文件：`lib/Epub/EpubList/EpubReader.cpp:207-240`（section==0 && page==0 时落到 `:239 state.current_page--`）；`page_reader.cpp:164-167 afterTurn→save`。
机制： uint16 `0-- = 65535`，`afterTurn` 立即把 65535 写进 progress.cfg；render 的 `>60000` 钳回 0 是事后补救，但**坏值已落盘**，下次启动恢复 65535。
修法：prev 在书首直接 return（不减）；或 `if(current_page>0) current_page--;`。

### P1-7　find_page_by_anchor 未找到返回 0（非 -1）→ 锚点恢复丢位置
文件：`lib/Epub/RubbishHtmlParser/RubbishHtmlParser.cpp:419`（block 越界 return 0）、`:440`（没找到 return 0）；`EpubReader.cpp:416-424`（`if(new_page>=0)` 恒真）。
机制：注释/接口约定“未找到返回 -1”，实现却返回 0。`restore_by_anchor` 判 `>=0` 总成立 → 字体/排版变更锚点失配时**静默跳到第 0 页**，丢失阅读位置。
修法：未找到返回 -1；restore 判 `>=0` 才赋值，否则保持原页并告警。

### P1-8　坏书 / 缺 fs → RT_ASSERT(0) 重启
文件：`lib/Epub/EpubList/Epub.cpp:238-240`（container.xml 缺失/损坏 → 延时 10s + `RT_ASSERT(0)`）；`EpubList.cpp:113-116`（opendir("/") 失败 → assert）；`Epub.cpp:95`（`m_title=title->GetText()` 可能 null）、`:203`（navLabel/text 链无 null 检查）。
机制：`FilesTab::openEpub` 对任意 .epub 调 `epub.load()`，损坏书直接 assert → 整机重启；畸形 OPF/NCX 空指针崩溃。
修法：load 失败返回 false 由上层提示“无法打开”，去掉 assert；GetText/FirstChildElement 全链判空。

### P1-9　I2C3 无锁共享（AW9523B@lcd_task vs LM3630A@main）
文件：`sf32-oed-epd_bc601/bc601_epd_power.c:617-669`（`mm_wr/mm_rd` 无锁）、`:183-195`（`aw9523b_write_pin` 走 I2C3）、`:339-375`（`bl_ch_set` 走 I2C3）；`src/ui/ui_app.cpp:233-234`（flush 后 `ui_backlight_reassert`）。
机制：`flush_display` 异步提交后立即返回，主线程紧接着 `ui_backlight_reassert→bl_ch_set`（I2C3 读改写 LM3630A），而 lcd_task 正在 `LCD_WriteMultiplePixels→oedtps_*_enable→aw9523b_write_pin`（I2C3 读改写 AW9523B）。**两线程并发裸操同一 I2C3 控制器**（`tp_lock` 只护 I2C1 触摸）→ 事务交错、AW 端口读改写丢位 → EPD 电源轨错乱/前光闪烁。每次刷屏都可能命中。
修法：I2C3 所有 `mm_wr/mm_rd` 加统一互斥锁（与 `tp_lock` 同理）；或前光 reassert 延到扫描完成回调后。

### P1-10　EpubList::load strncpy 无 null 终止
文件：`lib/Epub/EpubList/EpubList.cpp:76-77`（`strncpy(path,...,MAX_PATH_SIZE)` / `strncpy(title,...,MAX_TITLE_SIZE)`，n=数组全长）。
机制：源串 ≥256/≥100 时不补 `\0`，path/title 非终止 → 后续 strcmp/strlen 读越界到相邻字段。新 UI `FilesTab::openEpub` 用 `MAX-1` 是对的，此处不一致。
修法：`strncpy(dst,src,MAX-1); dst[MAX-1]='\0';`。

### P1-11　新 UI 与 legacy 系统页状态不一致 → 触摸被门控关闭
文件：`src/main.cpp:1383-1408`（`MSG_DRAW_CHARGE/LOW_POWER/WELCOME` 走 legacy `draw_*_page` 设 `ui_state`，但 `g_ui` 栈不变）、`:1095-1097`（drain `allow` 排除 CHARGING/LOW_POWER）。
机制：低电/充电时 legacy 页覆盖屏幕并置 `ui_state=CHARGING_PAGE`，而新 UI 栈仍是 RootPage；触摸 `allow=false` 被忽略，实体键 `handleKey` 对 Root 返回 IGNORED → 卡在系统页直到电量状态变化。`ui_state` 与页面栈两套状态机不同步。
修法：系统页也纳入页面栈（或统一用 `g_ui` 栈顶判断门控），唤醒/恢复时同步 `ui_state`。

### P1-12　EpubReader::load() 返回值取反
文件：`lib/Epub/EpubList/EpubReader.cpp:127-131`（`if(epub->load()) return false;` 成功反返 false，失败落到 `return true`）。
机制：`Epub::load` 成功返 true，此处取反。当前调用方多忽略返回值故未爆雷，但是地雷：任何依赖 `reader->load()` 判成功的逻辑都会反。
修法：`return epub->load();`（并处理失败）。

---

## P2 — 体验 / 可靠性

### P2-1　空闲超时 int 溢出
文件：`src/main.cpp:1285`（`60*1000*screen_get_timeout_shutdown_minutes()`）、`:1242`；`src/ui/ui_settings.cpp:48-60`（timeout_min 只 clamp ≥0，无上界）。
机制：`timeout_min` 来自可被 PC 改写的 `/ui.cfg`，>35791 时 `60*1000*minutes` 超 32bit int → 溢出 → 立即休眠或永不休眠。
修法：用 `rt_tick_t`/64bit 计算，或 clamp timeout_min ≤ 1440。

### P2-2　配置文件高频写 → FAT 磨损 + 延迟
文件：`src/ui/page_reader.cpp:164-167`（每次翻页 `afterTurn→save_reading_progress` 全量重写 progress.cfg）；`src/reading_settings.cpp:141/538-547`（每步进 tap `commit→save`）；`src/epub_screen.cpp:33/43`（每刷新模式 tap 写 refresh.cfg）。
机制：每翻一页/每点一次步进都 `O_TRUNC` 全量写小文件，dhara 写放大 + FAT 元数据更新，4MB 内部 fs 磨损与卡顿。legacy 路径有 `sv_idx/sv_sec/sv_page` 变化检测，新 UI 没有。
修法：进度仅在章节/页号变化时写（移植 legacy 检测）；设置类合并 debounce（退出页时一次性落盘）。

### P2-3　ui_queue 溢出丢触摸唤醒 + 超时不 drain
文件：`src/main.cpp:1318-1319`（recv 500ms 超时）、`:1597-1612`（超时分支不 drain 触摸）、`:1086-1134`（仅收到 `UI_TOUCH_EVENT` 才 drain）；`SF32_TouchControls.cpp:94`（每事件 `on_action` 发 1 字节到 32 槽 ui_queue）。
机制：主循环忙（长 tick/封面提取）时 ui_queue（32 槽）积满，`rt_mq_send(UI_TOUCH_EVENT)` 失败被丢；触摸事件虽在 ui_touch_queue（64 槽），但主循环 500ms 超时分支**不 drain**，要等下一条 ui_queue 消息才处理 → 触摸延迟/“按了没反应”。
修法：超时分支也 `ui_drain_touch_queue(true)`；或触摸唤醒用独立信号量/事件标志，不占 ui_queue 槽。

### P2-4　overlay 灰阶强制 GC16，request_partial 失效
文件：`lib/Epub/EpubList/EpubReader.cpp:283-284`（overlay 时 `request_partial`）、`:442`（`fill_rect(...,240)`）、`:528/562`（`draw_rect(...,80)`）；`EpdiyFrameBufferRenderer.h:100-106/178-188`（灰阶置 `needs_gray_flush`→flush 强制 `request_full`）。
机制：跳页覆盖层用灰 240 背景 + 灰 80 边框 → `needs_gray_flush=true` → `flush_display` 强制 GC16 全刷，`request_partial` 被覆盖。覆盖层本应快刷却每次整屏闪。
修法：覆盖层改纯黑白（背景白/网点抖动，边框黑），与快速波形兼容。

### P2-5　render_page 残留 needs_gray_flush → 多余白屏闪
文件：`lib/Epub/RubbishHtmlParser/RubbishHtmlParser.cpp:318-321`（`clear_screen(); if(has_gray()) flush_display();`）。
机制：上一次 flush 被推迟（扫描忙）时 `needs_gray_flush` 残留 true，本次 render_page 先清屏成白再 flush → 提交一帧白屏 GC16，随后才画内容 → 多余白闪 + 浪费一次扫描。
修法：清屏后不要立即 flush；把灰阶判定留到内容画完的统一 flush。

### P2-6　ImageBlock 每次 render 重读 zip（无图片缓存）
文件：`lib/Epub/RubbishHtmlParser/blocks/ImageBlock.h:34`（layout 读一次）、`:51`（render 又读一次）。
机制：图片在 layout 与每次 render 都 `get_item_contents` 重新解压，无缓存；含图页每次重绘都重读 zip，IO 成本高。
修法：解码后缓存缩略/位图（受 PSRAM 预算约束），或至少 layout 缓存尺寸+渲染缓存解码结果。

### P2-7　封面提取同步阻塞主线程 draw
文件：`src/ui/ui_covers.cpp:79-133`（extract 在 `ui_cover_blit`→LibraryTab::draw 中同步执行：开 zip、读整图、JPEG/PNG 解码）。
机制：书架首绘 6 本书封面逐个同步解码，主线程阻塞数百 ms~秒级，期间触摸/按键无响应。
修法：封面提取放后台线程（带完成标志），draw 先画占位，提取完 markDirty 补绘。

### P2-8　QuickPanel 抖动遮罩 + 滑条拖动每帧全重绘
文件：`src/ui/overlay_quick.cpp:106`（`ui_dither_mask` 全屏下半 ~45k `draw_pixel`）、`:183-187`（dragMove→applySlider）；`ui_app.cpp:261-268`（dragMove 置 dirty→tick 全栈重绘+flush）。
机制：快捷面板非 opaque，每次滑条 MOVE 都重绘底层阅读页/书架 + 45k 点遮罩 + 一次 EPD 局刷，拖动卡顿。
修法：遮罩预渲染成位图一次性 blit；拖动时节流 flush（如 ≥80ms 或 UP 才刷），或面板设 opaque 跳过底层重绘。

### P2-9　FilesTab 截断（条目数 / 路径）
文件：`src/ui/page_root.cpp:710/758-761`（`MAX_ENTRIES=64` 静默 break）、`:793-807`（`enterDir` `next[160]` vs `m_path[128]`，长名深目录 snprintf 截断）。
机制：>64 条目目录只显示前 64 无提示；深路径+长文件名被截断后 rescan 打开错误目录。
修法：条目满时显示“还有 N 项”；路径缓冲统一 ≥256 并校验截断。

### P2-10　大字号下行溢出压底栏
文件：`src/ui/page_root.cpp:311-317`（LibraryTab `row_h` 下限 44，`m_rows` 下限 3）、`:903-905`（SettingsTab `row_h=avail/9`，avail 可能负）。
机制：阅读字号调大→`lh` 大→`list_h/needed` 小，但 `m_rows≥3`、`row_h≥44` 强制 → 3×44 可能 > list_h，行控件压到 NAV_Y 以下与底栏重叠（底栏后注册命中优先，被压行不可点）。
修法：按可用高度动态减行数，溢出时滚动而非硬塞。

### P2-11　mm_wait_te 忙等无 yield
文件：`sf32-oed-epd_bc601/bc601_epd_power.c:600-615`（`while(n-->0)` 10 万次裸 spin）。
机制：I2C 总线被拉低卡死时每次 `mm_wr/mm_rd` 空转 ~ms 级，lcd_task 刷新 stall / 主线程前光 stall，无超时让出。
修法：spin 中插 `rt_thread_yield`/短延时，超时返回错误并复位总线。

### P2-12　面板温度仅开机读一次 → 波形温漂
文件：`sf32-oed-epd_bc601/bc601_epd_power.c:530-551`（`oedtps_init` 读 temp）；`src/boards/display_dbi/epd_display.c:631-637`（每次刷新用 `epd_panel_temperature` 选波形）。
机制：温度只在 FP9931 init（开机/idle-off）读一次，长时间阅读机身升温后波形温区不更新 → 残影/刷新不全。
修法：周期（如每 N 次刷新或每分钟）重读温度，或刷新前按需读。

### P2-13　g_epd_power_on 从不置 1 → power_down 空操作
文件：`src/boards/display_dbi/epd_display.c:143-152`（`static int g_epd_power_on;` 全 src 无 `=1`）。
机制：`epd_display_power_down()` 的 `if(g_epd_power_on)` 恒假 → 空闲“下电”实际什么都不做（靠每次刷新末尾的 disable 兜底）。死代码 + 语义误导。
修法：刷新上电后置 1，或删除该标志统一用每刷上下电模型。

### P2-14　dehydrate/hydrate "/fs" 路径可能不存在
文件：`lib/Epub/Renderer/EpdiyFrameBufferRenderer.h:219/242`（`fopen("/fs/front_buffer.z")`）；挂载点是 `/` 与 `/sdcard`（`SF32Paper.cpp:271-290`），src 无 `mkdir("/fs")`。
机制：若 FAT 镜像无 `fs` 目录，dehydrate 写失败、hydrate 读失败 → 深睡唤醒无法恢复画面（静默回退全刷）。需确认镜像是否含 `/fs`。
修法：改用确定存在的根路径（如 `/front_buffer.z`）或启动时 `mkdir("/fs")` 并校验。

### P2-15　gt967 校验和错误先清状态后校验 → 丢 UP / 假点击
文件：`src/boards/touch/gt967/gt967.c:160-169`（先 `write32(...,&zero,1)` 清状态，再判 `d>1` 丢弃）。
机制：校验失败的报文已被清状态，若该报文恰是 UP（点数 0），`s_down` 留 true → 下次按下不产生 DOWN（合并器 `s_pressed` 仍 true）→ 整次点击丢失或 >400ms 后补发假 TAP。
修法：校验通过后再清状态；或校验失败时不清、重读。

### P2-16　force_full_next 可能被上一次扫描消费 → 全刷作用于旧帧
文件：`src/boards/display_dbi/epd_display.c:122-140/639-645`（标志在 `LCD_WriteMultiplePixels` 开头消费）；`SF32PaperRenderer.h:104-121`（submit 失败置 rescan_pending）。
机制：request_full 置标志后若 submit 失败（扫描忙），已排队的上一次扫描可能先消费该标志 → 对旧快照做 GC16，poll_rescan 补交新帧时已无 full 请求 → 新帧走局刷，闪了旧内容。
修法：把刷新模式请求绑定到具体快照（随 submit 传参），而非全局标志。

---

## P3 — 优化空间

### P3-1　每 loop 多次冗余 ADC 读
`src/boards/battery/ADCBattery.cpp:116-121`（`get_percentage` 每次 `get_voltage`→`rt_adc_read`）；主循环 + `ui_core.cpp:464` 多次调用。建议每 loop 采样一次缓存。

### P3-2　epd_write_string 每次 rt_strdup
`lib/epdiy/font_ft.c:478`（每次 draw_text 都 strdup/free）。UI 每帧数百次 → SRAM heap 抖动。建议无换行时走免拷贝快路径。

### P3-3　draw_clipped O(n²) 测宽
`src/ui/page_root.cpp:111/146`（逐字增长串反复 `get_text_width`）。长书名 ×7 行 → 数千次字形遍历。建议增量累加 advance 而非整串重测。

### P3-4　draw_text_box substr 分配
`lib/Epub/Renderer/Renderer.cpp:75-83`（每轮 `text.substr` 建临时 string）。建议用指针+长度免分配测宽。

### P3-5　glyph 尺寸 uint8 截断
`lib/epdiy/font_ft.c:318-319`（width/height/advance_x 存 uint8，>255 截断；bitmap 按原 w 分配 → 大字号行偏移错）。当前字号 ≤48 安全，自定义大字号会花。建议 width/height 用 uint16。

### P3-6　RTC 只查一次 + 时区硬编码
`src/ui/ui_core.cpp:403-426`（`rtc_looked` 一次性 find；`+8*3600` 硬编码东八区）。RTC 后注册则永远找不到；非东八区时间错。建议周期重试 find，时区可配。

### P3-7　UTF-8 仅验首字节
`src/ui/page_root.cpp:102-108`、`ui_core.cpp:209-219`（只按首字节定 len，memcpy 不验后续字节；标题被 MAX_TITLE_SIZE 截断在半序列时读到 NUL 后栈垃圾）。建议校验后续字节 0x80 掩码，遇非法即停。

### P3-8　ui_text_tracked 逐字 draw
`src/ui/ui_core.cpp:200-225`（眉题逐字符 `ui_text`+`get_text_width`）。小串可接受，但可合并为一次带字距绘制。

---

## Top-10 行动清单（按收益/成本排序）

1. **【P0-1】修 elmblk0 缓冲别名**：给 MSC 反弹缓冲独立分配（≠ dhara `page_buffer`），或按页聚合后单次写。收益：杜绝 PC 拷书坏库；成本：低（~30 行）。**最高优先。**
2. **【P0-2】字体缓存加锁 + 清缓存前停排版**：`cache_clear/cmap_clear/recalc_metrics` 纳入 `g_ft_mutex`；工具栏先 rebuild（停线程）再 commit。收益：消除调字号/字重时 UAF 崩溃；成本：中。
3. **【P0-3】stop_layout_thread 改可靠等待**：线程退出信号量 + 创建即 running，超时绝不 delete parser。收益：消除切章/退阅读 UAF；成本：中。
4. **【P0-4】USB 卸载前强制停排版并确认**：替代 2s 盲等；退出复位 `is_loaded`。收益：消除插 USB 坏盘；成本：低（依赖 #3）。
5. **【P1-2】EpubList::load 边界**：写前 `>=MAX` 判 + break 用 `>=`。收益：消除 20 本+SD 追加越界；成本：极低（2 行）。
6. **【P1-9】I2C3 统一互斥锁**：AW9523B 与 LM3630A 的 `mm_wr/mm_rd` 加锁。收益：消除每刷前光/电源轨竞态；成本：低。
7. **【P1-3/4】USB 退出复位 is_loaded + 封面失效**：`onStorageExit` 清 `is_loaded` 与封面缓存。收益：PC 增删书后书架/封面正确；成本：低。
8. **【P1-5/6/7】阅读位置三处边界**：next 章节上界、prev 书首不下溢、anchor 未找到返 -1。收益：杜绝进度错乱/丢位置；成本：低。
9. **【P2-2】进度/设置落盘 debounce**：页号变化才写 progress，设置退出才写。收益：显著降 FAT 磨损与翻页延迟；成本：低。
10. **【P1-1 + P2-7】helper 线程安全 + 封面后台提取**：helper 局部化/加锁，封面提取移后台。收益：消除含图书籍并发崩溃 + 书架首绘卡顿；成本：中。

---

### 附：已确认安全 / 非问题（避免误修）
- 字形缓存 **有** 3MB LRU eviction（`font_ft.c:103-108`），非无限泄漏；问题在 P0-2 的无锁清缓存。
- `dhara_nand_copy` 用独立 `rt_malloc` 缓冲（`nand.c:714`），GC 拷贝本身不踩 `page_buf`；P0-1 的根源是 `push_meta` 与 `cached` 跳过重读。
- `TextBlock::spans` 是 `vector<const char*>` 指向独立堆数组，`shrink_to_fit` 不失效 `words_start`（无 SSO 悬垂）。
- `jpeg_helper/png_helper` 是 renderer 缓存单例（非每次 new），无泄漏；问题在 P1-1 跨线程共享。
- 触摸合并器 DOWN/MOVE/UP 门控与 `sizeof(UIAction)=1` 收发一致（`main.cpp:1314-1319` 注释正确），历史 -241 坑已修。
---

## 修复记录（2026-12-05，按必修清单实施）

构建验证：`scons --board=sf32-oed-epd_bc601 --board_search_path=.. --no-sf-pkg`（-j4，-j8 时 32 位 cc1plus 宿主内存不足）→ `scons: done building targets.`，main.elf 生成成功。未烧录（按任务约束），真机行为待验证。

### P0-2　字体缓存无锁清 + glyph UAF
- 改法：① `cache_clear/cmap_cache_clear/recalc_metrics` 及 face 销毁/重建全部纳入 `g_ft_mutex`（init/init_from_file/deinit/set_size/set_bold/cache_clear）；`preheat_stop` 保持在取锁前（防死锁）。② `rasterize_glyph` 契约改为**成功返回时仍持锁**，`draw_char/get_char_bounds/epd_get_glyph/preheat/预热线程/debug_glyph` 用完字形后释放——字形使用全程持锁，cache_clear/LRU 逐出无法释放正在使用的 glyph。取锁后复查 `g_font_valid/g_ft_face`。③ 工具栏 relayout 与设置页三处 commit 前先 `quiesceLayout()/ui_reader_quiesce()` 停排版线程再 commit。④ 附带：preheat_async 创建即置 running，消除启动窗口。
- 文件：`lib/epdiy/font_ft.c`、`src/ui/overlay_reader_toolbar.cpp`、`src/ui/page_reading_settings.cpp`、`src/ui/page_reader.cpp/h`
- 验证：构建绿；静态核对全部 rasterize_glyph 调用点取/放锁配对、所有 cache_clear 调用点持锁、preheat_stop 均在锁外。

### P0-3　stop_layout_thread 可靠等待
- 改法：新增退出信号量 `m_layout_exit_sem`（构造创建/析构删除）；线程退出前 `running=0` + release（最后一次访问 this）；`start` 在 `rt_thread_startup` 前置 `running=1`（创建即 running）；`stop` 置 stop 后**无限等待**信号量并循环核对 running（消费迟到的旧 release 后继续等新线程），绝无超时后继续 delete parser 的路径；信号量创建失败兜底为无限轮询 running。新增 public `quiesce_layout()`（停排版+停预热）。
- 文件：`lib/Epub/EpubList/EpubReader.h/.cpp`
- 验证：构建绿；静态核对所有 `delete parser` 路径均先经 stop；启动/自然结束/连续 start-stop 三种时序推演无 UAF 窗口。

### P0-4　USB 卸载前强制停排版
- 改法：USB 进入守卫删除 40×50ms 盲等，改为 `ui_reader_quiesce()`（阻塞确认排版线程退出）+ `epd_font_ft_preheat_stop()` + `ui_reader_persist()` 后才 `dfs_unmount("/")`。退出重挂载后复位 `epub_list_state.is_loaded=false`。
- 文件：`src/main.cpp`、`src/ui/page_reader.cpp/h`（新增 `ui_reader_quiesce`）
- 验证：构建绿；USB 模式期间主循环不 tick，排版线程已确认退出，无 dfs 并发访问。

### P1-2（附带 P1-10）　EpubList::load 越界 / strncpy 无终止
- 改法：写入前判 `num_epubs >= MAX_EPUB_LIST_SIZE` 即 break（并 delete epub 防泄漏）；path/title 改 `strncpy(MAX-1)` + 显式补 `'\0'`。
- 文件：`lib/Epub/EpubList/EpubList.cpp`
- 验证：构建绿；根目录满 20 本后追加 /sdcard 不再写 epub_list[20]。

### P1-3/4　USB 退出书架不刷新 / 封面错位
- 改法：`RootPage::onStorageExit` 置 `epub_list_state.is_loaded=false` + `ui_covers_invalidate()`；ui_covers 新增 invalidate 接口：清全部 64 槽 tried/ok 并 `epub_mem_free` 缩略图。
- 文件：`src/ui/page_root.cpp`、`src/ui/ui_covers.cpp/h`、`src/main.cpp`
- 验证：构建绿；ensureLoaded 内层 is_loaded 判断失效后会重扫两根目录。

### P1-5/6/7　阅读位置三处边界
- 改法：next() 章节切换前判 `current_section+1 >= spine_count` 则钳回末页并 return（不越界++、不落盘非法章节）；prev() 书首（第0章第0页）直接 return（uint16 不下溢 65535）；`find_page_by_anchor` 两处未找到改返 -1（restore_by_anchor 原有 `>=0` 分支即保持原页+告警）。
- 文件：`lib/Epub/EpubList/EpubReader.cpp`、`lib/Epub/RubbishHtmlParser/RubbishHtmlParser.cpp`
- 验证：构建绿；书末/书首/锚点失配三路径推演不再产生坏进度值。

### P1-9　I2C3 互斥
- 改法：新增 `i2c3_lock`（mm_init(i2c3)/bc601_frontlight_init 双入口 ensure，调度器临界区内创建防竞态）；`mm_wr/mm_rd` 对 `hwp_i2c3` 事务级持锁（I2C1/FP9931 路径不受影响）；`aw9523b_write_pin` 与 `bl_ch_set` 的 ctrl **读改写整体持锁**（RT-Thread mutex 可重入，嵌套安全），前光初始化序列整体持锁。
- 文件：`sf32-oed-epd_bc601/bc601_epd_power.c`
- 验证：构建绿；lcd_task AW 电源时序与主线程 LM3630A reassert 不再交错，端口 RMW 不丢位。

### P2-2　进度落盘 debounce
- 改法：`PageReader::afterTurn` 增加 sv_idx/sv_sec/sv_page 快照（移植 legacy 检测），仅书号/章节/页号实际变化才 `save_reading_progress()`；leave/USB/休眠的强制落盘路径不受限。
- 文件：`src/ui/page_reader.cpp/h`
- 验证：构建绿；书末连按 next（位置不变）不再每按一次全量重写 progress.cfg。

### 遗留（本轮未修，按必修清单范围）
- P0-1 主线程已修（dfs_elm.c 独立反弹缓冲，禁改区，本轮未触碰）。
- P1-1 helper 跨线程单例、P1-8 坏书 RT_ASSERT、P1-11 系统页双状态机、P1-12 load() 返回值取反、P2 其余项与 P3 全部：未在本轮必修清单内，保持原状。
- 全部修复仅静态验证 + 构建绿，未上真机（任务禁止烧录）；建议真机回归：大章节排版中调字号/字重、排版中插拔 USB、书末/书首翻页、20 本+SD 追加、刷屏时前光调节。
