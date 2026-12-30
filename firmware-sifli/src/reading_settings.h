/**
 * @file reading_settings.h
 * @brief 阅读设置页面 — 字体、字号、行距、边距调节（含持久化）
 */
#ifndef READING_SETTINGS_H
#define READING_SETTINGS_H

#include "../Renderer/Renderer.h"
#include "boards/controls/Actions.h"

/* 应用当前设置（字体、字号、行距、边距） */
void reading_settings_apply(Renderer *renderer);

/* 持久化：保存当前设置到 TF 卡 */
void reading_settings_save(void);
void reading_settings_save_deferred(void);   /* 标记待落盘，主循环刷屏后统一写入 */
void reading_settings_flush_save(void);

/* 持久化：从 TF 卡加载设置并应用（启动时调用，含 fallback） */
void reading_settings_load(Renderer *renderer);

/* 页边距（px）：上/下/左/右各自独立，范围 0..100 */
int reading_settings_get_margin_top(void);
int reading_settings_get_margin_bottom(void);
int reading_settings_get_margin_left(void);
int reading_settings_get_margin_right(void);
int reading_settings_get_margin(void);   /* 兼容旧调用：返回左边距 */

/* 刷新模式持久化（独立文件 /refresh.cfg） */
extern "C" void app_save_refresh_period(int value);
extern "C" int  app_load_refresh_period(int def_value);
/* 同上；*legacy=1 表示文件是旧固件写的（没有版本号），供默认值迁移判断 */
extern "C" int  app_load_refresh_period_ex(int def_value, int *legacy);

/* 新 UI 内联设置 API（工具栏步进器） */
int reading_settings_get_size(void);
int reading_settings_get_spacing(void);
int reading_settings_get_bold(void);
int reading_settings_get_letter(void);   /* 字间距 px */
int reading_settings_get_para(void);     /* 段距（行高百分比） */
int reading_settings_get_book_images(void);  /* 书内图片 0/1 */
int reading_settings_get_immersive(void);    /* 全屏沉浸 0/1 */
void reading_settings_toggle_book_images(void);
void reading_settings_toggle_immersive(void);
/* 阅读清晰度：抗锯齿开关、字缘浓淡（0浓墨/1标准/2锐利）、笔画微调(-8..+8，每档1/16px) */
int reading_settings_get_antialias(void);
void reading_settings_toggle_antialias(void);
int reading_settings_get_edge(void);
void reading_settings_step_edge(int dir);
void reading_settings_set_edge(int edge);
float reading_settings_get_edge_gamma(void);
int reading_settings_get_stroke_fine(void);
void reading_settings_step_stroke_fine(int dir);
/* 正文阅读线：0 无，1 虚线，2 点线 */
int reading_settings_get_reading_line(void);
void reading_settings_step_reading_line(int dir);
void reading_settings_set_reading_line(int line);
/* 原书样式：保留 EPUB 自带加粗、斜体、居中等样式 */
int reading_settings_get_original_style(void);
void reading_settings_toggle_original_style(void);
void reading_settings_set_original_style(int on);
/* 1=阅读页使用用户字体，0=UI 使用内置字体 */
void reading_settings_use_reader_face(int reader);
const char *reading_settings_get_font_name(void);
void reading_settings_step_size(int dir);
void reading_settings_step_spacing(int dir);
/* 段首缩进：段首空几个字（0 / 2 / 4） */
int reading_settings_get_indent(void);
void reading_settings_set_indent(int em);
/* 高级排版（源自 pico 的设置项）：标题对齐 0左/1中/2右；首行缩进像素微调 -100..100；左右等边距 */
int reading_settings_get_heading_align(void);
void reading_settings_set_heading_align(int align);
int reading_settings_get_indent_adjust(void);
void reading_settings_set_indent_adjust(int px);
void reading_settings_step_indent_adjust(int dir);
int reading_settings_get_equal_margins(void);
void reading_settings_toggle_equal_margins(void);
/* 直接设值（阅读菜单的滑条 / 分段控件用；越界值自动收敛到最近一档） */
void reading_settings_set_size(int px);
void reading_settings_set_spacing(int x10);
void reading_settings_set_bold(int level);
void reading_settings_set_stroke_fine(int value);
void reading_settings_set_letter(int px);
void reading_settings_set_para(int pct);
void reading_settings_set_margins(int left, int right, int top, int bottom);
/* 排版预设：0 标准 / 1 紧凑 / 2 大字 / 3 网文；一次设置字号、行距、段距、缩进、边距 */
bool reading_settings_apply_preset(int preset);
int  reading_settings_match_preset(void);   /* 当前设置匹配的预设编号，-1 = 自定义 */
/* 档位数量与按百分比取档（滑条拖动用） */
int reading_settings_size_steps(void);
int reading_settings_spacing_steps(void);
int reading_settings_letter_steps(void);
int reading_settings_para_steps(void);
/* which: 0=上 1=下 2=左 3=右 */
void reading_settings_step_margin(int which, int dir);
void reading_settings_step_bold(int dir);
void reading_settings_step_letter(int dir);
void reading_settings_step_para(int dir);
void reading_settings_step_font(int dir);
void reading_settings_set_font(int idx);   /* 按字体索引直接选择（字体列表用） */
int  reading_settings_get_font_count(void);
int  reading_settings_get_font_index(void);
void reading_settings_commit(Renderer *renderer);
/* 预览/确认暂存：进入设置页时快照，取消时恢复，不提前应用到正文 */
void reading_settings_snapshot(int out[21]);
void reading_settings_restore(const int in[21]);

#endif /* READING_SETTINGS_H */
