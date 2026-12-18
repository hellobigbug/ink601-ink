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

/* 当前左右页边距（px），供新 UI 映射触控区域 */
int reading_settings_get_margin(void);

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
float reading_settings_get_edge_gamma(void);
int reading_settings_get_stroke_fine(void);
void reading_settings_step_stroke_fine(int dir);
/* 正文阅读线：0 无，1 虚线，2 点线 */
int reading_settings_get_reading_line(void);
void reading_settings_step_reading_line(int dir);
/* 原书样式：保留 EPUB 自带加粗、斜体、居中等样式 */
int reading_settings_get_original_style(void);
void reading_settings_toggle_original_style(void);
/* 1=阅读页使用用户字体，0=UI 使用内置字体 */
void reading_settings_use_reader_face(int reader);
const char *reading_settings_get_font_name(void);
void reading_settings_step_size(int dir);
void reading_settings_step_spacing(int dir);
void reading_settings_step_margin(int dir);
void reading_settings_step_bold(int dir);
void reading_settings_step_letter(int dir);
void reading_settings_step_para(int dir);
void reading_settings_step_font(int dir);
void reading_settings_set_font(int idx);   /* 按字体索引直接选择（字体列表用） */
int  reading_settings_get_font_count(void);
int  reading_settings_get_font_index(void);
void reading_settings_commit(Renderer *renderer);
/* 预览/确认暂存：进入设置页时快照，取消时恢复，不提前应用到正文 */
void reading_settings_snapshot(int out[14]);
void reading_settings_restore(const int in[14]);

#endif /* READING_SETTINGS_H */
