# 墨水屏阅读器系统设计方案调研与三版提案

- 日期：2026-12-05
- 目标硬件：OBOOK bc_601（SiFli SF32LB52X，Cortex-M33 双核 HCPU/LCPU，RT-Thread）
- 代码根：`D:\code\EPD_Reader\epdiy-epub`
- 性质：只读调研 + 系统设计文档，不涉及任何代码修改
- 关联文档：`docs/ui_architecture.md`（现有 UI/渲染链路事实）、`D:\code\read-pico-reader-main\README.zh-CN.md`（本地参考项目 kiikoread rc99 功能全集）

---

## 0. 摘要与推荐

调研了 Linux 级（KOReader / Plato / InkBox / PineNote / reMarkable 生态）与 MCU 级（CrossPoint / PapyriX / pulp-os / EPub-InkPlate / Open Book / kiikoread）两大阵营共 15+ 个开源墨水屏阅读项目，以及内容推送生态（KindleEar / send-to-x4 / reabble / kindly-rss / kosync）。

结论：

1. **MCU 级社区标杆是 CrossPoint（9k+ 星）与本地参考 kiikoread**。它们在 ESP32-C3（约 380KB RAM、无 PSRAM）上就实现了字典、高亮、书签、统计、锁屏密码、拼音输入法、OTA、BLE 翻页器、网页传书。我们的硬件（16MB PSRAM + 双 M33 + EPIC GPU + 128MB NAND）远强于这些平台，**功能上限不是算力问题，而是工程范围管理问题**。
2. **社区通用架构模式高度一致**：SD/NAND 缓存优先（CrossPoint `.crosspoint/` 每书一目录）、脏区驱动刷新、后台排版线程、书签/进度 LRU 延迟批量落盘、深睡前保存检查点、双槽或校验回滚升级。这些模式与现有 `src/ui` 页面栈 + `ui_architecture.md` 结论完全兼容。
3. **我们的独有通道是 BLE PAN + USB MSC + TF**（无 WiFi）。社区"手机热点传书 / 浏览器插件推送 / RSS 晨报"玩法全部可以移植到 PAN 链路上，且设备端 HTTP 上传服务器已被 pulp-os、CrossPoint、kiikoread 三家验证。

三版方案：

| 方案 | 定位 | 一句话 |
|---|---|---|
| **A 精简稳定版** | 当前能力补齐 | 把"能读书"做成"可靠地读书"：进度/书签/锁屏/统计/备份/升级通道 |
| **B 完整体验版** | 对齐 kiikoread + 社区常见功能 | 字典、高亮笔记、搜索、统计日历、密码锁屏、输入法、夜间模式、PDF 预渲染通道 |
| **C 差异化版** | 吃透 BLE PAN / USB / TF | 手机传书、浏览器网页推送、RSS 晨报、手机朗读接力、墨水屏仪表盘 |

**推荐：以 B 为主线（A 是 B 的第一期基线，不可跳过），C 的"手机传书 + RSS 晨报"作为 B 后期的差异化扩展包并入。** 若资源紧张只能保一个交付物，先交 A + C1（PAN 传书），这是性价比最高的最小可卖版本。理由见第 7 节。

---

## 1. 调研方法与范围说明

- 本环境 WebSearch / WebFetch 通道受网络策略限制（域名校验失败），实际调研通过 **GitHub REST API（api.github.com）直接抓取各项目 README / 文档**完成，辅以 GitHub 仓库搜索（按星数排序）与本地参考项目源码文档。抓取日期 2026-12-05，星数为当日快照。
- 覆盖项目类别：
  1. Linux 级阅读器与越狱社区（KOReader、Plato、InkBox、PineNote、reMarkable 工具生态、Kindle 越狱社区）；
  2. MCU/RTOS 级阅读器固件（CrossPoint、PapyriX、pulp-os、EPub-InkPlate、Open Book/libros、atomic14、kiikoread、Badger2040/MicroPython 案例）；
  3. 内容通道与同步生态（KindleEar、send-to-x4、reabble、kindly-rss、kosync 服务器群、Calibre 集成）；
  4. 驱动与同芯片社区（epdiy、SiFli SF32LB52 开源项目）。
- RT-Thread 阅读器公开案例：GitHub 搜索 `rt-thread ebook / e-paper / reader` 未发现成规模的开源阅读器固件；SF32LB52 社区项目以手表/穿戴为主（helios-sf32 LVGL 手表、openwalkietalkie Rust/embassy 对讲机）。**本项目若开源，有望成为 RT-Thread + SiFli 平台第一个完整墨水屏阅读器固件**，这本身是差异化价值。

---

## 2. 社区项目调研

### 2.1 Linux 级阵营（功能上限参照）

**KOReader**（koreader/koreader，AGPL，Lua/C，运行于 Kindle/Kobo/PocketBook/reMarkable/Android/Linux）
- 格式：PDF、DjVu、CBT/CBZ（固定版式）+ EPUB、FB2、MOBI、DOC、RTF、HTML、CHM、TXT（重排）；扫描版 PDF 用内置 k2pdfopt 重排。
- 阅读：多语言 UI、任意边距/行距/外部字体/样式覆盖、多语言断字词典、无动画分页菜单、文字对比度调节、缩放适配。
- 集成：Calibre（元数据/无线收书/OPDS 书库）、Wallabag、Wikipedia、Google Translate、StarDict 字典、OPDS 目录、RSS 订阅、OTA、FTP 客户端、SSH 服务器。
- 生态（awesome-koreader 清单）：进度同步 kosync（官方自托管服务器 + KoInsight 统计面板等 6+ 实现）、高亮/笔记同步插件（WebDAV/Dropbox）、Syncthing 插件、RSS/稍后读插件、阅读统计与目标插件、漫画插件、词汇本、导出器（Evernote/Joplin）、34+ 语言。
- 对我们的意义：**功能清单的"天花板参照"**，但其 Lua 全栈 + Linux 依赖不可移植；可移植的是功能定义与交互约定（如 kosync 协议、StarDict 字典格式、高亮导出格式）。

**Plato**（baskerville/plato，Rust，Kobo 专用）
- MuPDF 渲染 PDF/CBZ/FB2/MOBI/XPS/TXT，自研 EPUB 渲染器，DjVuLibre。
- 边距裁剪、保行切分的 fit-to-width 连续缩放、横竖屏旋转、对比度、dictd 字典、批注/高亮/书签、hooks 机制拉取在线文章（示例：Wallabag）。
- 意义：证明"单一强排版引擎 + 少量精选功能"路线在墨水屏上体验优秀；hooks（外部脚本取内容）思想可用于我们的 PAN 内容通道。

**InkBox OS**（Szybet/inkbox + Kobo-InkBox org，Qt/Buildroot Linux，Kobo 整机替换固件）
- EPUB/PDF/图片/TXT（muPDF）、NetSurf 网页浏览器、EncFS 加密存储、快速字典与本地搜索、暗色模式、锁屏/密码、10 内置字体、增强电源管理、VNC 查看器、出厂重置、无缝升级、**只允许签名软件运行的安全策略**、KoBox X11 子系统。
- 意义：整机 OS 思路（签名升级、加密存储、出厂重置）值得借鉴其"设备完整性"设计；浏览器/加密对我们过重。

**PineNote**（PNDeb/pinenote-debian-image，Debian/GNOME，RK3566）
- 完整 Linux 桌面：论文批注、vim 编辑、USB 数位板模式、甚至跑 DOOM；**每设备独立波形数据**（waveform 分区提取到 /usr/lib/firmware/rockchip/ebc.wbf）。
- 意义：波形按屏个体标定是行业共识（我们已有 waveform bin 机制）；其功能集对我们无直接可移植性，但说明"墨水屏 + 完整 OS"的功耗/刷新代价。

**reMarkable 开源生态**（reHackable/awesome-reMarkable 清单）
- 启动器：oxide、remux（多任务）、draft；应用：KOReader/Plato 移植、离线 Wikipedia、Markdown 写作器 Writerdeck、日程 reGenda。
- 云工具链极其丰富：**rePub/rePubfox 浏览器插件（网页→EPUB→上传）**、rss2remarkable、url2epub（Telegram bot）、send-to-remarkable（邮件推书）、remarkable-substack、Syncthing、RMfuse、高亮导出 remarking。
- 意义：**"网页/邮件/RSS → EPUB → 推送设备"是被反复验证的刚需玩法**，全部可以在我们的 PAN 链路上复刻（见方案 C）。手写笔生态（harmony 等）与我们无关（无源笔数字化仪）。

