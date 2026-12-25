#pragma once

/* Read-pico 阅读核心的板级能力配置，按 BC-601 的实际硬件填写。 */
#define KIIKO_BOARD_METALIO47 0
#define KIIKO_PICO_RESCUE_LAYOUT 0

#define KIIKO_BOARD_PANEL_WIDTH 758
#define KIIKO_BOARD_PANEL_HEIGHT 1024

#define KIIKO_BOARD_CACHE_DIR "/sdcard/.ink601"
#define KIIKO_BOARD_COVER_CACHE_DIR KIIKO_BOARD_CACHE_DIR "/covers"

/* BC-601 为 16 MB PSRAM：给排版、字形与插图留出连续块。 */
/* 一页 36 号正文约有 500 个字形（每个约 1.4 KB，合计约 700 KB）。
 * 512 KB 的预算放不下整页，绘制时不断淘汰重光栅化，内存吃紧时分配失败，
 * 那个字就被跳过，页面上留下空白。给到 1.5 MB 可以完整装下一整页。 */
#define KIIKO_BOARD_TTF_CACHE_LIMIT_KB 1536
#define KIIKO_BOARD_TTF_CACHE_MID_KB 1024
#define KIIKO_BOARD_TTF_CACHE_PRESSURE_KB 320
#define KIIKO_BOARD_PAGE_CACHE_SLOTS 2
#define KIIKO_BOARD_PAGE_CACHE_MAX_KB 512
#define KIIKO_BOARD_ZIP_PREFETCH_KB 0

#define KIIKO_BOARD_CACHE_PSRAM_RESERVE_KB 2048
#define KIIKO_BOARD_CACHE_BLOCK_RESERVE_KB 1024

/* 字体外置（2026-12-21）。KIIKO_FONT_EXTERNAL 由 board.conf 注入 rtconfig.h，
 * 未定义时按 0（内嵌）处理。开启后黑体从 NAND assets 文件加载，宋体仍内嵌兜底。
 * 黑体暂存区生产时刷入，首次启动拷成下面这个文件。 */
#define KIIKO_SANS_ASSET_PATH "/cache/fonts/sans.ttf"
#define KIIKO_FONTSTAGE_ADDR  0x66000000u  /* NAND 基址 0x62000000 + fontstage 偏移 0x4000000 */
