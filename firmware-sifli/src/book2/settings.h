#pragma once
/* 最小桩：参考引擎 settings.h 里 ttf_font 用到的两个入口。
 * 后续接线时改由 reading_settings 提供真实值。
 * font_path 返回 "builtin"：系统字体先用内建 DroidSansFallback（epub_ttf_data）。 */
const char* app_settings_font_path(void);
const char* app_settings_fonts_dir(void);