# 官方固件 UI 改造、自定义字体与 EPD 刷新策略

> 记录时间：2026-12-12
> 基准：BC-601 官方固件 v2.4.1（ZH_CN）

> 说明：本文是早期对官方固件（BC-601 原厂版本）做过的研究与教训汇总；涉及的官方镜像、分析脚本不随仓库分发，仅记录结论。

本文记录 2026-12-12 在真机上完成并验证的三项改造（设置单页、快捷面板、TF 自定义字体），以及官方刷新策略/波形 CSV 的逆向结论。所有偏移与字节都已在本机对清洁 dump 校验，并在设备上实测。

---

## 一、官方 UI 架构速览

### 1.1 EPUI 页面容器

官方 UI 页面是 `.epui` 二进制资源，位于
`/dyn/dynamic_app/app/main/external/epdui/<locale>/<page_id>.epui`。
**页面 id 就是文件名**；页面内部名字放在**字符串表第 0 项**（官方所有页面都如此）。

32 字节头（小端）：

| 偏移 | 类型 | 含义 |
|---|---|---|
| 0 | char[4] | `"EPUI"` |
| 4 | u16 | version（1..10） |
| 6 | u16 | 保留 |
| 8 | u32 | payload_len |
| 12 | u32 | str_off，必须等于 32+payload_len |
| 16 | u32 | str_len |
| 20 | u8 | ext_a（页级开关 A） |
| 21 | u8 | ext_b（节点 gate） |
| 22 | 10B | 保留 |

Payload 顺序：`kind u8, flag u8, name_idx u32(非对齐), d34e(top), data 列表, list2 列表, root node, sections, actions`。
节点固定头 16 B：`type u8, A u32, B u8, s1 u32, s2 u32, has_extra u8, has_sub u8`，随后可选 `d196`/两个 `d168`、通用子表、gate、按 type 的 body。
字符串引用全部是**表内字节偏移**。类型 41=容器/布局，42=列表，11=文本，12=图片，33=按钮，32/13/31 等见 `tools/official_ui/epui_format.md`。

对官方 95 个页面样本做解析→重新序列化逐字节一致（含 toolbar v3、reader_settings v10）。

### 1.2 页面发现与切换

- `APP.INI` **没有** `page_list`；引擎启动时自动扫描 locale 目录的 `*.epui`
  （日志 `__epdui: page scan discovered N pages from ...`，`[CHK3b] auto-discovered`）。
  新增一个 `.epui` 文件即可多一个页面 id（实测 22→23）。
- 页面切换有两条路径，**可靠性不同**：
  1. **页面行点击**（EPUI 节点动作，如设置页的 `cp pid=settings_storage_mng`）→ 由页面动作分发器处理，**能正确构建页面**。
  2. **工具栏/状态栏点击**（`epdui_toolbar_try_handle_click`）→ 本固件会把工具栏上的 `cp pid` 当成“启动动态应用”
     （日志 `dyn_app: [settings] not installed`，界面提示“应用未安装”），或者切换后不构建页面（白屏）。
     **不要在工具栏容器上加 `cp pid` 期望切页**。官方工具栏上原本的 `cp pid=settings_lcd_light` 等图标动作在本版本也因 NVM 隐藏，不可作为参考。
- 结论：需要可靠入口时，**在某个 EPUI 页面上加一行/一个按钮**，用 `cp pid=...`。

### 1.3 动作词汇（官方页面实测汇总）

节点子表 `<name>` + `(key,value)` 对，常见三类：

- `cp`：`pid=<page_id>`、`pid=go_back`
- `cbc`：`t=<action> v=<arg>`，实测动作名：
  `app, bluetooth, lcdlight, front_light_mode, font, fontSize, input_val, set_lang, char_filter, linespace, margin, set_shutdown_time, set_sleep_shutdown, time, timezone, storage, nopage, refresh_wallpapers, set_wallpaper, del_book, import_books, ...`
  `app` 的 v：`reboot, shutdown, full_fresh, factory_reset, clear_all_cache, change_language, local_ota_update, check_new_version, sync_apps, re_statistics`
  `bluetooth` v=0/1；`lcdlight` v=±2；`front_light_mode` v=0/1。
