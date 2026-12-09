/**
 * @file reading_settings.cpp
 * @brief 阅读设置模型 — 字体、字号、粗细、行距、边距（新 UI 工具栏/设置页消费）
 *
 * 旧 UI 的整页绘制与按键处理已删除；本模块只保留设置状态、
 * 步进 API（reading_settings_step_*）、应用/提交与持久化。
 *
 * 持久化方案：
 *   保存设置到 TF 卡 /settings.cfg（简单 key=value 文本文件）
 *   启动时加载，若字体不可用则 fallback 到 Default
 */

#include "reading_settings.h"
#include <rtthread.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <dfs_posix.h>

extern "C" {
#include "font_ft.h"
#include "font_manager.h"
}

/*==========================================================================
 * 配置文件路径
 *========================================================================*/

#define SETTINGS_FILE_PATH  "/settings.cfg"

/*==========================================================================
 * 设置项定义
 *========================================================================*/

/* 字号档位（像素） */
static const int FONT_SIZES[] = {24, 28, 32, 36, 40, 44, 48};
static const int FONT_SIZES_COUNT = sizeof(FONT_SIZES) / sizeof(FONT_SIZES[0]);

/* 加粗等级 */
static const int BOLD_LEVELS[] = {0, 1, 2};
static const int BOLD_LEVELS_COUNT = sizeof(BOLD_LEVELS) / sizeof(BOLD_LEVELS[0]);
static const char *BOLD_NAMES[] = {
    "\xe6\xad\xa3\xe5\xb8\xb8",    /* 正常 */
    "\xe4\xb8\xad\xe7\xb2\x97",    /* 中粗 */
    "\xe7\xb2\x97\xe4\xbd\x93"     /* 粗体 */
};

/* 行距档位（x10，避免浮点，10 = 1.0x, 12 = 1.2x） */
static const int LINE_SPACINGS[] = {10, 12, 14, 16, 18, 20};
static const int LINE_SPACINGS_COUNT = sizeof(LINE_SPACINGS) / sizeof(LINE_SPACINGS[0]);

/* 边距档位（像素） */
static const int MARGINS[] = {5, 8, 11, 14, 17, 20};
static const int MARGINS_COUNT = sizeof(MARGINS) / sizeof(MARGINS[0]);

/* 当前状态 */
static int g_font_type_idx = 0;
static int g_font_size_idx = 0;
static int g_bold_idx = 0;
static int g_line_spacing_idx = 1;
static int g_margin_idx = 1;
static bool g_settings_changed = false;
static bool g_font_changed = false;

/*==========================================================================
 * 辅助
 *========================================================================*/

static int find_index(const int *arr, int count, int value, int def = 0)
{
    for (int i = 0; i < count; i++) {
        if (arr[i] == value) return i;
    }
    return def;
}

static int find_font_by_name(const char *name)
{
    int count = font_manager_get_count();
    for (int i = 0; i < count; i++) {
        if (strcmp(font_manager_get_name(i), name) == 0)
            return i;
    }
    return -1;
}

/*==========================================================================
 * 持久化
 *========================================================================*/

void reading_settings_save(void)
{
    int fd = open(SETTINGS_FILE_PATH, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) {
        rt_kprintf("[settings] Cannot save to %s\n", SETTINGS_FILE_PATH);
        return;
    }

    char buf[256];
    int len = snprintf(buf, sizeof(buf),
                       "font_name=%s\n"
                       "font_size=%d\n"
                       "bold=%d\n"
                       "line_spacing=%d\n"
                       "margin=%d\n",
                       font_manager_get_name(g_font_type_idx),
                       FONT_SIZES[g_font_size_idx],
                       BOLD_LEVELS[g_bold_idx],
                       LINE_SPACINGS[g_line_spacing_idx],
                       MARGINS[g_margin_idx]);

    write(fd, buf, len);
    close(fd);

    rt_kprintf("[settings] Saved: font=%s size=%d bold=%d spacing=%d margin=%d\n",
               font_manager_get_name(g_font_type_idx),
               FONT_SIZES[g_font_size_idx],
               BOLD_LEVELS[g_bold_idx],
               LINE_SPACINGS[g_line_spacing_idx],
               MARGINS[g_margin_idx]);
}