**Kindle 越狱社区**（KindleModding 文档站、LanguageBreak 越狱、KUAL 启动器生态）
- 越狱后主流玩法：装 KOReader/Plato、KUAL 扩展（如 tailscale_kual 组网）、KindleFetch（设备上直接从 Anna's Archive 下书）、kindle-dash（低功耗仪表盘）、自定义锁屏/去广告。
- 意义：用户要的是"设备听我的"——自定义锁屏、按键映射、侧载内容、仪表盘。这些全部在我们能力范围内。

### 2.2 MCU/RTOS 级阵营（直接架构参照）

**CrossPoint Reader**（crosspoint-reader/crosspoint-reader，9.1k 星，C++/PlatformIO，ESP32-C3/S3/C61，Xteink X3/X4 等多设备）——**MCU 级功能最全的开源固件**
- 阅读引擎：EPUB 2/3（内嵌样式可选）、图片、断字、字距调整、自适应表格、**CJK ruby 注音**、章节导航、脚注、书签、**StarDict 字典触摸查词**、百分比跳转、自动翻页、方向控制、专注阅读、**KOReader 进度同步（kosync）**。
- 格式：epub / xtc / xtch（**PC 预渲染页缓存格式**）/ txt / bmp。
- 高亮与摘录：触摸拖选/按键选择，摘录保存为 clippings，可经 CrossPoint Sync 服务器同步；截图。
- 连接：**文件传输 Web UI、EPUB 优化器、浏览器改设置（Web settings API）、WebSocket 快速上传、WebDAV、AP 热点 + STA 双模（带二维码配网）、Calibre 无线连接、OPDS 浏览器（8 个保存服务器）、GitHub Releases OTA**。
- 个性化：夜间模式、4 套主题、锁屏画面（含透明叠加）、前后按键重映射、状态栏定制、刷新节奏、34 种 UI 语言（CJK 回退 + RTL）。
- 扩展：**SD 卡插件系统——插件 JS 跑在手机/电脑浏览器里，设备只提供屏幕与操作原语**（极聪明的算力外包思路）。
- 字体：SD 卡 ttf/otf/ttc（有外置 RAM 时）或 **.cpfont 网页工具预转换点阵字体**（无外置 RAM 时）。
- 架构核心：**激进 SD 缓存**。ESP32-C3 仅约 380KB RAM，所有重数据落 SD：
  ```text
  .crosspoint/
  ├── epub_<hash>/          # 每书一目录（内容哈希命名）
  │   ├── progress.bin      # 阅读位置
  │   ├── cover.bmp         # 生成封面
  │   ├── book.bin          # 元数据/spine/TOC
  │   ├── css_rules.cache   # CSS 规则缓存
  │   ├── img_*             # 渲染图片缓存
  │   └── sections/0.bin…   # 每章排版缓存
  ├── settings.json / state.json / recent.json
  ```
  删书/覆盖/移动时同步清缓存；删 `.crosspoint` 即全量重建。
- 对我们的意义：**方案 B 的功能清单蓝本 + 方案 A/B 的缓存架构蓝本**。我们 PSRAM 大 40 倍，可以把"每章排版缓存"常驻内存 + NAND 二级缓存，翻页体验直接超越它。

**PapyriX**（bigbag/papyrix-reader，CrossPoint 社区分支，C++/PlatformIO）
- 格式增量：FB2、HTML、**Markdown**、XTC/XTCH；每书阅读进度/时长/会话统计；SD 书签。
- 排版：**Knuth–Plass 断行（两端对齐）**、Liang 模式断字、软连字符、越南/泰/希腊/阿拉伯内置字体、阿拉伯上下文形/连字/RTL、泰文标记定位、CJK 外部字体、抗锯齿开关。
- 应用菜单：图片查看器/幻灯片、多表盘时钟、番茄钟、2048、9×9 围棋（离线 AI）、Lights Out、推箱子（均带存档）。
- 连接：WiFi 网页传书、Calibre 无线、**LocalSend 接收器**、**AirPrint 兼容网络打印机（打印件存 SD）**。
- 维护：缓存/回收站/存储清理工厂重置、**SD 卡升级 + 紧急恢复流程**、系统信息页（版本/uptime/内存/存储）。
- 文件：exFAT/FAT32、UTF-8 文件名上传、嵌套目录浏览、回收站、隐藏目录过滤。
- 硬件：四方向旋转、X4 Pro 触摸、**前光亮度 + 色温**、刷新后关显示电源防阳光褪色、turbo LUT 缓存翻页。
- 对我们的意义：前光双通道调节、应用菜单（时钟/番茄钟/小游戏）、回收站、紧急恢复流程都是低成本高感知功能；LocalSend/AirPrint 思路可平移到 PAN（方案 C 备选）。

**pulp-os**（hansmrtn/pulp-os，Rust no_std + Embassy，ESP32-C3 + SSD1677，Xteink X4）——**小内存架构教科书**
- 硬件预算：400KB DRAM，约 172KB 堆；无 framebuffer，**12×40 行条带渲染（每条 4KB）**，SPI 传输期间逐条回调绘制。
- 内核/应用分离：kernel crate 零应用依赖；App trait + 4 层导航栈（Push/Pop/Replace/Home + on_suspend/on_enter/on_resume 生命周期）；无 dyn 分发（宏单态化）。
- 5 个并发任务：main 事件循环 / input（10ms ADC 轮询消抖）/ housekeeping（状态栏 5s、SD 检查 30s、书签落盘 30s）/ idle_timeout / worker（HTML 剥离、图片解码等重活，**代际计数取消**，通道容量 1 背压）。
- 刷新：3 相 DU 局刷（约 400ms 翻页，刷新期间收集输入），可配置周期 GC 全刷清残影；脏区合并决定局刷/全刷。
- 书签：16 槽 LRU 常驻 RAM，30s 批量落 SD + 睡前落盘。
- 深睡：EPD 深睡约 3µA + C3 深睡约 5µA，GPIO 唤醒。
- WiFi 上传：HTTP 80 + mDNS（pulp.local），multipart 上传，8.3 文件名清洗，**传完即拆射频回应用循环**。
- 字体：build.rs 用 fontdue 把 TTF 预光栅化成 1bit 点阵（5 字号 × 3 样式），运行时零光栅化开销。
- 对我们的意义：**任务划分、代际取消的后台工作队列、书签 LRU 延迟落盘、"网络用完即关"的功耗纪律**直接可抄；条带渲染我们不需要（有 PSRAM + LCDC），但其"刷新期间收集输入"的交互思路值得借鉴。

**EPub-InkPlate**（turgu1/EPub-InkPlate，ESP-IDF C++，InkPlate 6/10，314 星）
- EPUB + FreeType（kerning + 轻量连字算法）、**Knuth-Liang 断字器（16 语言，415KB 模式数据）**、1–4 栏排版、三档行距、大中小封面、GIF/SVG/BMP 有限支持。
- **深睡屏保：SD artworks/ 目录自定义 JPEG 随机显示**；BLE 迷你键盘翻页（Beauty-R1/J06 等，含 MUZHTEN 协议）；电池 ADC 浮点校准（battery_trim）；波形 LUT 可选（不同屏个体）。
- 工程实践：host 端单元测试 + valgrind 目标 + page-locs 工具；`.locs/.toc` 每书缓存文件，排版参数变更后删缓存重建。
- 对我们的意义：断字器数据量（415KB）证明 MCU 可承受；深睡自定义屏保、电池校准、每书缓存失效策略都是现成答案。

**Open Book / libros**（joeycastillo/The-Open-Book + libros，CircuitPython/C，Pi Pico 重制版）
- 开放硬件哲学："请偷走这本书"——可理解、可扩展、全球化。4.2" 灰阶 GDEW042T2、SD 卡书目、7 轻触键 + 2 侧键、AAA 供电。
- 固件 libros：SD 书单 + 阅读；**规范书格式 = 纯文本（首行书名）+ front matter + ASCII 控制码分章/格式**；ESP32-S3 版需 babel.bin 多语言字库。
- 意义：极简格式约定（TXT + 控制码）适合做我们的"通用兜底格式"；社区教学价值高，功能上限低。

**atomic14/diy-esp32-epub-reader**（912 星，本项目固件的祖先）
- EPUB 解析（不解析 CSS，仅 HTML 标签）、4 字体样式（仅拉丁）、3 键、SD、PSRAM 必需、Board 抽象移植层。
- 意义：我们已在其上完成 CJK/FreeType/新 UI 的超越；保留其 Board/Renderer 分层是对的。