- `cpd`：`p=<nvm_key> v=<value>`，点击时写 NVM（也用于按钮选中样式，如 `nvm_refresh_model1_button_style_code=heavy`）。

引擎能力：容器/文本/图片/按钮/二维码（`bc_epdui_lvgl_obj_create` 等），**没有 slider/bar/switch**；圆角来自样式 `rd`（`heavy`/`heavy_disabled` 有 rd=10）。这是“拖动滑条”无法在 EPUI 内实现的根因。

---

## 二、把设置合并成一页 + 快捷面板

### 2.1 设置单页

- 官方把设置拆成 `settings.epui`（6 行 + 页码 1/2）与 `settings_page_2.epui`（4 行 + 页码 2/2），底部是 `prePage/nextPage` 翻页。
- 合并做法（`build_merged_settings.py`）：
  1. 以 `settings.epui`（v6）为底；
  2. 把 `settings_page_2.epui` 的字符串表**整体追加**到表尾，delta=len(table1)，把 page2 子树的全部字符串偏移（节点 s1/s2、body 的 str*、children 的 str_idx 与 pairs、side/d34e 的 stridx/s1/s2、actions）统一 +delta；
  3. 复制 page2 的 4 个内容行（去掉 spacer 与页码行），插入 page1 的 spacer 之前；删除 page1 的页码行；
  4. 节点 id 重编号（+0x1000）避免冲突；
  5. actions 合并（同名 key 保留 page1 的值，新增 `nvm_epd_model/nvm_epd_sleep_txt/nvm_epd_shutdown_txt/nvm_bt_name`）。
- 产物 `settings.epui` 9,476 B，结构/往返/偏移/id 校验通过。
- 最终版再在**顶部加一行“快捷面板”**（`build_settings_panel_row.py`）：克隆“存储管理”行，标签改为“快捷面板”，按钮动作为 `cp pid=quick_panel`；产物 9,749 B。这样既保留存储管理，又提供面板入口。

### 2.2 快捷面板页

- 模板用官方 `settings_lcd_light.epui`（v10，前光/亮度页）：
  - 行 1 克隆“前光”行：标签 + 两个 type 33 按钮（动作 `cbc t=front_light_mode v=0/1`，样式 key `nvm_reader_front_light_0/1`）；
  - 行 2 保留“亮度”行：`-` / 进度条 / `+`（`cbc t=lcdlight v=-2/+2`）；
  - 行 3 克隆前光行做**蓝牙**：`cbc t=bluetooth v=1/0` + `cpd` 写 `nvm_bt_enabled` 与 on/off 样式 key；
  - 行 4 克隆前光行做**快捷**：5 个 type 33 按钮：
    `全刷 = cbc t=app v=full_fresh`、`设置 = cp pid=settings`、`重启 = cbc t=app v=reboot`、`关机 = cbc t=app v=shutdown`、`返回 = cp pid=go_back`。
- 克隆要点（`build_quick_panel.py`）：
  - 字符串偏移不变，只追加新串；
  - 改 `children` 时必须同步 `child_count`（否则序列化与解析错位，表现为校验失败）；
  - 改行内节点数时同步 `node_count`；
  - 节点 id 重编号（+0x1000/+0x2000/+0x3000）；
  - **页面名写进字符串表第 0 项（覆盖原 19 字节槽）并把 `name_idx` 置 0**；官方约定如此，之前的“追加名字 + name_idx≠0”会导致页面不渲染。
- 产物 `quick_panel.epui` 4,325–4,337 B，结构/往返/偏移/id 校验通过；实测从设置行打开、显示与控制正常。

### 2.3 面板入口的真实限制

- 状态栏点击（工具栏容器加 `cp pid=quick_panel`）在这版固件**不可用**：
  - 在设置页：点击会走工具栏动作分发，进入 `switch_to_page`，但页面构建被跳过 → **白屏**；
  - 换成官方页 id 也一样，甚至触发“启动动态应用” → “应用未安装”。