/*==========================================================================
 * 刷新模式持久化（独立文件，避免与阅读设置互相覆盖）
 *========================================================================*/
extern "C" void app_save_refresh_period(int value)
{
    char buf[16];
    int len = snprintf(buf, sizeof(buf), "%d\n", value);
    int fd = open("/refresh.cfg", O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) {
        rt_kprintf("[settings] Cannot save refresh mode\n");
        return;
    }
    write(fd, buf, len);
    close(fd);
}

extern "C" int app_load_refresh_period(int def_value)
{
    char buf[16] = {0};
    int fd = open("/refresh.cfg", O_RDONLY);
    if (fd < 0)
        return def_value;
    int n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return def_value;
    return atoi(buf);
}

void reading_settings_load(Renderer *renderer)
{
    char font_name[48] = {0};
    int font_size = 0, bold = 0, line_spacing = 0, margin = 0;
    bool file_loaded = false;

    int fd = open(SETTINGS_FILE_PATH, O_RDONLY);
    if (fd >= 0) {
        char buf[256] = {0};
        int n = read(fd, buf, sizeof(buf) - 1);
        close(fd);

        if (n > 0) {
            buf[n] = '\0';
            char *line = strtok(buf, "\n");
            while (line) {
                char *cr = strchr(line, '\r');
                if (cr) *cr = '\0';
                if (strncmp(line, "font_name=", 10) == 0) {
                    strncpy(font_name, line + 10, sizeof(font_name) - 1);
                } else if (strncmp(line, "font_size=", 10) == 0) {
                    font_size = atoi(line + 10);
                } else if (strncmp(line, "bold=", 5) == 0) {
                    bold = atoi(line + 5);
                } else if (strncmp(line, "line_spacing=", 13) == 0) {
                    line_spacing = atoi(line + 13);
                } else if (strncmp(line, "margin=", 7) == 0) {
                    margin = atoi(line + 7);
                }
                line = strtok(NULL, "\n");
            }
            file_loaded = true;
        }
    }

    if (!file_loaded) {
        rt_kprintf("[settings] No config file, using defaults\n");
        return;
    }

    rt_kprintf("[settings] Loaded: font=%s size=%d bold=%d spacing=%d margin=%d\n",
               font_name, font_size, bold, line_spacing, margin);

    g_font_size_idx = find_index(FONT_SIZES, FONT_SIZES_COUNT, font_size, 0);
    g_bold_idx = find_index(BOLD_LEVELS, BOLD_LEVELS_COUNT, bold, 0);
    g_line_spacing_idx = find_index(LINE_SPACINGS, LINE_SPACINGS_COUNT, line_spacing, 1);
    g_margin_idx = find_index(MARGINS, MARGINS_COUNT, margin, 1);

    int font_idx = find_font_by_name(font_name);
    if (font_idx < 0) {
        rt_kprintf("[settings] Font '%s' not found, fallback to Default\n", font_name);
        g_font_type_idx = 0;
    } else if (font_idx == 0) {
        g_font_type_idx = 0;
    } else {
        rt_kprintf("[settings] Restoring font [%d] %s...\n", font_idx, font_name);
        renderer->show_busy();
        int new_size = FONT_SIZES[g_font_size_idx];
        int ret = font_manager_select(font_idx, new_size);
        if (ret != 0) {
            rt_kprintf("[settings] Font load failed (%d), fallback to Default\n", ret);
            g_font_type_idx = 0;
        } else {
            g_font_type_idx = font_idx;
            rt_kprintf("[settings] Font restored OK\n");
        }
    }

    int target_size = FONT_SIZES[g_font_size_idx];
    if (epd_font_ft_get_size() != target_size) {
        epd_font_ft_set_size(target_size);
    }
    epd_font_ft_set_bold(BOLD_LEVELS[g_bold_idx]);
    float spacing = LINE_SPACINGS[g_line_spacing_idx] / 10.0f;
    epd_font_ft_set_line_spacing(spacing);
    int m = MARGINS[g_margin_idx];
    renderer->set_margin_left(m);
    renderer->set_margin_right(m);

    rt_kprintf("[settings] Applied: font=%s size=%d bold=%d spacing=%.1f margin=%d\n",
               font_manager_get_name(g_font_type_idx), target_size,
               BOLD_LEVELS[g_bold_idx], spacing, m);
}

