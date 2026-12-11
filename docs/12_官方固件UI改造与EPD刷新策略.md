# 官方固件 UI 改造、自定义字体与 EPD 刷新策略

> 记录时间：2026-12-12
> 基准：BC-601 官方固件 v2.4.1（ZH_CN）
> 关键文件：`MAIN.SO` 543,180 B，MD5 `2ddf1cb206d17410afb9015c6352bbe9`；`epdui_engine.so` 119,824 B，MD5 `9c73f0d52d8feac23e6a7364c0740be4`
> 工具与脚本：`tools/official_ui/`；EPD 专项对比：`tools/official_ui/EPD_official_vs_custom.md`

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

本机 `epui_tlv.py` 对 95 个官方清洁样本做 parse→serialize **逐字节一致**（含 toolbar v3、reader_settings v10）。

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

### 3.2 MAIN.SO 五处补丁（28+28 字节）

基准 `MAIN.SO` MD5 `2ddf1cb2…`（脚本带硬校验）：

| # | 偏移 | 原字节 | 新字节 | 语义 |
|---|---|---|---|---|
| 1 | 0x2a162 | `02 20 e8 e7` | `28 f0 79 ff` | 第三个字体项 → `bl reader_font_path_main`（打开 TF 文件浏览器） |
| 2 | 0x52fae | `48 b3` | `29 e0` | 强制文件浏览器走“默认目录”分支（不受当前字体路径影响） |
| 3 | 0x6a511 | `/external_sd/font/\0`(19B) | `/sd0/fonts/\0` + 7×NUL | 浏览器默认目录改为卡上真实路径 `/sd0/fonts/` |
| 4 | 0x6cd46 | u16 `20,24,36,48,60,0` | `24,28,37,45,54,0` | 外部字体注册字号与阅读设置页一致 |
| 5 | 0x52f28 | 选中回调尾部 28B | 见下 | 选中后真正应用字体、持久化并刷新正文 |

第 5 处替换后的指令序列（0x52f28..0x52f44，Thumb）：

```
mov r0, r4                                  ; 选中的路径
bl  reader_font_apply_from_setting (PLT 0x1b1fc)
movs r0, #1 ; movs r1, #0
bl  reader_nvm_write (PLT 0x1c03c)          ; 持久化到 FlashDB
bl  reader_sync_epic_letter_pool (PLT 0x1a5cc) ; 重建 EPD 字模池
bl  reader_apply_settings_refresh (0x26ed8) ; 刷新当前 TXT/EPUB 正文
nop ; b.n 0x52f44 ; nop
; 0x52f44 原样：ldmia sp!,{r3,r4,r5,lr}; b.w gui_app_goback
```

依据：官方内置字体项在 `0x28c40` 中就是按
`reader_font_apply_from_setting(path) → reader_warmup_nvm_content_font() → reader_nvm_write(1,0)`
的顺序执行，随后通用尾部再调 `reader_sync_epic_letter_pool()` 并刷新正文。

补丁脚本：`tools/official_ui/build_mainso_font.py`（含 MD5 与每处原字节硬断言、允许差异区校验）。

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
- 方案：把常用字体**子集化**到 1–1.5 MB（常用 3500 汉字 + 拉丁/标点 + 当前书用字）。本机已装 fonttools，可用：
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

## 四、官方刷新策略与波形 CSV（与自研固件对比）

完整报告见 `tools/official_ui/EPD_official_vs_custom.md`（425 行，含符号地址与源码行号）。要点：

### 4.1 波形

- 官方运行时是 **CSV 波形模式**（`WAVEFORM_FILE_LOAD_MODE=2`，`DEFAULT_WAVEFORM_FRAME_COUNT=32`），
  波形文件在 `/epdui/epdui_config/waveform/`（如 `epd_waveform.csv`、`epd_waveform_partial32.csv`，日志 `frames=32 bytes=8192`）。
- 波形选择：`epd_wave_table_get_frames @0x1008f6b0` 按温度精确匹配
  **12→partial12、24→partial24、45→partial45、其他→partial32**；`epd_wave_table_fill_lut @0x1008f650` 填 LUT；槽名表 `0x1027259c`。
- 官方 CSV 的 0→15 净驱动为 **+15 个推白脉冲**；自研内置 30 帧旧表只有 +10，差异集中在 16/256 个 new=15 转移（每个少 1–5 个脉冲）——这是清晰度/残影差异的首因。

### 4.2 刷新路径

- 顶层 `LCD_WriteMultiplePixels @0x200414e8`；`mixed_gray_to_epic_out @0x10193374` 逐行灰度转换；`epd_load_and_send_pic @0x1008f2e4` 发送；`yzc085_use_full_refresh @0x10232af4` 判断全刷；日志 `23LCD_WriteMultiplePixels ColorMode=2`。
- UI 渲染：LVGL + **EPIC GPU 渲染任务**（`drv_epic_render_msg_commit @0x2004fe88`、`drv_epic_init @0x2004f34c`）+ **脏矩形 flush**
  （`lcd_flush_new_api @0x20052340 → partial_done_cb @0x200544b0 → drv_lcd_fb_write_send @0x200505d8`），驱动只转换脏区。

### 4.3 与自研固件的主要差异

