/* ink_config.h —— 硬件事实与可调参数
 *
 * 这里的每一个地址/引脚/阈值都来自逆向成果与 datasheet，属于「不可改的硬件事实」
 * （总览 P1）。把它们集中在一处，是为了让「改参数」和「改硬件事实」在 review 时
 * 能一眼分开：带 HW_ 前缀的是硬件事实，改它必须同步改板级；其余是可调参数。
 */
#ifndef INK601_INK_CONFIG_H
#define INK601_INK_CONFIG_H

#include "ink601/ink_types.h"

/* ---------------- 平台选择 ----------------
 * 构建系统必须恰好定义其中一个：
 *   -DINK_HOST          主机侧（跑单元测试 / demo）
 *   -DINK_TARGET_SF32   SiFli SF32LB52X 目标
 */
#if defined(INK_HOST) && defined(INK_TARGET_SF32)
#error "INK_HOST 与 INK_TARGET_SF32 不能同时定义"
#endif
#if !defined(INK_HOST) && !defined(INK_TARGET_SF32)
#error "必须定义 INK_HOST 或 INK_TARGET_SF32"
#endif

/* ---------------- SoC / 时钟 ---------------- */
#define INK_HW_SOC_NAME "SiFli SF32LB52X"
#define INK_HW_HCPU_HZ 240000000u
#define INK_HW_LCPU_HZ 24000000u
#define INK_HW_CORE_COUNT 2

/* ---------------- SRAM ----------------
 * 链接脚本只用 400 KB，其余留给 BootROM / LCPU / 栈扩展（ADR-16）。
 * IRAM_RET 的「运行地址 ≠ 文件偏移」是原厂踩过的坑：链接脚本必须显式 AT>。 */
#define INK_HW_IRAM0_BASE 0x20000000u
#define INK_HW_IRAM0_SIZE (260u * 1024u)
#define INK_HW_IRAM_RET_BASE 0x20041240u
#define INK_HW_IRAM_RET_SIZE (135u * 1024u)
#define INK_HW_IRAM_RET_FILE_OFF 0x002C6E90u /* 原厂镜像中该段的加载偏移 */
#define INK_HW_IRAM1_BASE 0x20062FC0u
#define INK_HW_IRAM1_SIZE (4u * 1024u)
#define INK_SRAM_LINK_BUDGET (400u * 1024u)

/* ---------------- Flash / PSRAM ---------------- */
#define INK_HW_FLASH_XIP_BASE 0x10000000u
#define INK_HW_PSRAM_BASE 0x60360000u
#define INK_HW_PSRAM_SIZE (16u * 1024u * 1024u)
#define INK_HW_PSRAM_OPI_LINES 8u
#define INK_HW_PSRAM_HZ 144000000u

/* ---------------- SPI NAND ---------------- */
#define INK_HW_NAND_SIZE (128u * 1024u * 1024u)
#define INK_HW_NAND_PAGE_SIZE 4096u
#define INK_HW_NAND_BLOCK_SIZE (128u * 1024u)
#define INK_HW_NAND_PLANES 2u
#define INK_HW_NAND_JEDEC_ID0 0x01u
#define INK_HW_NAND_JEDEC_ID1 0x15u
#define INK_HW_NAND_JEDEC_ID2 0x01u

/* ---------------- 面板 YZC085 ----------------
 * 物理 758 宽 × 1032 行，可视 758 × 1024（多出的 8 行是驱动要求的哑行）。
 *
 * 「1032」是**物理行数**，不是行步进。原厂反汇编里的 `add.w r5,r5,#1032`
 * 与 `mov.w r3,#1032`（传输长度）说的都是行数；行步进等于面板宽度 758 px。
 * 早期把 1032 当行步进会让画布寻址范围算成 1024×1032/2 = 528,384 B，
 * 与真实帧长 391,128 B 矛盾，主机上表现为 ink_canvas_clear 堆越界。
 * 帧缓冲按物理行数分配，送显时不需要做行搬移。 */
#define INK_HW_PANEL_NAME "YZC085"
#define INK_HW_PANEL_PHYS_W 758
#define INK_HW_PANEL_PHYS_H 1032
#define INK_HW_PANEL_VISIBLE_W 758
#define INK_HW_PANEL_VISIBLE_H 1024
#define INK_HW_PANEL_STRIDE_PX 758
#define INK_HW_PANEL_GRAY_LEVELS 16
#define INK_HW_PANEL_BPP 4
#define INK_HW_PANEL_VCOM_MV 1050

