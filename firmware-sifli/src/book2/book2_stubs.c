/* book2 最小桩集合。
 * ttf_font_open_mem / ttf_font_close_embedded 已由真实 ttf_font.c 提供；
 * book_image_dimensions 已由 book_image_header.c（纯头部解析）提供。 */
#include "settings.h"

/* settings 桩：系统字体先用内建 DroidSansFallback；字体目录沿用目标仓库 /fonts。
 * 后续接线时改由 reading_settings 提供真实值。 */
const char* app_settings_font_path(void){ return "builtin"; }
const char* app_settings_fonts_dir(void){ return "/fonts"; }