- 可靠入口：**设置页第一行“快捷面板”**（页面动作路径，已验证）。
- 若一定要“状态栏手势”，需要改工具栏点击处理（引擎 `epdui_toolbar_try_handle_click` / MAIN.SO 的分发），属于后续工作。

---

## 三、阅读设置里的自定义字体（从 TF 选 TTF）

### 3.1 官方字体链

- 内置：`/fonts/`（`_tiny55_full.ttf` 8,479,864 B、`canger_heiti_W05.ttf` 7,454,196 B、`AlimamaDongFangDaKai-Regular.ttf` 5,223,260 B），编译期注册表 `lvsf_ft_reg_*`。
- 外部：`/sd0/.geeview/fonts/`（`lang_font.ini` 的 `FONT_DIR_OUTSIDE`），正文路径走 NVM `font_path`（结构 +0x10），字号 +9。
- `lvsf_font_load_ex(path)` 可接受任意 `.ttf` 路径；`font_add_ex` 只登记路径与元数据，不整文件读入。
- `reader_font_path_main @0x53058` 是一个**未被调用的死代码**文件浏览器：过滤 `.ttf`，选中回调 `@0x52f0a` 原本**只把路径写进内存 NVM 结构**，既加载也不落盘。

### 3.2 对 MAIN.SO 的补丁（概要）

原厂动态应用 `MAIN.SO` 里阅读设置只列了内置字体，第三项“用户字体”的文件浏览器入口是一段死代码。
补丁共五处（约 56 字节）：把第三项指向文件浏览器函数、强制走默认目录分支、默认目录改为卡上
`/sd0/fonts/`、外部字体注册字号与阅读设置一致、选中回调真正应用字体并持久化。具体偏移与
原字节校验由内部脚本完成，脚本不随仓库分发；补丁方式仅作参考。

### 3.3 崩溃根因与修复（重要）

首次上机切换字体时，`reader_font_apply_from_setting → reader_font_deinit → reader_font_restore_ui_default → font_reset("_tiny55_full")` 触发
**MemManage DACCVIOL，MMAR=0xC**（空字体指针 +0xC），gui_thread 卡死。
根因：设备内部 `/fonts/_tiny55_full.ttf` 被损坏成 **0 字节**（启动日志一直报 `font_reset(_tiny55_full) can't found!!!`），`font_reset` 取不到字体仍解引用。

修复：用卡上的原厂副本恢复：
```
msh> cp /sd0/tiny55_orig.ttf /fonts/_tiny55_full.ttf     # 8,479,864 B
```
重启后字体切换不再崩溃。**这是官方固件的一个隐藏缺陷**：默认字体文件一旦缺失/损坏，任何“回退默认字体”的路径都可能空指针。

### 3.4 运行时内存限制与字体子集化

- 主堆 `heap`：800,200 B；切换字体时 `avail` 仅 **130–160 KB**（峰值用到 750 KB）；另有 `ft_memheap` 1 MB、`psram_memheap` 2.67 MB。
- 实测 `PingFang.ttf`（1.5 MB）切换成功并立即生效；更大的字体（3.6–31 MB）在运行时加载失败或极慢。
  内置 5–8 MB 字体是**开机时**加载的，此时堆空间充足，不能作为运行时可用的依据。
- 方案：把常用字体**子集化**到 1–1.5 MB（常用 3500 汉字 + 拉丁/标点 + 当前书用字）。用 fonttools 的子集工具，例如：
  ```bash
  pyftsubset 字体.ttf --output-file=子集.ttf \
    --unicodes=U+0020-007E,U+3000-303F,U+FF00-FFEF,U+4E00-9FFF \
    --no-hinting --desubroutinize
  ```
  然后把子集 TTF 放进 `/sd0/fonts/`，按同样方式选择。

### 3.5 验证与回滚

1. 阅读设置 → 字体 → 第三项 → 文件浏览器默认在 `/sd0/fonts/`；
2. 选小字体（PingFang）→ 返回 → 正文立即变化；重启后仍生效（NVM 已保存）；
3. 回滚：`/sd0/bak_ui/main.so`（原厂）覆盖 `/dyn/dynamic_app/app/installer/main.so` 后重启；
4. 若字体切换卡死：长按电源键 8 秒强制关机；启动后把字体选回默认。