/* 1 帧 = 758 × 1032 / 2 = 391128 B；行步进 758 px = 379 B/行（ADR-03）。 */
#define INK_FB_BYTES ((size_t)INK_HW_PANEL_PHYS_W * (size_t)INK_HW_PANEL_PHYS_H / 2u)
#define INK_FB_ROW_BYTES ((size_t)INK_HW_PANEL_STRIDE_PX / 2u)
#define INK_FB_COUNT 2u

/* ---------------- 外设基址 ---------------- */
#define INK_HW_RTC_BASE 0x500CB000u
#define INK_HW_PMU_BASE 0x500C0000u
#define INK_HW_LCDC_BASE 0x50008000u
#define INK_HW_EZIP_BASE 0x50006000u
#define INK_HW_CRC_BASE 0x50048000u
#define INK_HW_GPADC1_CH_BATTERY 7u

/* ---------------- 引脚 ---------------- */
#define INK_HW_PIN_TOUCH_IRQ 26u   /* PA26 */
#define INK_HW_PIN_CHARGER_INT 27u /* PA27，经 AW9523B 转发，直读无效 */
#define INK_HW_PIN_USB_DETECT 32u  /* PA32 */
#define INK_HW_PIN_FL_HWEN 33u     /* PA33 */
#define INK_HW_PIN_POWER_KEY 34u   /* PA34，唯一按键 */
#define INK_HW_PIN_HALL 44u        /* PA44，霍尔 AH8132 */

/* ---------------- I2C ---------------- */
#define INK_HW_I2C_BUS_TOUCH 1u
#define INK_HW_I2C_BUS_MISC 3u
#define INK_HW_I2C_ADDR_TOUCH 0x5Du   /* GT6972 */
#define INK_HW_I2C_ADDR_EPD_PMIC 0x18u /* FP9931：EPD PMIC + 温度 */
#define INK_HW_I2C_ADDR_AW9523B 0x59u  /* GPIO 扩展 */
#define INK_HW_I2C_ADDR_LM3630A 0x36u  /* 契约未给出，取 LM3630A 默认 7 位地址 */

/* ---------------- 前光 LM3630A（ADR-08） ---------------- */
#define INK_HW_BL_REG_CH0 0x03u /* 冷白 */
#define INK_HW_BL_REG_CH1 0x04u /* 暖白 */
#define INK_HW_BL_LEVEL_MAX 255u
#define INK_BL_BRIGHT_MAX 100u
#define INK_BL_CT_MAX 100u /* 0=全暖 100=全冷 */
/* gamma 以「十分之一」为单位存储：6 表示 0.6。选十分之一而不是百分之一，
 * 是因为整数幂运算的分母越小，Q16 定点误差越小。 */
#define INK_BL_GAMMA_DEFAULT_TENTHS 6u
#define INK_BL_GAMMA_MIN_TENTHS 2u
#define INK_BL_GAMMA_MAX_TENTHS 15u

/* ---------------- 电池（ADR-09） ---------------- */
#define INK_HW_BATT_MAH 2000u
#define INK_BATT_CURVE_LEN 101u
#define INK_BATT_MV_FULL 4190u
#define INK_BATT_MV_EMPTY 3480u
#define INK_BATT_MV_SHUTDOWN 3479u
#define INK_BATT_SHUTDOWN_HYST_MV 60u
#define INK_BATT_MV_LOW 3655u
#define INK_BATT_LOW_HYST_MV 80u
#define INK_BATT_MV_CHARGE_FULL 4158u
#define INK_BATT_SAMPLE_COUNT 3u
#define INK_BATT_AVG_WINDOW 8u
#define INK_BATT_LOG_THROTTLE_MS 500u
#define INK_HW_CHARGE_CC_SHUTDOWN 0x41u
#define INK_HW_CHARGE_STATUS_MAGIC 0x11000000u

/* ---------------- PMU / 唤醒（ADR-07） ---------------- */
#define INK_HW_PMU_SLEEP_LIGHT 1u
#define INK_HW_PMU_SLEEP_DEEP 2u
#define INK_HW_PMU_SLEEP_STANDBY 3u
#define INK_HW_PMU_AON_WAKE_REG0 0x500C0020u /* 唤醒源 0-15：位图 */
#define INK_HW_PMU_AON_WAKE_REG1 0x500C0028u /* 唤醒源 16-20：3bit 字段 */
#define INK_HW_PMU_AON_SRC_MAX 20u
#define INK_HW_PMU_AON_SRC_BITMAP_MAX 15u
/* 关键硬件事实：PA26（触摸 IRQ）不在 AON 唤醒源 0-20 内。
 * 因此 standby 态触摸无法唤醒，这是原厂同样存在的物理限制。 */