**kiikoread / read-pico-reader**（本地参考 `D:\code\read-pico-reader-main`，ESP32-S3 + LVGL 风格自绘，rc99）——**中文体验标杆，方案 B 的直接对齐对象**
- 阅读：EPUB/TXT、半屏双列排版、字号/字重（65 档微调）/行距/边距/段距/字间距/首行缩进（含 1px 微调）、阅读线（虚线/点线）、竖排辅助线、书内图片开关、阅读背景图（16 灰阶缓存）、抗锯齿开关、章节新页起、中文标点禁则（句末标点不独行、左括号引号不留守尾）。
- 刷新：普通/快刷/水波纹三模式、GC16 派生"白底只擦白不压黑"差分、5/10/15/30 页周期全刷、手动全刷、**屏幕修复（多轮黑白驱动清条纹）**。
- 书架：封面/列表双样式、9 本每页、分类（books 子文件夹）、收藏、移出书架（保留进度）、自定义书名、搜索、封面缓存（灰阶 + 黑白双格式）、无封面书稳定生成灰阶封面。
- 锁屏：壁纸（16 灰阶抖动缓存 .readpico/locks/wallpaper.bin）、**书架拼贴（真实封面 15° 倾斜 + 资料卡名 + 书数）**、**4 位数字密码（加盐摘要，冷启动/深睡/浅睡均验证）**、十分钟锁屏、阅读检查点恢复、异常开书保护（断电后显示书名 + 返回/删除选项，不自动重试）。
- 统计：月阅读记录、每日 5–180 分钟目标、达标下划线、32 天保留、首页阅读圆环/月历入口。
- 首页组件：续读卡、磨砂书夹（最近 3 本）、5 款时钟组件（秒针局部刷新）、书摘。
- 输入法：**九宫格拼音 + 全键盘中英切换 + 487 离线词组 + 候选翻页 + 分段选字 + 长按连删 + GB2312 6763 字内置黑体**（用于改名/搜索/WiFi 密码/签名）。
- 传输：WiFi 传书 / 设备热点传书 / USB MSC 三入口，网页支持目录浏览/上传/导入/签名设置。
- 升级：**双槽 OTA（联网检查 + 更新日志 + 分段擦写进度局刷 + 校验失败保留当前槽 + 首启自检失败自动回滚）**、TF 卡升级（Pico-update.bin + 项目名/版本/大小/镜像头校验）、网页串口刷机、BOOT 刷机入口。
- 备份：Pico-settings.backup 一键保存/恢复（字体/排版/锁屏/WiFi/每书进度/时长/书签/收藏/自定义书名/移出状态；密码凭据不入备份）。
- 连接：BLE 翻页器（扫描/配对/学习按键，WiFi 工作时暂停蓝牙省内存）、状态栏签名、日期时间。
- 电源：睡前停触摸/加速度计/蜂鸣器、收口 IO 扩展器、浅睡下拉悬空面板/TF 时钟、PMU 交接失败恢复外设不重启、拖动确认关机（92% 轨道）。
- 意义：**这是"完整体验"在 MCU 上的存在性证明**。其每个功能都可在我们硬件上实现，且我们内存更充裕。方案 B 的功能清单以它为基准，用 CrossPoint 补字典/高亮/同步。

**MicroPython 阵营**（pimoroni/badger2040、ilina03/altoids-ereader）
- Badger 2040（RP2040/Pico W 墨水屏胸牌）：MicroPython 固件 + Badger OS 启动器 + 图像/文本应用；社区玩法含 webform 推消息、Home Assistant 面板。altoids-ereader：Pico 2 W 薄荷糖盒 MicroPython 阅读器。
- 意义：证明脚本化/可玩性路线有受众；对我们仅作为"仪表盘/胸牌模式"彩蛋参照（方案 C 的 Dashboard）。

### 2.3 内容通道与同步生态（方案 C 参照）

| 项目 | 形态 | 核心机制 | 可平移性 |
|---|---|---|---|
| **KindleEar**（cdhigh，2.9k 星） | 自托管 Python Web 服务 | RSS/ATOM/JSON + Calibre recipe（内置上千个）→ 每日定时生成 epub/mobi/mp3 推送；AI 摘要、双语对照翻译、TTS；Pocket/Instapaper/Wallabag 集成；浏览器插件零代码做抓取 recipe | **服务端预编译 EPUB，设备只取成品**——我们 PAN 低带宽的最优解 |
| **send-to-x4**（Xatpy） | Chrome/Firefox/Edge 插件 | Mozilla Readability 提取正文 → JSZip 浏览器内生成 EPUB → 上传 X4 热点 HTTP；离线队列（先存快照后批量传）、设备文件管理、Twitter 长帖/线程提取、按日期归档目录 | 直接复刻：把"X4 WiFi 热点"换成"手机 BT 共享网络 + 设备 PAN 入网"，插件改目标 IP 即可 |
| **reabble / kindly-rss** | 墨水屏优化的 Web RSS 阅读器 | 服务端聚合 + 排版，设备浏览器访问 | 我们无浏览器；取其"服务端排版"思想，设备取 EPUB 成品 |
| **kosync 服务器群**（koreader-sync-server、KoInsight、kosynco 等 6+） | 自托管进度同步 | 书哈希 + 进度/百分比 REST 协议，KoInsight 兼做统计面板 | 协议极简（几个 HTTP 端点），PAN 上低频同步完全可行；CrossPoint 已实现客户端 |
| **reMarkable 推送生态**（rePub、url2epub、send-to-remarkable、rss2remarkable） | 插件/bot/邮件 | 网页→EPUB→云→设备 | 同 send-to-x4 思想，验证需求广度 |
| **Calibre 无线连接 / OPDS** | 桌面书库 + 设备客户端 | Calibre 智能设备协议 / OPDS Atom 目录浏览下载 | CrossPoint 已实现；OPDS 客户端（HTTP GET + Atom 解析）在我们 PAN 上可做，P2 |

### 2.4 功能矩阵总表

✓=有 ◐=部分/插件/条件 —=无（以各项目 README/文档为准）

| 项目 | 平台 | EPUB | TXT | PDF | 书架封面 | 字典 | 高亮笔记 | 进度同步 | OTA | 锁屏密码 | 统计 | 前光 | 输入法 | TTS | 网页传书 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| KOReader | Linux/Lua | ✓ | ✓ | ✓+重排 | ✓ | ✓StarDict | ✓导出 | ✓kosync | ✓ | ◐ | ✓插件 | ◐设备 | — | ◐插件 | ✓Calibre/OPDS |
| Plato | Kobo/Rust | ✓ | ✓ | ✓MuPDF | ✓ | ✓dictd | ✓ | — | — | — | — | ◐ | — | — | ◐hooks |
| InkBox | Kobo/Qt | ✓ | ✓ | ✓ | ✓ | ✓ | — | — | ✓ | ✓ | — | ◐ | ◐屏键盘 | — | ✓USB网 |
| CrossPoint | ESP32/C++ | ✓ | ✓ | ◐xtc预渲染 | ✓ | ✓StarDict | ✓clippings | ✓kosync | ✓GitHub | — | ◐分支 | ✓ | — | — | ✓Web/WebDAV |
| PapyriX | ESP32/C++ | ✓ | ✓ | ◐xtc | ✓ | — | ◐书签 | — | ◐SD | — | ✓时长会话 | ✓亮度色温 | — | — | ✓Web/LocalSend |
| pulp-os | ESP32-C3/Rust | ✓ | ✓ | — | — | — | ◐书签 | — | — | — | — | — | — | — | ✓HTTP+mDNS |
| EPub-InkPlate | ESP32/C++ | ✓ | — | — | ✓ | — | ◐书签 | — | — | — | — | — | — | — | — |
| Open Book/libros | Pico/CircuitPython | — | ✓规范TXT | — | ◐书单 | — | — | — | — | — | — | — | — | — | — |
| kiikoread(本地参考) | ESP32-S3 | ✓ | ✓ | — | ✓双样式 | — | ◐书签收藏 | — | ✓双槽+TF | ✓4位 | ✓日历目标 | — | ✓拼音 | — | ✓WiFi/热点/USB |
| Badger2040 | RP2040/MicroPython | — | ◐文本 | — | — | — | — | — | ◐uf2 | — | — | — | — | — | ◐webform |
| KindleEar(服务端) | Python Web | 生成 | 生成 | — | — | — | — | — | — | — | — | — | — | ✓生成mp3 | ✓推送 |

### 2.5 值得借鉴的架构模式（跨项目共识）

