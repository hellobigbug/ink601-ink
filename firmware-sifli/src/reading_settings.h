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

/* 持久化：从 TF 卡加载设置并应用（启动时调用，含 fallback） */
void reading_settings_load(Renderer *renderer);

/* 当前左右页边距（px），供新 UI 映射触控区域 */
int reading_settings_get_margin(void);

/* 刷新模式持久化（独立文件 /refresh.cfg） */
extern "C" void app_save_refresh_period(int value);
extern "C" int  app_load_refresh_period(int def_value);

/* 新 UI 内联设置 API（工具栏步进器） */
int reading_settings_get_size(void);
int reading_settings_get_spacing(void);
int reading_settings_get_bold(void);
const char *reading_settings_get_font_name(void);
void reading_settings_step_size(int dir);
void reading_settings_step_spacing(int dir);
void reading_settings_step_margin(int dir);
void reading_settings_step_bold(int dir);
void reading_settings_step_font(int dir);
void reading_settings_set_font(int idx);   /* 按字体索引直接选择（字体列表用） */
int  reading_settings_get_font_count(void);
int  reading_settings_get_font_index(void);
void reading_settings_commit(Renderer *renderer);

#endif /* READING_SETTINGS_H */