#define INK_HW_TOUCH_WAKE_IN_STANDBY 0

/* AON 唤醒源编号（仅列固件实际用到的） */
#define INK_AON_SRC_RTC 0u
#define INK_AON_SRC_HALL 1u
#define INK_AON_SRC_POWER_KEY 2u
#define INK_AON_SRC_BLE 3u
#define INK_AON_SRC_LPTIM 4u
#define INK_AON_SRC_CHARGER 5u
/* 触摸（PA26）**没有**对应的 AON 唤醒源编号：它不在 0-20 范围内。
 * 定义这个「非法编号」是为了让代码能显式表达「请求触摸唤醒源 → 必然失败」，
 * 把硬件事实留在运行期行为里，而不只是注释里。 */
#define INK_AON_SRC_TOUCH 0xFFu

/* 超时阶梯（毫秒），全部存 NVM 可调 */
#define INK_PM_T_LIGHT_MS 2000u
#define INK_PM_T_DEEP_MS 30000u
#define INK_PM_T_STANDBY_MS 120000u
#define INK_PM_T_HIBERNATE_MS 3600000u

/* ---------------- 波形（ADR-03/14） ---------------- */
#define INK_WAVE_MAGIC 0xE9D7AB1Eu
#define INK_WAVE_VERSION 0x11u
#define INK_WAVE_ZONE_COUNT 14u
#define INK_WAVE_HEADER_BYTES 24u
#define INK_WAVE_ZONE_ENTRY_BYTES 16u
#define INK_WAVE_FRAME_BYTES 64u
#define INK_WAVE_LUT_ENTRIES 256u
#define INK_WAVE_MAX_FILE_BYTES (128u * 1024u)
#define INK_WAVE_DRV_FULL 2u    /* tableA = 全刷 */
#define INK_WAVE_DRV_PARTIAL 3u /* tableB = 局刷 */

/* ---------------- 残影预算（ADR-04） ---------------- */
#define INK_GHOST_BLOCK_PX 8
#define INK_GHOST_COLS 95
#define INK_GHOST_ROWS 128
#define INK_GHOST_BLOCKS (INK_GHOST_COLS * INK_GHOST_ROWS) /* 12160 */
#define INK_GHOST_G_FULL 96u
#define INK_GHOST_G_MEAN 48u
#define INK_GHOST_N_FULL 64u
#define INK_GHOST_K_TEMP_BASE_X10 10u /* 1.0 */
#define INK_GHOST_K_TEMP_COLD_X10 15u /* 1.5 */
#define INK_GHOST_COLD_TEMP_C 5

/* ---------------- 画布 ---------------- */
#define INK_CANVAS_MAX_DIRTY 8u

/* ---------------- 排版（ADR-05） ---------------- */
#define INK_FONT_SIZE_MIN 8u
#define INK_FONT_SIZE_MAX 128u
#define INK_KINSOKU_TOLERANCE_PX 20
#define INK_UI_GRID_PX 8
#define INK_UI_MARGIN_DEFAULT 32
#define INK_UI_TOUCH_MIN_PX 56

/* ---------------- 排版参数扩展（ADR-20） ----------------
 * 字重微调以 1/16 px 为单位：存 −32..+32 就是 −2..+2 px。
 * 选 1/16 而不是 0.1 px，是因为 FreeType 的 outline embolden 以 26.6 定点
 * 表示（1/64 px），1/16 px 能在定点域里精确表示，不会在往返读写后漂移。 */
#define INK_WEIGHT_ADJ16_MIN (-32)
#define INK_WEIGHT_ADJ16_MAX 32
#define INK_WEIGHT_ADJ16_STEP 1
#define INK_WEIGHT_ADJ16_PER_PX 16
#define INK_LETTER_SPACING_MIN (-15)
#define INK_LETTER_SPACING_MAX 15
/* 段距只允许 11 档（ADR-20），中间档是 25% —— 这不是「把已有段距重置为 25%」，
 * 而是滑条的中位档位，UI 文案必须写清。 */
#define INK_PARA_SPACING_STEPS 11u
#define INK_PARA_SPACING_DEFAULT_PCT 25u
#define INK_INDENT_CHARS_MAX 3u
#define INK_INDENT_ADJ_MIN (-100)
#define INK_INDENT_ADJ_MAX 100
/* 页边距四边独立（ADR-20），步长 8 px。上限 128 是为了让 758 px 宽的屏
 * 至少还剩得下一行字 —— 边距再大就不是「页边距」而是「只剩边框」了。 */