1. **缓存优先、按书哈希建目录**（CrossPoint `.crosspoint/epub_<hash>/`；EPub-InkPlate `.locs/.toc`；kiikoread `.readpico/covers|locks`）：排版结果、封面、进度、CSS 规则全部落盘，RAM 只做热缓存；书文件变更/删除时按键失效。
2. **脏区 + 刷新策略分层**（pulp-os mark_dirty 合并；kiikoread 三模式；我们已有 GC16/GL16/12 帧快速黑白 + `requestGl16/requestFullRefresh`）：UI 层只声明"哪里脏、要不要灰阶"，驱动层决定波形与窗口。
3. **后台工作队列 + 代际取消**（pulp-os worker_task；我们已有 32KB 后台排版线程）：重活（排版/解码/扫书）独立任务，切书/切页时代际号作废，通道容量 1 背压。
4. **书签/进度 LRU + 延迟批量落盘**（pulp-os 16 槽 30s；CrossPoint progress.bin）：翻页只写 RAM，定时/睡前/切书批量落盘——对 dhara FTL 写放大至关重要。
5. **深睡检查点 + 异常恢复**（kiikoread 锁屏前保存书/位置/全屏态，深睡开机只恢复一次，异常开书不自动重试；pulp-os 睡前落书签）：我们的锁屏/深睡必须走同一检查点协议。
6. **升级 = 校验 + 回滚 + 恢复通道**（kiikoread 双槽 + 首启自检回滚 + TF/网页串口三通道；PapyriX SD 紧急恢复；CrossPoint GitHub OTA）：无 WiFi 设备至少保 USB/TF 两条恢复路。
7. **网络用完即关**（pulp-os 传完拆射频；kiikoread 传书忙碌保持网络、OTA 暂停蓝牙）：PAN 射频是功耗大户，连接窗口必须显式管理。
8. **算力外包**（CrossPoint SD 插件 JS 跑在手机浏览器；.cpfont/.xtc 网页预转换；KindleEar 服务端预编译）：**设备只做显示与轻交互，重转换放手机/PC/服务器**——这是我们无 WiFi 低带宽下的核心生存策略。
9. **内核/应用分离 + 页面生命周期**（pulp-os App trait + 4 层栈；我们 `UiPage enter/leave/resume/draw` + 6 层栈已同构）：保持现有边界，新服务以模块挂接，不回退到全局状态机。

---

## 3. 硬件能力评估（能做 / 有条件 / 不能做）

### 3.1 能做（硬件直接支持，社区已验证同类实现）

| 能力 | 依据 |
|---|---|
| EPUB/TXT 重排阅读、CJK 排版、FreeType 抗锯齿 | 现有引擎 + kiikoread/EPub-InkPlate 在更弱硬件上验证 |
| 16 灰阶 UI、GC16 全刷 / GL16 灰阶差分 / 12 帧快速黑白 | 现有驱动 + 波形 bin；三模式刷新策略已在新 UI 落地 |
| 触摸手势 + 3 实体键自定义映射 | GT6972 + PA34/PA30/PA38；kiikoread/CrossPoint 同款交互 |
| 前光亮度 + 色温（双通道混光） | LM3630A；PapyriX X4 Pro 同款；**无环境光传感器 → 只能手动/RTC 定时，不能自动亮度** |
| 离线字典（StarDict）、高亮/笔记/摘录导出 | CrossPoint 在 380KB RAM 的 C3 上已实现；我们 16MB PSRAM 绰绰有余 |
| 拼音输入法（九宫格/全键盘） | kiikoread 在 S3 上验证（GB2312 内置字库 + 487 词组）；我们内存更大 |
| 锁屏壁纸/拼贴/4 位密码、阅读统计日历 | kiikoread 全套已验证；片上 RTC 提供时间基准 |
| 书签/进度/设置持久化、备份恢复 | NAND + elm FAT；批量落盘模式见 2.5 |
| USB MSC 传书、USB 串口刷机/调试 | 现有资产；kiikoread 网页串口刷机可参照 |
| BLE PAN 联网（HTTP 上传/下载、RSS、kosync、天气） | 现有 pan.c + 天气页已打通；带宽低但小载荷可行 |
| BLE HID 翻页器（主机模式） | CrossPoint/kiikoread/EPub-InkPlate 均支持；**与 PAN 并发共存需验证** |
| TF 卡扩展存储 + TF 升级通道 | SPI1 槽硬件在位，SDK 驱动可用，当前固件未启用 |
| 截图（帧缓冲→BMP 落盘） | 388KB GRAY4 帧缓冲直接转 BMP；CrossPoint 有截图功能 |
| 时钟/番茄钟/小游戏/仪表盘应用 | PapyriX 应用菜单全套在 C3 上跑通；RTC + 12 帧快刷足够 |
| 深睡低功耗（µA 级）+ 按键/触摸唤醒 | FP9931 PMIC 电源域 + pulp-os/kiikoread 电源纪律 |

### 3.2 有条件能做（需预研/降级/外包）

| 能力 | 限制与对策 |
|---|---|
| **PDF 阅读** | MuPDF 移植 M33/RT-Thread 工作量大、单页渲染秒级、无重排算力。**首选降级路线：PC 端预渲染成每页 4bpp 位图包（CrossPoint .xtc 思路），设备只做位图翻页 + 缩放裁剪**；原生 MuPDF 列为 P2 预研 |
| **CBZ/漫画** | 大 JPEG 解码内存/耗时受限。对策：限制单图 ≤8MB 解压、降采样解码（stb_image 缩放）、页缓存落 NAND；超大图走 PC 预转换 |
| **PDF 重排（k2pdfopt）** | 算力/内存远超 M33 预算，**不做**；PC 端重排后传 EPUB/位图包 |
| **云同步** | 无 WiFi，PAN 带宽低（实测预期几十~几百 KB/s）。对策：只同步小载荷（进度/书签/高亮 JSON，kosync 协议），书文件同步走 USB/TF；低频（切书/睡前/手动） |
| **OTA** | 无 WiFi OTA。对策：PAN 下载 + USB/TF 本地包三通道；**单槽 + 校验 + bootloader 回滚 + 保留 USB 恢复**，双槽视 NAND 分区预算（原厂固件 OTA 分区通道有死锁/ftab 扰动翻车史，自研升级绝不原地动分区表） |
| **竖排/多栏排版** | 引擎级改造（RubbishHtmlParser 行模型重写），kiikoread 有竖排辅助线但非真竖排。列 P2，先做 1–2 栏横排 |
| **LocalSend/mDNS 接收** | PAN 链路层广播受限、协议栈（HTTPS+多播）重。P2 备选，优先自有 HTTP 上传页 |
| **网页浏览器/OPDS** | 无完整浏览器；OPDS 是 Atom XML 轻量解析，可做 P2；NetSurf 类不可行 |
| **断字（西文）** | Liang 模式数据 415KB（EPub-InkPlate 验证），可做 P2；中文无需断字 |

### 3.3 不能做（硬件缺失，明确排除）

| 功能 | 原因 | 替代 |
|---|---|---|
| 本地 TTS/听书/音频 | 无扬声器/无麦克风/无音频编解码 | **手机朗读接力**：BLE GATT 把当前页文本送手机，手机 TTS（方案 C4）；或 PC 预生成 mp3 也无从播放 |
| WiFi 热点模式/STA 高速传书/WiFi OTA | 无 WiFi 射频 | BLE PAN + 手机 BT 共享网络；USB MSC；TF |
| 手写批注（reMarkable 式） | GT6972 是电容触摸，无源笔数字化仪 | 触摸拖选高亮 + 文本笔记（CrossPoint 模式） |
| DRM 书城（Kindle/Adobe） | 闭源生态 | 侧载无 DRM 内容 + OPDS/Calibre |
| 视频/流畅动画 | EPD 物理刷新 + 算力 | 12 帧快刷做轻动效（水波纹类），不做视频 |
| 自动亮度/色温随环境 | 无环境光传感器 | RTC 定时色温曲线 + 手动滑条 |

### 3.4 内存/存储物理事实（预算基线，来自 ui_architecture.md 与硬件规格）

- PSRAM 16MB；GRAY4 前缓冲 758×1024/2 = **388,096 B**；驱动混合灰阶缓冲 1024×758 = **776,192 B**；每次 flush 整屏传输（真窗口局刷为驱动级预研项）。
- NAND 128MB，dhara FTL + elm FAT：**写放大敏感，小文件高频写是禁忌**；配置/进度一律"整文件替换 + 校验"，禁止运行时高频追加（原厂 dyn 文件写入卡启动教训）。
- 双核：HCPU 跑 UI/排版/渲染主线，LCPU 可承担输入/电源/传感器轮询（IPC 消息），降低主核唤醒频率。
- EPIC GPU：填充/搬移/旋转加速可用于封面缩放与 UI 合成（当前 CopyToMixedGrayBuffer 为 CPU 路径，GPU 卸载是 P2 优化）。

---

## 4. 方案 A：精简稳定版（当前能力补齐）

### 4.1 定位

不引入新引擎/新协议，把现有"能读书"补齐成**可靠、可恢复、可传书、可升级**的日常阅读器。所有功能在现有资产上增量实现，是 B/C 的共同地基。

### 4.2 功能清单与优先级