| 维度 | 官方 | 自研 |
|---|---|---|
| 波形 | CSV，32 帧，温度分档 | 内置 30 帧旧表（与官方 bin 逐值相同但缺 2 帧） |
| 全刷 | 单遍 32 帧 | **双 pass 2×30=60 帧**，且掩码把 old/new 弄反（`epd_display.c:708`），二次整屏闪 |
| 渲染 | LVGL + GPU + 脏矩形 flush | 无 LVGL/GPU，bool 脏标记整页重绘 + 整屏 388 KB 快照 + 整屏 30 帧扫描（约 900 ms） |
| 全刷周期 | `FULL_REFRESH_PAGE_COUNT=40` | 默认 10（界面选项 5/10/20/0） |
| 局部相位 | 末尾 2 帧零驱动 settle | 相位后移 2 帧，末尾无 settle（源码自己记录了行末残影） |

### 4.4 改造优先级（自研固件）

1. `firmware-sifli/src/boards/display_dbi/epd_configs_opm060d.c` 的 full/partial 表换成官方 CSV full + partial32（32 帧），`epd_wave_table_get_frames` 返回 32；
2. 删除全刷 `clear_pass` 双 pass，改单遍真实 old→new，帧数 60→32；
3. 全刷周期默认 10→40；partial 表前移 2 帧恢复末尾 settle（换 CSV partial32 可一并解决）。

---

## 五、部署与回滚（官方固件，msh over CH340）

### 5.1 通道与限制

- 设备调试口是 CH340（COM8 @1,000,000）。`cat` 遇 NUL 停止（只能读文本）、`echo` 只能写文本、无 md5/sz/rz、无 USB MSD——
  **PC→设备没有二进制通道**。
- 二进制必须先由人把文件拷到 TF 卡 `/ui_build/`（设备 USB 数据口以 MSD 暴露 TF 卡，或读卡器），
  再用 msh 从卡拷进内部 FS。
- 设备进入 ROM 下载模式需要人按住电源键插线；软件无法自主进入。

### 5.2 一键部署脚本

`tools/official_ui/deploy_msh.py`：

```
python deploy_msh.py backup     # 备份 settings/toolbar/main.so 到 /sd0/bak_ui
python deploy_msh.py install    # 从 /sd0/ui_build 拷入，.new 中转 + 大小校验 + rm/mv + reboot
python deploy_msh.py rollback   # 从 /sd0/bak_ui 恢复
python deploy_msh.py verify     # 打印当前大小
```

注意：msh 的 `cp` 是异步的（543 KB 约 15 s），脚本会轮询 `ls` 校验目标大小；长命令行会被 finsh 截断，脚本都先 `cd` 再用相对路径。

### 5.3 本次最终部署状态（2026-12-12）

| 文件（内部路径） | 大小 | 作用 |
|---|---|---|
| `/dyn/.../epdui/zh_cn/settings.epui` | 9,749 | 设置单页 10 行 + 顶部“快捷面板”行 |
| `/dyn/.../epdui/zh_cn/quick_panel.epui` | 4,337 | 快捷面板页 |
| `/dyn/.../epdui/zh_cn/toolbar.epui` | 1,884 | 原厂（状态栏入口已验证不可用，已回退） |
| `/dyn/dynamic_app/app/installer/main.so` | 543,180 | 字体补丁版，MD5 `7cf264e22cf1d93533afbb0966fafb57` |
| `/fonts/_tiny55_full.ttf` | 8,479,864 | 已恢复 |

备份在 TF 卡 `/sd0/bak_ui/`：原 settings 7,590、原 toolbar 1,884、原 main.so 543,180、原前光页 2,974。

---

## 六、工具清单（`tools/official_ui/`）

| 文件 | 用途 |
|---|---|
| `epui_tlv.py` | EPUI TLV 解析/序列化（`--verify-all`、`--dump`），95/95 官方页字节级往返 |
| `epui_format.md` | 格式字段表、原语布局、type 分派、反汇编地址 |
| `build_merged_settings.py` | settings + settings_page_2 合并 |
| `build_settings_panel_row.py` | 在合并页顶部加“快捷面板”行 |
| `build_quick_panel.py` | 以官方前光页为模板生成快捷面板 |
| `build_toolbar.py` | 工具栏状态组加入口（**已验证该路径不可用**，保留作研究） |
| `build_mainso_font.py` | MAIN.SO 字体 5 处补丁（硬校验） |
| `deploy_msh.py` | msh 备份/安装/回滚/校验 |
| `EPD_official_vs_custom.md` | 官方 vs 自研 EPD 刷新/波形完整对比 |
| `RUNBOOK.md` | 上机验证与回滚清单 |

> 脚本中的 `D:\code\...` 路径是本机分析目录（官方固件 dump、`_rev` 工作目录），
> 使用时按实际路径修改脚本顶部常量。官方固件二进制（MAIN.SO/ER_IROM1.bin/页面资源）**不入库**。

---

## 七、后续工作

1. **冷暖混合**（硬件支持，固件限制）：
   官方 `bl_apply @0x1011e3ac` 按 `front_light_mode` 单通道点亮
   （mode=0：冷=level、暖=0；mode=1：冷=0、暖=level）；`backlight_set @0x1004e301` 只存一个 level。
   改造方案：`bl_apply` 改为冷/暖两个电平分别调 `bl_hw_set_brightness(0,cold)/(1,warm)`；
   `backlight_set` 的亮度写入改为写到“当前 mode 对应通道”的电平槽；面板的冷/暖按钮切换当前通道、−/+ 调各自电平。
   需要刷 ER_IROM1（ROM 下载模式，人工按键配合），风险高于 MAIN.SO 补丁，需先做离线逐字节校验与回滚镜像。
2. **状态栏手势**：需要改工具栏点击分发（引擎/MAIN.SO），目前入口在设置页首行。
3. **大字体**：用 fonttools 子集化到 1–1.5 MB。
4. **自研固件 EPD 改造**：按 `EPD_official_vs_custom.md` 的优先级 1→3 执行。