#define INK_MARGIN_STEP_PX 8
#define INK_MARGIN_MIN_PX 0
#define INK_MARGIN_MAX_PX 128

/* ---------------- 字形缓存（ADR-06） ---------------- */
#define INK_FONT_CACHE_BYTES (2u * 1024u * 1024u)
#define INK_FONT_CACHE_SLOTS 256u

/* ---------------- 单书元数据（ADR-14） ---------------- */
#define INK_META_MAX_BOOKMARKS 64u /* 原厂 32 条，INK601 翻倍 */
#define INK_META_MAX_NOTES 32u
#define INK_META_NOTE_LEN 48u
#define INK_META_TEXT_LEN 128u
#define INK_META_MAX_BYTES 16384u

/* ---------------- UI / 应用（ADR-11/12） ---------------- */
#define INK_SCENE_STACK_MAX 6u
#define INK_UI_GRAY_LEVELS 16u

/* ---------------- 首页组件桌面（ADR-17） ---------------- */
#define INK_HOME_SIGNATURE_MAX 24u
/* 天气数据超过这个秒数就当过期：手机代理可能已经断开，但缓存还在。 */
#define INK_HOME_WEATHER_STALE_S 3600u

/* ---------------- 书架（ADR-18） ---------------- */
#define INK_LIB_GRID_PER_PAGE 9u
#define INK_LIB_LIST_PER_PAGE 4u

/* ---------------- 快捷面板（ADR-22） ---------------- */
/* 圆钮直径：≥ 56 px 触控下限（ADR-11），取 96 让四个圆在 758 px 宽上不挤。 */
#define INK_QP_BTN_DIAMETER 96
#define INK_QP_BTN_GAP 40
#define INK_QP_PANEL_TOP 24
#define INK_QP_FL_STEPS 5u /* 前光快捷档：0/25/50/75/100 */

/* ---------------- 锁屏（ADR-19） ---------------- */
/* 运行期缓存的壁纸文件名长度上限（不是 NVM 里的存储形态）。 */
#define INK_LOCKSCREEN_WALLPAPER_MAX 32u
/* 壁纸在 NVM 里的存储形态 = 图片序号(u16) + 文件名 CRC32(u32) = 6 B。
 *
 * 为什么不是路径也不是文件名：NVM KV 单值上限是 32 B（INK_KV_MAX_VAL），
 * 而 "user/pictures/" 这个目录前缀本身已经占掉 14 B —— 剩下 18 B 装不下
 * 「带中文的壁纸文件名」，更装不下透明书封那种长名字。存路径字符串这条路
 * 从一开始就是死的，早期版本靠「只存文件名」绕过去，等于把「目录不会变」
 * 这个假设写进了 NVM 格式。
 *
 * 改成序号 + CRC 之后，NVM 里不再有任何来自文件系统的字符串：
 *   index     —— user/pictures 按**文件名字节序**排序后的第 index 项；
 *   name_crc  —— 该项文件名的 CRC32，用来防止目录增删后序号指到别的图上。
 * 解析时必须重新列举目录并核对 CRC；核对不上就按「没选壁纸」处理，绝不猜。
 * 代价是每次解析都要扫一次目录（几十个文件，SD/Flash 上可接受），
 * 换来的是 NVM 格式与文件系统布局彻底解耦。 */
#define INK_LOCKSCREEN_WALLPAPER_REF_BYTES 6u
/* 「没选壁纸」的序号哨兵。不用 0 是因为 0 是合法的第一张图。 */
#define INK_LOCKSCREEN_WALLPAPER_NONE 0xFFFFu
/* 一次扫描的目录项上限。超过就返回 INK_ERR_OVERFLOW，不静默截断：
 * 截断会让序号错位，把用户选的那张图换成另一张。 */
#define INK_LOCKSCREEN_WALLPAPER_SCAN_MAX 16u
/* 白底判定阈值：RGBA 三通道都不低于它才算「白」。留 8 的余量是因为
 * PNG 解码出来的纯白常常是 0xFE/0xFF 混杂，按 255 严格判会漏掉边缘。 */
#define INK_PNG_WHITE_THRESH_DEFAULT 248u

/* ---------------- 目录约定（ADR-23） ----------------
 * 约定优于配置：不做「设为书籍目录」这类自定义入口。
 * 用户把书丢进 user/books 就完事。
 *
 * ADR-23 的目录表只列了 5 个目录，但 ADR-14 明确把封面载体定在
 * `user/covers/<book_id>.inkc`，ink_lib_cover_path() 也一直在用它 ——
 * 「契约没列 ≠ 不存在」，封面目录在这里补齐，避免代码里再出现一份硬编码字符串
 * （同一个目录写两遍，迟早会有一处漏改）。 */