| 优先级 | 功能 | 说明 | 参照 |
|---|---|---|---|
| P0 | 阅读进度持久化 + 续读 | 每书 progress.bin（章节/页/锚点），RAM 热缓存 + 30s/切书/睡前批量落盘；首页续读卡 | CrossPoint/pulp-os |
| P0 | 书签 | 每书多书签，LRU 缓存 + 批量落盘，书签列表页跳转 | pulp-os 16 槽 LRU |
| P0 | 锁屏（超时 + 手动） | 时钟/壁纸两种锁屏画面（16 灰阶抖动缓存落 NAND），深睡检查点恢复阅读位置；**无密码** | kiikoread 壁纸锁屏 |
| P0 | 深睡/唤醒电源策略 | 睡前保存检查点→收口外设→PMIC 深睡；按键/触摸唤醒只恢复一次；异常开书保护页 | kiikoread/pulp-os |
| P0 | 全刷周期 + 手动全刷 + 屏幕修复 | 5/10/15/30 页周期 GC16；修复模式多轮黑白驱动 | kiikoread |
| P0 | 设置持久化 + 整文件替换 | settings.cfg → 带 CRC 的整文件写，失败回退默认 | 现有 + dyn 教训 |
| P1 | TXT 阅读接线 | src/book2 的 book_txt + stb_truetype/book_layout 已编译未接线，接入页面栈；GBK/UTF-8 自动识别 | book2 现有资产 |
| P1 | 简易阅读统计 | 每书累计时长/页数 + 全局今日时长（RTC 计时，分钟级局部刷新状态栏） | kiikoread 简化版 |
| P1 | 前光快捷面板完善 | 亮度/色温滑条（已有下拉快捷）+ RTC 定时色温（夜间暖光） | PapyriX |
| P1 | 按键映射 + 手势完善 | 3 键短按/长按自定义（翻页/工具栏/锁屏/全刷/首页）；底部上滑工具栏固定 | kiikoread 按键控制 |
| P1 | USB MSC 传书打磨 | 退出 MSC 后自动重扫书架（onStorageExit 钩子已有）；/incoming 目录自动导入（为 C1 预留） | 现有 + CrossPoint |
| P1 | 设置/进度备份恢复 | 一键导出 backup.bin 到 U 盘/TF，含全部设置与每书进度书签；恢复校验版本 | kiikoread Pico-settings.backup |
| P1 | 书架封面缓存 + 列表/封面双视图 | 无封面书生成灰阶占位封面；缓存 .reader/covers/ | kiikoread/CrossPoint |
| P2 | TF 卡启用 | SPI1 驱动使能 + 挂载优先级（TF 书源/字体/升级包）；热插拔检测与显式重挂 | kiikoread TF 策略 |
| P2 | TF/USB 固件升级 | 升级包校验（项目名/版本/大小/CRC）→ 写入 → 重启验证 → 失败回滚；保留 USB 串口恢复 | kiikoread TF 升级 |
| P2 | 电池校准 + 系统信息页 | ADC 曲线校准参数；版本/uptime/内存/存储页 | EPub-InkPlate/PapyriX |

### 4.3 架构模块图（文字）

```text
┌─────────────────────────── HCPU（RT-Thread）───────────────────────────┐
│ UI 层（src/ui 页面栈，深度 6，控件表 + 手势 + 拖拽，已有）              │
│  HomePage │ ShelfPage │ FilesPage │ ReaderPage │ SettingsPage          │
│  +LockPage(新) │ +BookmarkPage(新) │ +StatsPage(新) │ +SysInfoPage(新) │
│  OverlayQuick(前光/全刷/锁屏) │ OverlayReaderToolbar(内联设置，已有)    │
├────────────────────────────────────────────────────────────────────────┤
│ 服务层（新增，均为独立模块，页面只调接口）                              │
│  LibraryIndex   扫书/元数据/封面缓存（.reader/covers/）                 │
│  ProgressStore  进度+书签 LRU，30s/切书/睡前批量落盘（.reader/books/）  │
│  SettingsStore  CRC 整文件替换 + 备份导出/恢复                          │
│  StatsStore     RTC 计时，分钟级聚合                                    │
│  PowerPolicy    超时/深睡检查点/唤醒恢复/前光定时（RTC）                │
│  TransferAgent  USB MSC 互斥 + /incoming 导入 + TF 挂载管理             │
│  UpdateAgent    TF/USB 升级包校验/写入/回滚（P2）                       │
├────────────────────────────────────────────────────────────────────────┤
│ 引擎层（保留）                                                          │
│  EPUB: RubbishHtmlParser + FreeType（后台排版线程，代际取消）           │
│  TXT:  book2 book_txt + book_layout（P1 接线）                          │
│  Renderer: EpdiyFrameBufferRenderer → SF32PaperRenderer                 │
├────────────────────────────────────────────────────────────────────────┤
│ 驱动层（保留）                                                          │
│  LCDC DBI + EPIC │ 波形 GC16/GL16/12帧 │ GT6972 │ 3键 │ LM3630A        │
│  FP9931 PMIC │ AW9523B │ 电池ADC │ RTC │ BLE PAN(待机) │ dhara+elm FAT │
└────────────────────────────────────────────────────────────────────────┘
         LCPU：输入/电源/电池轮询（IPC 上报，降低 HCPU 唤醒）
```

### 4.4 存储与内存预算

**PSRAM（16MB = 16,384KB）**

| 项 | 典型 | 峰值 | 说明 |
|---|---:|---:|---|
| 前缓冲 GRAY4 | 388KB | 388KB | 固定 |
| 驱动混合灰阶缓冲 | 776KB | 776KB | 固定 |
| 后缓冲（双缓冲，可选） | 0 | 388KB | 翻页合成用，P2 |
| FreeType 字形缓存 | 1MB | 2MB | CJK 多字号，LRU 淘汰 |
| EPUB 章节解压 | 1MB | 4MB | 单正文文件上限 4MB（kiikoread 同款限制） |
| 排版页/行缓存 | 512KB | 1.5MB | 当前章 + 预排下一章 |
| 封面缩略图（9/页） | 200KB | 400KB | NAND 二级缓存 |
| 图片解码（单图） | 0 | 3.2MB | 758×1024×4 上限，超限降采样 |
| UI/事件/栈/杂项 | 300KB | 600KB | |
| **合计** | **~4.2MB** | **~13.3MB** | 峰值余量 ≥3MB |

**NAND（128MB）**

| 区 | 预算 | 内容 |
|---|---:|---|
| 固件 + 恢复 | 16MB | 应用镜像 + bootloader 恢复通道 |
| 内置字体/资源 | 8MB | 内置 CJK 字体、图标、锁屏素材 |
| .reader/ 缓存 | 30MB | 封面 5MB、排版缓存 20MB、进度/书签/统计 2MB、设置/日志 1MB、余量 2MB |
| 书籍区 | ~64MB | 用户 EPUB/TXT（按 2MB/本约 30 本） |
| 预留 | ≥10MB | dhara 磨损均衡/坏块余量 |

写盘纪律：进度/书签 RAM 聚合 → 30s/切书/睡前批量整文件写；封面/排版缓存按需生成、按键失效；禁止高频小追加。

### 4.5 风险与对策

| 风险 | 等级 | 对策 |
|---|---|---|
| FAT/dhara 掉电损坏 | 高 | 整文件替换 + CRC + 双份轮换（A/B 文件）；挂载时校验；损坏回退默认不阻塞启动 |
| 写放大缩短 NAND 寿命 | 中 | 批量落盘纪律（4.4）；缓存目录可整删重建 |
| 深睡电流不达标 | 中 | 睡前外设收口清单（触摸/前光/IO 扩展/TF 时钟），PMU 交接失败恢复外设不重启（kiikoread 教训）；实机 µA 测量验收 |
| CJK 字形缓存抖动 | 中 | 字号档位收敛（7 档）、常用字预热、LRU 上限 2MB |
| TF 启用引脚/总线冲突 | 中 | 先硬件核对 SPI1 与现有外设复用，再使能驱动；失败不自动格式化 |
| 升级变砖 | 高 | 校验失败不写；写入后首启自检；失败 bootloader 回滚；**永远保留 USB 串口恢复**；不原地改分区表 |
| 范围蔓延 | 中 | A 期冻结字典/PDF/输入法/网络新功能，一律进 B/C |

### 4.6 分期路线（估算）

- **A1（2–3 周）**：ProgressStore + 书签 + 锁屏/深睡检查点 + 全刷周期/屏幕修复 + 简易统计。验收：断电/深睡后位置无损恢复；锁屏 µA 级电流。
- **A2（2 周）**：TXT 接线 + 封面缓存/双视图 + 设置备份恢复 + MSC 打磨 + 按键映射。验收：U 盘拖书即读；备份换机恢复。
- **A3（2–3 周）**：TF 启用 + TF/USB 升级 + 系统信息/电池校准。验收：TF 升级失败自动回滚；USB 恢复通道始终可用。

---

## 5. 方案 B：完整体验版（对齐 kiikoread + 社区常见功能）