---

## 四、官方刷新策略与波形 CSV（与第三方测试固件对比）

要点（2026-12-12 对比，此后第三方测试固件刷新策略已有较大调整，见 `docs/13`）：

### 4.1 波形

- 官方运行时是 **CSV 波形模式**（`WAVEFORM_FILE_LOAD_MODE=2`，`DEFAULT_WAVEFORM_FRAME_COUNT=32`），
  波形文件在 `/epdui/epdui_config/waveform/`（如 `epd_waveform.csv`、`epd_waveform_partial32.csv`，日志 `frames=32 bytes=8192`）。
- 波形选择：`epd_wave_table_get_frames @0x1008f6b0` 按温度精确匹配
  **12→partial12、24→partial24、45→partial45、其他→partial32**；`epd_wave_table_fill_lut @0x1008f650` 填 LUT；槽名表 `0x1027259c`。
- 官方 CSV 的 0→15 净驱动为 **+15 个推白脉冲**；第三方测试固件内置 30 帧旧表只有 +10，差异集中在 16/256 个 new=15 转移（每个少 1–5 个脉冲）——这是清晰度/残影差异的首因。

### 4.2 刷新路径

- 顶层 `LCD_WriteMultiplePixels @0x200414e8`；`mixed_gray_to_epic_out @0x10193374` 逐行灰度转换；`epd_load_and_send_pic @0x1008f2e4` 发送；`yzc085_use_full_refresh @0x10232af4` 判断全刷；日志 `23LCD_WriteMultiplePixels ColorMode=2`。
- UI 渲染：LVGL + **EPIC GPU 渲染任务**（`drv_epic_render_msg_commit @0x2004fe88`、`drv_epic_init @0x2004f34c`）+ **脏矩形 flush**
  （`lcd_flush_new_api @0x20052340 → partial_done_cb @0x200544b0 → drv_lcd_fb_write_send @0x200505d8`），驱动只转换脏区。

### 4.3 与第三方测试固件的主要差异

| 维度 | 官方 | 第三方测试固件 |
|---|---|---|
| 波形 | CSV，32 帧，温度分档 | 内置 30 帧旧表（与官方 bin 逐值相同但缺 2 帧） |
| 全刷 | 单遍 32 帧 | **双 pass 2×30=60 帧**，且掩码把 old/new 弄反（`epd_display.c:708`），二次整屏闪 |
| 渲染 | LVGL + GPU + 脏矩形 flush | 无 LVGL/GPU，bool 脏标记整页重绘 + 整屏 388 KB 快照 + 整屏 30 帧扫描（约 900 ms） |
| 全刷周期 | `FULL_REFRESH_PAGE_COUNT=40` | 默认 10（界面选项 5/10/20/0） |
| 局部相位 | 末尾 2 帧零驱动 settle | 相位后移 2 帧，末尾无 settle（源码自己记录了行末残影） |

### 4.4 改造优先级（当时对第三方测试固件的结论）

1. full/partial 表换成官方 CSV full + partial32（32 帧）；
2. 删除全刷 `clear_pass` 双 pass，改单遍真实 old→new，帧数 60→32；
3. 全刷周期调大；partial 表前移 2 帧恢复末尾 settle。

（以上为 2026-12-12 时的结论；后续第三方测试固件的波形、清洁灰阶差分与水波纹翻页见 `docs/13`。）
---

## 五、部署与回滚（官方固件，msh over CH340）

### 5.1 通道与限制

- 设备调试口只有文本通道（CH340 串口，msh 的 `cat`/`echo` 不支持二进制），二进制文件要先经 USB MSD
  或读卡器拷到 TF 卡，再用 msh `cp` 拷进内部文件系统；msh `cp` 是异步的（543 KB 约 15 秒），
  要轮询 `ls` 校验目标大小。
- 长命令行会被 finsh 截断，部署脚本要分段发送。
- 改动前把原文件备份到 TF 卡（如 `/sd0/bak_ui/`），出问题覆盖回去即回滚。