#define INK_DIR_BOOKS "user/books"
#define INK_DIR_FONTS "user/fonts"
#define INK_DIR_PICTURES "user/pictures"
#define INK_DIR_BACKUPS "user/backups"
#define INK_DIR_OTA "user/ota"
#define INK_DIR_COVERS "user/covers"

/* ---------------- 排版缓存的唯一权威源（ADR-05 × ADR-14 的冲突裁定） ----------------
 * ADR-05 说排版缓存落盘成独立的 `<book>.inkl`；ADR-14 说 `.inkmeta` 里有一份
 * type=1 排版缓存段。两处都存同一份数据时，「哪份是对的」没有定义，
 * 而排版缓存是那种「不一致也不会报错、只会让用户看到错位的页码」的数据。
 *
 * 裁定：**`.inkmeta` 内嵌的 type=1 段是唯一权威，独立 `.inkl` 文件废弃**。
 *   - 写：只写 `.inkmeta`（与进度、书签同一次原子写，掉电不会只丢一半）；
 *   - 读：`.inkmeta` 有 type=1 段 → 直接用；
 *         没有 → 回退读旧 `<book>.inkl`，**读成功后立刻迁进 `.inkmeta`**；
 *   - 迁移后不再写 `.inkl`，也不删它（删文件是导入/书架的职责，不该由缓存层做）。
 * 旧格式的字节定义见 ink_svc_meta.h 的 `INK_LAYOUT_LEGACY_*`（只读兼容）。 */

/* ---------------- 配置备份（ADR-23） ---------------- */
#define INK_BACKUP_FILE_NAME "ink601-settings.backup"
/* 备份容器复用 NVM 的 TLV 容器（魔数 INKV + 版本 + TLV + CRC32），
 * 这样魔数/版本/CRC 三种失败各自有既定错误码，不会自己再造一套。 */
#define INK_BACKUP_TLV_SETTINGS 0x0001u
#define INK_BACKUP_TLV_READ_INDEX 0x0002u
#define INK_BACKUP_TLV_BLE_BOND 0x0003u
/* 下面两个段类型**永远不会出现在导出里**，导入时见到就整份拒绝：
 * 书签/笔记属于书籍元数据，随 `.inkmeta` 走，不进配置备份。
 * 算式：64 本 × 64 书签 × 60 B = 245 KB，已经超过 INK_FS_MAX_FILE_BYTES(64 KB)，
 * 真要备份就只能砍到「一半书签」，那比不备份更糟。 */
#define INK_BACKUP_TLV_BOOKMARK 0x0004u
#define INK_BACKUP_TLV_NOTE 0x0005u
/* 阅读记录索引最多 64 本（= INK_LIB_MAX_BOOKS），单条 path ≤ 95 B。 */
#define INK_BACKUP_INDEX_MAX 64u
#define INK_BACKUP_MAX_BYTES 16384u

/* ---------------- 线程（ADR-13） ---------------- */
#define INK_THREAD_STACK_GUI 16384u
#define INK_THREAD_STACK_EPD 8192u
#define INK_THREAD_STACK_INPUT 4096u
#define INK_THREAD_STACK_SVC 16384u
#define INK_THREAD_STACK_PM 4096u
#define INK_THREAD_STACK_BLE 8192u
#define INK_GUI_FRAME_BUDGET_MS 12u

/* ---------------- OTA（ADR-15） ---------------- */
#define INK_OTA_MAGIC 0x504B4E49u /* 'INKP' 小端 */
#define INK_OTA_BLOCK_MAGIC 0x424B4E49u /* 'INKB' 小端 */
#define INK_OTA_BLOCK_BYTES 0x10000u
#define INK_OTA_SIG_BYTES 64u
#define INK_OTA_PUBKEY_BYTES 64u
#define INK_OTA_MAX_PARTS 8u

/* ---------------- 输入 ---------------- */
#define INK_EVQ_DEPTH 32u
#define INK_TOUCH_MAX_POINTS 2u
#define INK_SWIPE_MIN_DX 60
#define INK_SWIPE_MIN_DY 60
#define INK_TAP_MAX_MOVE 12
#define INK_LONG_PRESS_MS 600u

/* 主机侧 NAND 模拟窗口：只覆盖测试用得到的地址范围，避免在主机上开 128 MB。 */
#define INK_HOST_NAND_WINDOW_BASE 0x62000000u
#define INK_HOST_NAND_WINDOW_BYTES (512u * 1024u)

#endif /* INK601_INK_CONFIG_H */