### 5.1 定位

在 A 之上补齐"成熟商业阅读器"的核心体验：**查字典、做笔记、搜内容、看统计、锁得住、打得字、夜里读**。功能清单以 kiikoread rc99 为中文体验基准，以 CrossPoint 为字典/高亮/同步基准。PDF/漫画走"PC 预渲染"降级通道，不赌原生引擎移植。

### 5.2 功能清单与优先级（A 全部 P0/P1 为前置）

| 优先级 | 功能 | 说明 | 参照 |
|---|---|---|---|
| P0 | 离线字典 | StarDict 格式（.ifo/.idx/.dict.dz），触摸长按选词/点击查词，字典管理页（U 盘/TF 导入），生词本 | CrossPoint/KOReader |
| P0 | 高亮/笔记/摘录 | 触摸拖选高亮（16 灰阶下划线/底色），文本笔记，摘录本导出 Markdown/TXT/CSV 到 U 盘 | CrossPoint clippings/KOReader exporter |
| P1 | 书内搜索 + 书架搜索 | 书内全文（章节缓存索引），书架标题/作者索引；搜索结果页跳转 | kiikoread/CrossPoint |
| P1 | 阅读统计日历 | 月视图 + 每日目标（5–180 分钟）+ 达标标记 + 32 天保留；首页阅读圆环 | kiikoread |
| P1 | 锁屏密码 + 拼贴锁屏 | 4 位数字（加盐摘要，冷启动/深睡均验证）；书架拼贴（真实封面倾斜 + 书数）；壁纸缓存 | kiikoread |
| P1 | 拼音输入法 | 九宫格拼音 + 全键盘中英 + 离线词组 + 候选翻页；用于搜索/笔记/改名/密码 | kiikoread（S3 已验证） |
| P1 | 夜间模式 + 主题 + 对比度 | 反色渲染（缓冲级 invert，零排版成本）；2–3 套 UI 主题；文字对比度滑条 | CrossPoint/KOReader |
| P1 | BLE 翻页器 | BLE HID 主机，扫描/配对/按键学习；与 PAN 互斥调度（网络工作时暂停） | kiikoread/CrossPoint |
| P2 | 自动翻页 | 定时翻页（RTC/定时器），速度可调，触摸即停 | CrossPoint |
| P2 | 阅读背景图 | 16 灰阶抖动背景缓存，文字叠加；缺失/超限回退白底 | kiikoread |
| P2 | 多栏排版（1–2 栏） | 引擎栏模型扩展；半屏双列 | kiikoread/EPub-InkPlate |
| P2 | 西文断字 | Liang 模式（约 415KB 数据/16 语言，可裁剪到英/法/德） | EPub-InkPlate |
| P2 | **PDF/漫画预渲染通道** | PC 工具把 PDF/CBZ 转每页 4bpp 位图包（.xtc 思路）+ 目录/缩放元数据；设备位图翻页 + 裁剪缩放 + 页缓存；**不做原生 MuPDF** | CrossPoint xtc/xtch |
| P2 | 竖排排版 | 引擎级改造，真竖排（非辅助线）；工作量最大，最后做 | kiikoread 辅助线→真竖排 |
| P2 | kosync 进度同步 | PAN 低频同步（切书/睡前/手动），自托管服务器或 KoInsight；高亮同步可选 | CrossPoint/awesome-koreader |
| P2 | PAN OTA | 检查更新（GitHub/自建清单）→ PAN 下载 → 校验 → A 期升级通道安装 | CrossPoint/kiikoread |
| P2 | 截图 | 帧缓冲→BMP 落盘，U 盘导出/（C 期）PAN 分享 | CrossPoint |
| P2 | 时钟/番茄钟/小游戏应用菜单 | 多表盘时钟（秒针局刷）、番茄钟、2048/推箱子（存档） | PapyriX/kiikoread 组件 |

### 5.3 架构模块图（文字，增量部分标 ★）

```text
┌──────────────────────────── HCPU ────────────────────────────┐
│ UI 层：A 全部页面                                             │
│  +★DictPage(查词/字典管理) +★NotePage(高亮/笔记/摘录导出)      │
│  +★SearchPage +★StatsCalendarPage +★LockPassPage              │
│  +★IMEOverlay(输入法) +★AppMenuPage(时钟/番茄钟/游戏)          │
│  +★PdfBitmapPage(预渲染位图阅读) +★ThemeSettings              │
├───────────────────────────────────────────────────────────────┤
│ 服务层：A 全部服务                                             │
│  +★DictService   StarDict 索引/解压/查询，idx 分块缓存         │
│  +★AnnotationStore 高亮/笔记/摘录，按书落盘，导出器            │
│  +★SearchService  章节索引构建(后台)+查询，书架元数据索引      │
│  +★StatsService   日历聚合/目标/32天环形存储                   │
│  +★IMEService     拼音音节表+词组库(NAND常驻,按需调页)         │
│  +★SyncAgent      kosync 客户端(PAN,低频小载荷)                │
│  +★BleHidAgent    翻页器主机(与 PAN 互斥调度)                  │
│  +★MediaService   位图包解析/页缓存/缩放裁剪                   │
│  +★ThemeService   反色/主题/对比度(渲染管线钩子)               │
│  UpdateAgent 扩展：PAN OTA 下载源                              │
├───────────────────────────────────────────────────────────────┤
│ 引擎层：EPUB/TXT + ★栏模型扩展(P2) + ★断字器(P2)              │
│ 渲染管线：★invert/对比度钩子（缓冲级，零排版成本）             │
├───────────────────────────────────────────────────────────────┤
│ 驱动层：同 A；★BLE 双角色调度（HID 主机 / PAN 从机互斥）       │
└───────────────────────────────────────────────────────────────┘
 PC 伴侣工具（★新增，离线）：PDF/CBZ → 4bpp 位图包转换器；
 字体预转换（.cpfont 思路，可选）；备份管理
```

### 5.4 存储与内存预算（相对 A 的增量）

**PSRAM 增量**

| 项 | 典型 | 峰值 | 说明 |
|---|---:|---:|---|
| 字典 idx 分块缓存 + 解压缓冲 | 256KB | 1MB | 大字典 idx 可达数 MB，分块按需读 |
| 输入法词库热页 | 256KB | 1MB | NAND 常驻，音节表 + 常用词组热页 |
| 搜索查询/结果缓冲 | 64KB | 256KB | 索引在 NAND，命中回读章节 |
| 位图包页缓冲（PDF 通道） | 388KB | 776KB | 单页 4bpp 流式读，不整本驻留 |
| 高亮/笔记编辑缓冲 | 32KB | 128KB | |
| **B 峰值合计（含 A 峰值）** | | **~15.5MB** | **超 16MB 风险 → 互斥策略** |

互斥纪律：打开 PDF 位图页/大图解码时，释放封面缩略图与部分字形缓存；输入法与字典不同时驻留峰值；后台排版线程在媒体页暂停。峰值预算表按"同时活跃功能集"核算，任何组合 ≤14MB，留 2MB 安全垫。

**NAND 增量（128MB 重分配）**

| 区 | 预算 | 说明 |
|---|---:|---|
| 固件 + 恢复 | 16MB | 同 A |
| 内置字体/资源 + 输入法词库 | 12MB | 词库约 2–4MB |
| .reader/ 缓存 | 30MB | 同 A + 搜索索引（每书 ≤200KB） |
| 字典区（用户导入） | ≤40MB | 可选，不装字典则归还书籍区 |
| PDF/漫画位图包缓存 | ≤20MB | 每页 388KB，50 页约 19MB；按需淘汰 |
| 书籍区 | 40–80MB | 弹性（字典/位图包不装时最大） |
| 预留 | ≥10MB | 同 A |

TF 卡（A 期启用后）作为字典/位图包/书库的冷扩展，NAND 只留热数据。

### 5.5 风险与对策

| 风险 | 等级 | 对策 |
|---|---|---|
| 范围爆炸（B 功能量 ≈ A 的 3 倍） | 高 | 四期门禁（5.6），每期独立可交付；P2 全部可砍 |
| 峰值内存超限 | 高 | 功能互斥矩阵 + 缓存释放钩子；每期内存水位实测验收（≤14MB） |
| 输入法体验/内存 | 中 | 先九宫格 + 小词组（kiikoread 487 词组规模），全键盘/大词组后置；词库 NAND 分页 |
| 字典版权 | 中 | 只支持用户自行导入 StarDict 文件，不内置受版权词典；文档注明 |
| BLE HID 与 PAN 共存 | 中 | 互斥调度（kiikoread：网络工作暂停蓝牙）；双角色并发列预研，不承诺 |
| PDF 原生渲染诱惑 | 中 | **冻结原生 MuPDF**，只走 PC 预渲染位图通道；原生移植如做则独立 spike，不进主线 |
| 竖排引擎改造 | 高 | 最后做；先出设计稿评审行模型/标点禁则/进度锚点兼容性，再动工 |
| 高亮选词触摸精度 | 中 | 字形级命中（FreeType advance 累加），拖选手柄放大热区；12 帧快刷做选区反馈 |
| 升级通道复杂化（PAN OTA） | 中 | 复用 A 期校验/回滚；PAN 下载失败断点续传或整包重下，绝不半包写入 |