/*==========================================================================
 * 应用设置
 *========================================================================*/

void reading_settings_apply(Renderer *renderer)
{
    int new_size = FONT_SIZES[g_font_size_idx];
    float new_spacing = LINE_SPACINGS[g_line_spacing_idx] / 10.0f;
    int new_margin = MARGINS[g_margin_idx];
    int new_bold = BOLD_LEVELS[g_bold_idx];

    if (g_font_changed) {
        rt_kprintf("Switching font to [%d] %s...\n",
                   g_font_type_idx, font_manager_get_name(g_font_type_idx));
        renderer->show_busy();
        int ret = font_manager_select(g_font_type_idx, new_size);
        if (ret != 0) {
            rt_kprintf("Font switch failed: %d, keeping current font\n", ret);
            g_font_type_idx = font_manager_get_current();
        }
    } else {
        epd_font_ft_set_size(new_size);
    }

    rt_kprintf("Applying settings: font=%s, size=%d, bold=%d, spacing=%.1f, margin=%d\n",
               font_manager_get_name(g_font_type_idx), new_size, new_bold,
               new_spacing, new_margin);

    epd_font_ft_set_bold(new_bold);
    epd_font_ft_set_line_spacing(new_spacing);
    renderer->set_margin_left(new_margin);
    renderer->set_margin_right(new_margin);
}

/*==========================================================================
 * 新 UI 内联设置 API（工具栏步进器用）
 *========================================================================*/
int reading_settings_get_size(void)     { return FONT_SIZES[g_font_size_idx]; }
int reading_settings_get_spacing(void)  { return LINE_SPACINGS[g_line_spacing_idx]; }
int reading_settings_get_margin(void)   { return MARGINS[g_margin_idx]; }
int reading_settings_get_bold(void)     { return BOLD_LEVELS[g_bold_idx]; }
const char *reading_settings_get_font_name(void) { return font_manager_get_name(g_font_type_idx); }

static void step_idx(int &idx, int count, int dir)
{
    int n = idx + dir;
    if (n < 0) n = 0;
    if (n >= count) n = count - 1;
    if (n != idx) { idx = n; g_settings_changed = true; }
}
void reading_settings_step_size(int dir)    { step_idx(g_font_size_idx, FONT_SIZES_COUNT, dir); }
void reading_settings_step_spacing(int dir) { step_idx(g_line_spacing_idx, LINE_SPACINGS_COUNT, dir); }
void reading_settings_step_margin(int dir)  { step_idx(g_margin_idx, MARGINS_COUNT, dir); }
void reading_settings_step_bold(int dir)    { step_idx(g_bold_idx, BOLD_LEVELS_COUNT, dir); }
void reading_settings_step_font(int dir)
{
    int count = font_manager_get_count();
    if (count <= 0) return;
    int n = (g_font_type_idx + dir) % count;
    if (n < 0) n += count;
    if (n != g_font_type_idx)
    {
        g_font_type_idx = n;
        g_settings_changed = true;
        g_font_changed = true;
    }
}
void reading_settings_set_font(int idx)
{
    int count = font_manager_get_count();
    if (count <= 0 || idx < 0 || idx >= count) return;
    if (idx != g_font_type_idx)
    {
        g_font_type_idx = idx;
        g_settings_changed = true;
        g_font_changed = true;
    }
}
int reading_settings_get_font_count(void) { return font_manager_get_count(); }
int reading_settings_get_font_index(void) { return g_font_type_idx; }
void reading_settings_commit(Renderer *renderer)
{
    if (g_settings_changed)
    {
        reading_settings_apply(renderer);
        reading_settings_save();
        g_settings_changed = false;
        g_font_changed = false;
    }
}