### 5.6 分期路线（估算，A 完成后）

- **B1（4–6 周）字典 + 高亮 + 搜索**：查词闭环（选词→字典→生词本）、高亮/笔记/导出、书内/书架搜索。验收：英文书长按查词 <1s；摘录 U 盘导出 Markdown。
- **B2（4–6 周）统计日历 + 密码锁屏 + 输入法**：月统计/目标、4 位密码全唤醒路径验证、九宫格拼音搜索/改名。验收：冷启动/深睡/浅睡三路密码验证；拼音输入候选 <200ms。
- **B3（3–4 周）夜间模式 + 主题 + BLE 翻页器 + 自动翻页 + 截图**：渲染管线钩子 + HID 主机。验收：反色零排版成本；翻页器配对学习；网络/蓝牙互斥无死锁。
- **B4（6–8 周，可选）PDF/漫画预渲染通道 + 多栏 + 断字 + 竖排 + kosync/PAN OTA**：PC 转换器先行，设备位图页；竖排最后。验收：PC 转一本 PDF 设备流畅翻页；kosync 与 KOReader 进度互通。

---

## 6. 方案 C：差异化版（BLE PAN / USB / TF 独特通道）

### 6.1 定位

**"手机是网关，设备是纸"**。无 WiFi 不是缺陷而是定位：所有联网内容经手机 BT 共享网络（PAN）或 USB/TF 离线进入设备。复刻并改造社区验证过的推送玩法（send-to-x4 / KindleEar / rePub / kosync），做出"网页一键推送到墨水屏 + 每天自动晨报 + 手机接力朗读"的独特体验。C 与 A/B 正交，可叠加。

### 6.2 功能清单与优先级

| 优先级 | 功能 | 说明 | 参照 |
|---|---|---|---|
| P0 | **C0 PAN 稳定性专项** | 已知 PAN 初始化失败待查；连接管理状态机（扫描/连接/重试/超时/用完即关）、功耗窗口、与 BLE HID 互斥 | pulp-os 射频纪律 |
| P0 | **C1 手机传书（PAN 上传页）** | 手机开 BT 共享网络 → 设备 PAN 入网获 IP → 设备 HTTP 服务器（上传/文件管理/状态页）→ 手机浏览器拖拽上传 EPUB/TXT/字体；上传流式写 NAND，进度局刷；PIN 配对码防蹭传 | kiikoread 热点传书（角色反转）/pulp-os/CrossPoint |
| P0 | **C1 USB MSC 自动导入** | /incoming 目录监听：U 盘模式拷入 → 退出后自动扫描入库（书名/封面/分类），可设"拷入即删源" | CrossPoint 删书清缓存思路 |
| P1 | **C2 浏览器网页推送插件** | Chrome/Edge 插件：Readability 提取正文 → JSZip 生成 EPUB → 经 PAN 上传设备 /push-inbox/；离线队列（先存快照，连上设备批量传）；设备"推送收件箱"书架分类 | send-to-x4 直接改造（目标 IP/协议适配） |
| P1 | **C3 RSS 晨报（服务端预编译优先）** | 路线 1（推荐）：自托管 KindleEar/kindly 生成每日 EPUB，设备 RTC 定时 PAN 拉取成品入"晨报"分类；路线 2（备选）：设备端轻量 RSS/Atom 解析 → 内置转换器生成 EPUB-lite（内存/复杂度更高） | KindleEar/kindly/reabble |
| P1 | **C7 设备 Web 设置页** | 手机浏览器改设置/管理文件/看状态（REST + 静态页），减少设备端 UI 工作量；与上传页同服务器 | CrossPoint Web settings UI |
| P1 | TF 热插拔书源 | 插卡自动探测更新书架/文件管理；拔卡显式失效重挂 | kiikoread |
| P2 | **C4 手机朗读接力** | BLE GATT 服务：当前页文本/书名/进度推送手机，手机 TTS 朗读；"听到哪读到哪"回传进度——**补偿无音频硬件的独家玩法** | 自研（社区无同款，差异化点） |
| P2 | **C5 截图分享** | 帧缓冲→BMP→PAN 上传手机/存 U 盘；锁屏拼贴生成分享图 | CrossPoint 截图 + reMarkable 分享生态 |
| P2 | **C6 墨水屏仪表盘** | 天气（已有 PAN 天气页基础）+ 时钟 + 日历 + 待办/书摘面板；RTC 定时刷新，深睡间隙更新；可选"胸牌模式" | kindle-dash/Badger2040/PapyriX 时钟 |
| P2 | OPDS 目录浏览 | Atom 解析 + 分页下载（Calibre-Web/自建书库），PAN 低带宽限速显示 | CrossPoint OPDS |
| P2 | LocalSend 接收 | PAN 上实现 LocalSend 协议子集（HTTPS + 发现），手机 App 直发；协议重，最后评估 | PapyriX LocalSend |

### 6.3 架构模块图（文字）

```text
┌──────────────────────────── HCPU ────────────────────────────┐
│ UI 层：A/B 页面 + ★InboxPage(推送收件箱/晨报分类)              │
│  +★NetStatusPage(连接状态/二维码/PIN) +★DashboardPage(仪表盘)  │
│  +★TransferPage(上传进度/文件管理)                             │
├───────────────────────────────────────────────────────────────┤
│ ★网络服务域（C 核心，独立任务组，用完即关）                     │
│  NetAgent     PAN 连接状态机/重试/功耗窗口/与 HID 互斥          │
│  HttpServer   上传(multipart流式写NAND)/文件管理/设置REST/状态  │
│               PIN 鉴权；连接窗口外完全关闭                      │
│  RssAgent     订阅表 + RTC 定时拉取(成品EPUB优先) + 入库         │
│  ImportWatch  /incoming(MSC) + TF 热插拔 → LibraryIndex         │
│  InboxStore   推送/晨报/稍后读分类，按日期归档目录               │
│  GattRelay    (P2) 页面文本/进度 → 手机；进度回传               │
│  SyncAgent    (B 共用) kosync 低频进度同步                      │
├───────────────────────────────────────────────────────────────┤
│ 服务层/引擎层/驱动层：同 A/B；文件系统互斥锁                    │
│  （MSC 模式 ↔ HttpServer ↔ RssAgent 三方互斥，绝不并发写 FAT）  │
└───────────────────────────────────────────────────────────────┘
 手机/PC 侧（★新增生态件）：
  浏览器推送插件（Readability+JSZip，send-to-x4 改造）
  自托管内容服务（KindleEar/kindly，RSS→EPUB 预编译，可选）
  手机 TTS 接力页（GATT 文本接收 + 系统 TTS，P2）
```

### 6.4 存储与内存预算（相对 A 的增量）

**PSRAM 增量**

| 项 | 典型 | 峰值 | 说明 |
|---|---:|---:|---|
| PAN/HTTP 服务器 | 64KB | 128KB | 2 连接 × 缓冲 + 静态页 |
| 上传流缓冲 | 32KB | 64KB | 流式写 NAND，不整文件驻留 |
| RSS 拉取/解析 | 64KB | 512KB | 成品 EPUB 路线只走文件下载；设备端解析路线才到 512KB |
| GATT 文本缓冲 | 16KB | 64KB | 单页文本分片 |
| **C 峰值合计（含 A 峰值）** | | **~14MB** | 网络活跃时暂停后台排版/释放封面缓存 |

**NAND 增量**：推送收件箱/晨报在书籍区内划 ≤10MB 配额（按日期目录，超配额提示清理）；订阅表/传输日志 <1MB。其余同 A。

**带宽预算（PAN 实测前按保守估计）**：BLE PAN 有效吞吐按 20–100KB/s 规划——1MB EPUB 约 10–50s，3MB 约 30–150s。对策：上传/下载进度条（分钟级局刷）、断点续传（HTTP Range）、大文件引导走 USB/TF、RSS 成品控制在 ≤500KB/期（纯文字 + 小图）。

### 6.5 风险与对策

| 风险 | 等级 | 对策 |
|---|---|---|
| PAN 初始化失败（已知待查） | 高 | **C0 专项前置**，不解决不启动 C1+；连接状态机 + 失败回退 UI 提示 |
| 手机 BT 共享网络兼容性 | 高 | iOS/Android 主流机型矩阵实测（BT  tethering 开关路径差异）；设备端显示连接引导页 + 二维码；失败兜底 USB/TF |
| 低带宽传书体验 | 中 | 进度/续传/大文件分流提示；插件离线队列（send-to-x4 模式） |
| HTTP 服务器安全 | 中 | PIN 配对码 + 仅 PAN 链路监听 + 连接窗口限时；上传文件名清洗（8.3/UTF-8 白名单） |
| 文件系统并发竞争 | 高 | MSC/HTTP/RSS/ImportWatch 全局互斥锁；MSC 插入即停网络服务（kiikoread：传书忙碌保持网络的反向纪律——我们选择"U 盘优先"） |
| 网络功耗 | 中 | 用完即关；RTC 定时批量（晨报每天 1–2 次连接窗口）；连接期间暂停深睡计时 |
| RSS 设备端解析内存 | 中 | 首选服务端预编译（KindleEar 路线），设备端解析仅备选且限流 |
| 插件维护成本 | 低 | 基于 send-to-x4 MIT 代码改造，只改目标地址/协议适配层 |
| GATT 朗读接力手机侧生态 | 中 | P2；先做 Web 页面（手机浏览器连 GATT 需 Web Bluetooth，兼容性受限）或简单 App；不承诺 iOS 全支持 |

### 6.6 分期路线（估算，可与 B 并行）

- **C0（1–2 周）**：PAN 稳定性专项 + 连接状态机 + 功耗窗口。验收：连续 50 次连接/断开无死锁；待机电流不受网络模块拖累。
- **C1（3–4 周）**：PAN 上传页 + MSC 自动导入 + TF 热插拔 + 传输进度 UI。验收：手机 BT 共享 → 浏览器拖书 → 自动入库可读；U 盘拷书退出即上架。
- **C2（2–3 周）**：浏览器推送插件 + 收件箱分类 + 离线队列。验收：网页一键推送 <60s 入库（1MB 文章）。
- **C3（3–4 周）**：RSS 晨报（先接 KindleEar/kindly 成品，后评估设备端解析）+ RTC 定时窗口。验收：每早自动收到当日晨报 EPUB。
- **C4（可选，4+ 周）**：仪表盘 + 截图分享 + GATT 朗读接力 + OPDS。逐项独立验收，不捆绑。

---

## 7. 三版对比与推荐

| 维度 | A 精简稳定 | B 完整体验 | C 差异化 |
|---|---|---|---|
| 功能量 | ~16 项 | A + ~18 项 | A + ~11 项（与 B 正交） |
| 工程量（估算） | 6–8 周 | A + 17–24 周 | A + 9–13 周（C0–C3） |
| 体验上限 | 可靠日常阅读 | 对齐 kiikoread/CrossPoint，中文体验第一梯队 | 推送/晨报/朗读接力独家玩法 |
| 主要风险 | FAT/电源/升级 | 范围/内存峰值/竖排引擎 | PAN 稳定性/手机兼容性 |
| 硬件依赖 | 全部现成 | BLE 双角色需验证 | PAN 必须先修稳 |
| 可独立交付 | ✓ | ✓（含 A） | ✓（含 A，可与 B 并行） |

**推荐：B 为主线，A 为其第一期基线，C1/C3 作为 B 后期扩展包并入。**

理由：
1. A 是任何路线的不可跳过地基（进度/锁屏/电源/升级/传书），单独交付 A 只是"半成品商业化"。
2. B 的功能清单全部有 MCU 级存在性证明（kiikoread/CrossPoint 在更弱硬件上跑通），我们 16MB PSRAM + 双 M33 没有算力借口；风险集中在范围管理，用四期门禁 + P2 可砍控制。
3. C 的 PAN 传书/RSS 是"无 WiFi"定位下最锋利的差异化，且与 B 共享 NetAgent/HttpServer/UpdateAgent 基础设施；但 C0（PAN 稳定性）是硬前置，不宜作为第一交付物。
4. 落地顺序建议：**A1→A2→A3 →（C0→C1 与 B1 并行）→ B2→B3 → C2→C3 → B4/C4 选做**。这样第 8–10 周即有"稳定阅读 + 手机传书"的最小可卖版本，第 20 周左右达到中文体验第一梯队。
5. 若只能保一个版本：保 **A + C1**（稳定 + 手机传书），砍 B 的输入法/竖排/PDF，这是性价比最高的底线。

---

## 8. 调研来源

抓取日期 2026-12-05，方式：GitHub REST API（api.github.com）README/文档抓取 + GitHub 仓库搜索 + 本地参考项目文档。

**Linux 级阅读器与生态**
- KOReader：https://github.com/koreader/koreader
- awesome-koreader（插件/同步服务器清单）：https://github.com/ruiribeiro04/awesome-koreader
- KOReader 官方同步服务器：https://github.com/koreader/koreader-sync-server
- KoInsight（统计面板 + kosync）：https://github.com/GeorgeSG/KoInsight
- Plato：https://github.com/baskerville/plato
- InkBox：https://github.com/Szybet/inkbox （org：https://github.com/Kobo-InkBox）
- PineNote Debian 镜像：https://github.com/PNDeb/pinenote-debian-image
- awesome-reMarkable（启动器/推送/云工具清单）：https://github.com/reHackable/awesome-reMarkable
- rePub（网页→EPUB 插件）：https://github.com/hafaio/repub
- rss2remarkable：https://codeberg.org/akselmo/rss2remarkable
- url2epub（Telegram 推书）：https://github.com/fishy/url2epub

**Kindle 越狱社区**
- KindleModding 文档站：https://github.com/KindleModding/kindlemodding.github.io
- LanguageBreak 越狱：https://github.com/notmarek/LanguageBreak
- KindleFetch（设备直接下书）：https://github.com/justrals/KindleFetch
- kindle-dash（低功耗仪表盘）：https://github.com/pascalw/kindle-dash
- tailscale_kual（KUAL 扩展示例）：https://github.com/mitanshu7/tailscale_kual

**MCU/RTOS 级阅读器**
- CrossPoint Reader：https://github.com/crosspoint-reader/crosspoint-reader
- PapyriX：https://github.com/bigbag/papyrix-reader
- pulp-os：https://github.com/hansmrtn/pulp-os
- EPub-InkPlate：https://github.com/turgu1/EPub-InkPlate
- The Open Book：https://github.com/joeycastillo/The-Open-Book
- libros（Open Book 固件）：https://github.com/joeycastillo/libros
- atomic14 diy-esp32-epub-reader（本项目祖先）：https://github.com/atomic14/diy-esp32-epub-reader
- CrossInk（CrossPoint UX 分支）：https://github.com/uxjulia/CrossInk
- OnePage Reader：https://github.com/MoveCall/onepage-reader
- kiikoread / read-pico-reader（本地参考，rc99）：https://github.com/wegooo-cell/read-pico-reader ；上游官方示例：https://github.com/MindReset/read_pico_firmware ；本地文档：`D:\code\read-pico-reader-main\README.zh-CN.md`

**内容通道/推送/RSS**
- KindleEar：https://github.com/cdhigh/KindleEar
- send-to-x4：https://github.com/Xatpy/send-to-x4
- kindly-rss-reader：https://github.com/nicoan/kindly-rss-reader
- reabble：https://reabble.com
- epub-to-xtc-converter（预渲染格式转换）：https://github.com/bigbag/epub-to-xtc-converter
- epubkit（EPUB 优化器）：https://github.com/b1rdmania/epubkit

**驱动/MicroPython/同芯片社区**
- epdiy：https://github.com/vroland/epdiy
- Badger2040（MicroPython 墨水屏胸牌）：https://github.com/pimoroni/badger2040
- altoids-ereader（MicroPython Pico 2 W 阅读器）：https://github.com/ilina03/altoids-ereader
- helios-sf32（SiFli SF32LB52 LVGL 手表）：https://github.com/fbiego/helios-sf32
- openwalkietalkie（SF32LB52 Rust/embassy）：https://github.com/conol-ai/openwalkietalkie

**本地事实依据**
- 现有 UI/渲染链路事实：`D:\code\EPD_Reader\epdiy-epub\docs\ui_architecture.md`
- 新 UI 页面栈接口：`D:\code\EPD_Reader\epdiy-epub\src\ui\ui_app.h`
- book2 移植层（stb_truetype/book_layout/book_txt，已编译未接线）：`D:\code\EPD_Reader\epdiy-epub\src\book2\`
- 项目 README（旧状态机功能基线）：`D:\code\EPD_Reader\epdiy-epub\README.md`

> 注：本环境 WebSearch/WebFetch 受网络策略限制，未能抓取 KOReader User Guide 全文、CrossPoint USER_GUIDE.md 与 kiikoread CHANGELOG 细节；相关功能描述以各项目 README 与本地参考文档为准，星数为 2026-12-05 GitHub 搜索快照。
