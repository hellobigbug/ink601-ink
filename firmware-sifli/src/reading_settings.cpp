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
#include "fs_guard.h"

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

/* 页边距（像素）：上/下/左/右独立，范围 0..100，每次步进 4px */
static const int MARGIN_MIN = 0;
static const int MARGIN_MAX = 100;
static const int MARGIN_STEP = 4;

/* 字间距（px）与段距（占行高百分比） */
static const int LETTERS[] = {0, 1, 2, 3, 4, 6};
static const int LETTERS_COUNT = sizeof(LETTERS) / sizeof(LETTERS[0]);
static const int PARAS[] = {0, 20, 30, 50, 80};
static const int PARAS_COUNT = sizeof(PARAS) / sizeof(PARAS[0]);

/* 段首缩进（段首空几个字） */
static const int INDENTS[] = {0, 1, 2, 3};
static const int INDENTS_COUNT = sizeof(INDENTS) / sizeof(INDENTS[0]);

/* 当前状态 */
static int g_font_type_idx = 1;    /* 默认用系统默认字体（思源宋体） */
static int g_font_size_idx = 1;    /* 默认 28px：6 寸 758 宽屏一页约 25 字 */
static int g_bold_idx = 2;   /* 默认字重 2：与 UI 默认一致，正文更黑且切页不清字形缓存 */
static int g_line_spacing_idx = 3; /* 默认 1.6x：中文正文需要更松的行距 */
static int g_margin_top = 24;      /* 默认上下 24 / 16，左右 28 */
static int g_margin_bottom = 16;
static int g_margin_left = 28;
static int g_margin_right = 28;
static int g_letter_idx = 0;
static int g_para_idx = 2;         /* 默认段距 30% */
static int g_indent_idx = 2;       /* 默认段首缩进两字 */
static int g_book_images = 0;   /* 默认不显示书内图片：纯文字页翻页更快 */
static int g_immersive = 1;
/* 清晰度：抗锯齿默认开；字缘默认“标准”(gamma 0.8)，笔画微调默认 0 */
static int g_antialias = 1;
static int g_edge_idx = 1;
static int g_stroke_fine = 0;
static int g_reading_line = 0;
static int g_original_style = 1;
static int g_heading_align = 0;   /* 章标题对齐：0左 1中 2右，默认左（与原行为一致） */
static int g_indent_adjust = 0;   /* 首行缩进像素微调 -100..100 */
static int g_equal_margins = 0;   /* 左右等边距：右随左 */
static const float EDGE_GAMMAS[] = {0.5f, 0.8f, 1.0f};
static const int EDGE_COUNT = sizeof(EDGE_GAMMAS) / sizeof(EDGE_GAMMAS[0]);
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

static bool s_save_pending = false;

void reading_settings_save(void)
{
    s_save_pending = false;
    /* 根分区写满后 FAT 写入会断言崩机：空间不够就放弃这次保存。 */
    if (!fs_guard_room(4u * 1024u, 128u * 1024u)) return;
    int fd = open(SETTINGS_FILE_PATH, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) {
        rt_kprintf("[settings] Cannot save to %s\n", SETTINGS_FILE_PATH);
        return;
    }

    char buf[640];
    int len = snprintf(buf, sizeof(buf),
                       "font_name=%s\n"
                       "font_size=%d\n"
                       "bold=%d\n"
                       "line_spacing=%d\n"
                       "margin_top=%d\n"
                       "margin_bottom=%d\n"
                       "margin_left=%d\n"
                       "margin_right=%d\n"
                       "letter_spacing=%d\n"
                       "para_spacing=%d\n"
                       "book_images=%d\n"
                       "immersive=%d\n"
                       "antialias=%d\n"
                       "edge=%d\n"
                       "stroke_fine=%d\n"
                       "reading_line=%d\n"
                       "original_style=%d\n"
                       "indent=%d\n"
                       "heading_align=%d\n"
                       "indent_adjust=%d\n"
                       "equal_margins=%d\n",
                       font_manager_get_name(g_font_type_idx),
                       FONT_SIZES[g_font_size_idx],
                       BOLD_LEVELS[g_bold_idx],
                       LINE_SPACINGS[g_line_spacing_idx],
                       g_margin_top,
                       g_margin_bottom,
                       g_margin_left,
                       g_margin_right,
                       LETTERS[g_letter_idx],
                       PARAS[g_para_idx],
                       g_book_images,
                       g_immersive,
                       g_antialias,
                       g_edge_idx,
                       g_stroke_fine,
                       g_reading_line,
                       g_original_style,
                       INDENTS[g_indent_idx],
                       g_heading_align,
                       g_indent_adjust,
                       g_equal_margins);

    write(fd, buf, len);
    close(fd);

    rt_kprintf("[settings] Saved: font=%s size=%d bold=%d spacing=%d margins=%d/%d/%d/%d\n",
               font_manager_get_name(g_font_type_idx),
               FONT_SIZES[g_font_size_idx],
               BOLD_LEVELS[g_bold_idx],
               LINE_SPACINGS[g_line_spacing_idx],
               g_margin_top, g_margin_bottom, g_margin_left, g_margin_right);
}

void reading_settings_save_deferred(void)
{
    s_save_pending = true;
}

void reading_settings_flush_save(void)
{
    if (s_save_pending) reading_settings_save();
}

/*==========================================================================
 * 刷新模式持久化（独立文件，避免与阅读设置互相覆盖）
 *========================================================================*/
extern "C" void app_save_refresh_period(int value)
{
    char buf[32];
    /* 第二行 v=2 是配置版本号：带版本号的文件视为“用户在新固件上做出的选择”，
     * 加载时不再套用旧默认值迁移。 */
    int len = snprintf(buf, sizeof(buf), "%d\nv=2\n", value);
    if (!fs_guard_room(4u * 1024u, 128u * 1024u)) return;
    int fd = open("/refresh.cfg", O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) {
        rt_kprintf("[settings] Cannot save refresh mode\n");
        return;
    }
    write(fd, buf, len);
    close(fd);
}

extern "C" int app_load_refresh_period_ex(int def_value, int *legacy)
{
    char buf[32] = {0};
    if (legacy) *legacy = 0;
    int fd = open("/refresh.cfg", O_RDONLY);
    if (fd < 0)
        return def_value;
    int n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return def_value;
    /* 没有版本号 = 旧固件写的文件 */
    if (legacy) *legacy = (strstr(buf, "v=") == NULL) ? 1 : 0;
    return atoi(buf);
}

extern "C" int app_load_refresh_period(int def_value)
{
    return app_load_refresh_period_ex(def_value, NULL);
}

void reading_settings_load(Renderer *renderer)
{
    char font_name[48] = {0};
    int font_size = 0, bold = 0, line_spacing = 0, margin = 0;
    int margin_top = -1, margin_bottom = -1, margin_left = -1, margin_right = -1;
    int letter_spacing = -1, para_spacing = -1, book_images = -1, immersive = -1;
    int antialias = -1, edge = -1, stroke_fine = 0, reading_line = -1, original_style = -1;
    int indent = -1;
    int heading_align = -1, indent_adjust = 0, equal_margins = -1;
    bool file_loaded = false;

    int fd = open(SETTINGS_FILE_PATH, O_RDONLY);
    if (fd >= 0) {
        char buf[640] = {0};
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
                } else if (strncmp(line, "margin_top=", 11) == 0) {
                    margin_top = atoi(line + 11);
                } else if (strncmp(line, "margin_bottom=", 14) == 0) {
                    margin_bottom = atoi(line + 14);
                } else if (strncmp(line, "margin_left=", 12) == 0) {
                    margin_left = atoi(line + 12);
                } else if (strncmp(line, "margin_right=", 13) == 0) {
                    margin_right = atoi(line + 13);
                } else if (strncmp(line, "letter_spacing=", 15) == 0) {
                    letter_spacing = atoi(line + 15);
                } else if (strncmp(line, "para_spacing=", 13) == 0) {
                    para_spacing = atoi(line + 13);
                } else if (strncmp(line, "book_images=", 12) == 0) {
                    book_images = atoi(line + 12);
                } else if (strncmp(line, "immersive=", 10) == 0) {
                    immersive = atoi(line + 10);
                } else if (strncmp(line, "antialias=", 10) == 0) {
                    antialias = atoi(line + 10);
                } else if (strncmp(line, "edge=", 5) == 0) {
                    edge = atoi(line + 5);
                } else if (strncmp(line, "stroke_fine=", 12) == 0) {
                    stroke_fine = atoi(line + 12);
                } else if (strncmp(line, "reading_line=", 13) == 0) {
                    reading_line = atoi(line + 13);
                } else if (strncmp(line, "original_style=", 15) == 0) {
                    original_style = atoi(line + 15);
                } else if (strncmp(line, "indent=", 7) == 0) {
                    indent = atoi(line + 7);
                } else if (strncmp(line, "heading_align=", 14) == 0) {
                    heading_align = atoi(line + 14);
                } else if (strncmp(line, "indent_adjust=", 14) == 0) {
                    indent_adjust = atoi(line + 14);
                } else if (strncmp(line, "equal_margins=", 14) == 0) {
                    equal_margins = atoi(line + 14);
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

    rt_kprintf("[settings] Loaded: font=%s size=%d bold=%d spacing=%d margin=%d/%d/%d/%d\n",
               font_name, font_size, bold, line_spacing,
               margin_top, margin_bottom, margin_left, margin_right);

    /* 旧默认值（24px / 1.2x / 8px 边距）升级到更舒适的新默认（28 / 1.6x / 28），仅命中默认组合时迁移 */
    if ((font_size == 24 && line_spacing == 12 && margin == 8) ||
        (font_size == 32 && line_spacing == 16 && margin == 32)) {
        font_size = 28;
        line_spacing = 16;
        margin = 28;
        rt_kprintf("[settings] migrate legacy default typography -> 28/1.6x/margin28\n");
    }

    g_font_size_idx = find_index(FONT_SIZES, FONT_SIZES_COUNT, font_size, 1);
    g_bold_idx = find_index(BOLD_LEVELS, BOLD_LEVELS_COUNT, bold, 2);
    g_line_spacing_idx = find_index(LINE_SPACINGS, LINE_SPACINGS_COUNT, line_spacing, 3);
    if (margin_left < 0) margin_left = (margin > 0) ? margin : 28;
    if (margin_right < 0) margin_right = (margin > 0) ? margin : 28;
    if (margin_top < 0) margin_top = 24;
    if (margin_bottom < 0) margin_bottom = 16;
    if (margin_left < MARGIN_MIN) margin_left = MARGIN_MIN;
    if (margin_left > MARGIN_MAX) margin_left = MARGIN_MAX;
    if (margin_right < MARGIN_MIN) margin_right = MARGIN_MIN;
    if (margin_right > MARGIN_MAX) margin_right = MARGIN_MAX;
    if (margin_top < MARGIN_MIN) margin_top = MARGIN_MIN;
    if (margin_top > MARGIN_MAX) margin_top = MARGIN_MAX;
    if (margin_bottom < MARGIN_MIN) margin_bottom = MARGIN_MIN;
    if (margin_bottom > MARGIN_MAX) margin_bottom = MARGIN_MAX;
    g_margin_top = margin_top;
    g_margin_bottom = margin_bottom;
    g_margin_left = margin_left;
    g_margin_right = margin_right;
    if (letter_spacing >= 0) g_letter_idx = find_index(LETTERS, LETTERS_COUNT, letter_spacing, 0);
    if (para_spacing >= 0) g_para_idx = find_index(PARAS, PARAS_COUNT, para_spacing, 2);
    if (book_images >= 0) g_book_images = book_images ? 1 : 0;
    if (immersive >= 0) g_immersive = immersive ? 1 : 0;
    if (antialias >= 0) g_antialias = antialias ? 1 : 0;
    if (edge >= 0 && edge < EDGE_COUNT) g_edge_idx = edge;
    if (stroke_fine < -8) stroke_fine = -8;
    if (stroke_fine > 8) stroke_fine = 8;
    g_stroke_fine = stroke_fine;
    if (reading_line >= 0 && reading_line <= 2) g_reading_line = reading_line;
    if (original_style >= 0) g_original_style = original_style ? 1 : 0;
    if (indent >= 0) g_indent_idx = find_index(INDENTS, INDENTS_COUNT, indent, 2);
    if (heading_align >= 0 && heading_align <= 2) g_heading_align = heading_align;
    if (indent_adjust < -100) indent_adjust = -100;
    if (indent_adjust > 100) indent_adjust = 100;
    g_indent_adjust = indent_adjust;
    if (equal_margins >= 0) g_equal_margins = equal_margins ? 1 : 0;
    if (g_equal_margins) g_margin_right = g_margin_left;

    int font_idx = find_font_by_name(font_name);
    if (font_idx < 0 || font_name[0] == '\0' || strcmp(font_name, "Default") == 0) {
        /* 旧配置里的 "Default" 指的是系统字体，现在系统默认是思源宋体。 */
        rt_kprintf("[settings] Font '%s' not found or legacy default, use system default\n", font_name);
        g_font_type_idx = 1;
    } else if (font_idx == 0) {
        g_font_type_idx = 0;
    } else {
        /* 只记录选择；真正的 Face 在进入阅读页时加载（UI 始终用内置字体）。
         * 这样开机不会被 30MB 字体拖慢，也不会让书架用大字体排版。 */
        g_font_type_idx = font_idx;
        rt_kprintf("[settings] Font selected: [%d] %s (loaded on reader enter)\n",
                   font_idx, font_name);
    }
    int target_size = FONT_SIZES[g_font_size_idx];
    if (epd_font_ft_get_size() != target_size) {
        epd_font_ft_set_size(target_size);
    }
    epd_font_ft_set_bold(BOLD_LEVELS[g_bold_idx]);
    float spacing = LINE_SPACINGS[g_line_spacing_idx] / 10.0f;
    epd_font_ft_set_line_spacing(spacing);
    epd_font_ft_set_letter_spacing(LETTERS[g_letter_idx]);
    renderer->set_margin_top(g_margin_top);
    renderer->set_margin_bottom(g_margin_bottom);
    renderer->set_margin_left(g_margin_left);
    renderer->set_margin_right(g_margin_right);

    rt_kprintf("[settings] Applied: font=%s size=%d bold=%d spacing=%.1f margins=%d/%d/%d/%d\n",
               font_manager_get_name(g_font_type_idx), target_size,
               BOLD_LEVELS[g_bold_idx], spacing,
               g_margin_top, g_margin_bottom, g_margin_left, g_margin_right);
}

/*==========================================================================
 * 应用设置
 *========================================================================*/

void reading_settings_apply(Renderer *renderer)
{
    int new_size = FONT_SIZES[g_font_size_idx];
    float new_spacing = LINE_SPACINGS[g_line_spacing_idx] / 10.0f;
    int new_bold = BOLD_LEVELS[g_bold_idx];

    /* 阅读正文由 src/book2 的独立 TTF 引擎负责，不能把用户字体加载进 UI 的
     * FreeType 实例：两者缓存和句柄互不认识，旧做法只会白占内存并拖慢重绘。
     * PageReader::resume() 会按新设置重排正文。 */
    rt_kprintf("Applying settings: font=%s, size=%d, bold=%d, spacing=%.1f margins=%d/%d/%d/%d\n",
               font_manager_get_name(g_font_type_idx), new_size, new_bold,
               new_spacing, g_margin_top, g_margin_bottom, g_margin_left, g_margin_right);

    epd_font_ft_set_bold(new_bold);
    epd_font_ft_set_line_spacing(new_spacing);
    epd_font_ft_set_letter_spacing(LETTERS[g_letter_idx]);
    renderer->set_margin_top(g_margin_top);
    renderer->set_margin_bottom(g_margin_bottom);
    renderer->set_margin_left(g_margin_left);
    renderer->set_margin_right(g_margin_right);
}

/*==========================================================================
 * 新 UI 内联设置 API（工具栏步进器用）
 *========================================================================*/
int reading_settings_get_size(void)     { return FONT_SIZES[g_font_size_idx]; }
int reading_settings_get_spacing(void)  { return LINE_SPACINGS[g_line_spacing_idx]; }
int reading_settings_get_margin_top(void)    { return g_margin_top; }
int reading_settings_get_margin_bottom(void) { return g_margin_bottom; }
int reading_settings_get_margin_left(void)   { return g_margin_left; }
int reading_settings_get_margin_right(void)  { return g_margin_right; }
int reading_settings_get_margin(void)        { return g_margin_left; }
int reading_settings_get_bold(void)     { return BOLD_LEVELS[g_bold_idx]; }
int reading_settings_get_letter(void)   { return LETTERS[g_letter_idx]; }
int reading_settings_get_para(void)     { return PARAS[g_para_idx]; }
int reading_settings_get_book_images(void) { return g_book_images; }
int reading_settings_get_immersive(void)   { return g_immersive; }
void reading_settings_toggle_book_images(void) { g_book_images = !g_book_images; g_settings_changed = true; }
void reading_settings_toggle_immersive(void)   { g_immersive = !g_immersive; g_settings_changed = true; }
int reading_settings_get_antialias(void) { return g_antialias; }
void reading_settings_toggle_antialias(void) { g_antialias = !g_antialias; g_settings_changed = true; }
int reading_settings_get_edge(void) { return g_edge_idx; }
void reading_settings_step_edge(int dir)
{
    int n = g_edge_idx + dir;
    if (n < 0) n = 0;
    if (n >= EDGE_COUNT) n = EDGE_COUNT - 1;
    if (n != g_edge_idx) { g_edge_idx = n; g_settings_changed = true; }
}
void reading_settings_set_edge(int edge)
{
    if (edge < 0) edge = 0;
    if (edge >= EDGE_COUNT) edge = EDGE_COUNT - 1;
    if (edge != g_edge_idx) { g_edge_idx = edge; g_settings_changed = true; }
}
float reading_settings_get_edge_gamma(void) { return EDGE_GAMMAS[g_edge_idx]; }
int reading_settings_get_stroke_fine(void) { return g_stroke_fine; }
void reading_settings_step_stroke_fine(int dir)
{
    int n = g_stroke_fine + dir;
    if (n < -8) n = -8;
    if (n > 8) n = 8;
    if (n != g_stroke_fine) { g_stroke_fine = n; g_settings_changed = true; }
}
int reading_settings_get_reading_line(void) { return g_reading_line; }
int reading_settings_get_original_style(void) { return g_original_style; }
void reading_settings_toggle_original_style(void) { g_original_style = !g_original_style; g_settings_changed = true; }
void reading_settings_set_original_style(int on)
{
    int v = on ? 1 : 0;
    if (v != g_original_style) { g_original_style = v; g_settings_changed = true; }
}
void reading_settings_step_reading_line(int dir)
{
    int n = g_reading_line + dir;
    if (n < 0) n = 0;
    if (n > 2) n = 2;
    if (n != g_reading_line) { g_reading_line = n; g_settings_changed = true; }
}
void reading_settings_set_reading_line(int line)
{
    if (line < 0) line = 0;
    if (line > 2) line = 2;
    if (line != g_reading_line) { g_reading_line = line; g_settings_changed = true; }
}

/* UI 与阅读页分开用字：UI/书架/设置固定内置字体（XIP，毫秒级）；
 * 只有阅读页（及其浮层）才加载用户选的 TTF。否则选一个 30MB 字体后
 * 每次书架重绘都要从 TF 随机读字形，单次重绘可达 4 秒。 */
void reading_settings_use_reader_face(int reader)
{
    static int s_face_reader = -1;   /* -1 未设置 0 UI 1 阅读 */
    int want = reader ? 1 : 0;
    if (want == s_face_reader) return;
    /* UI 的 FreeType 始终使用内置字体。阅读页的用户字体由 book2/ttf_font
     * 单独加载，进入阅读时不再切换 FreeType face。 */
    if (!reader)
        font_manager_select(1, FONT_SIZES[g_font_size_idx]);   /* 界面统一用系统默认字体 */
    s_face_reader = want;
    g_font_changed = false;
}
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

/* ---- 直接设值：滑条 / 分段控件用 ---- */
static void set_idx(int &idx, int count, int n)
{
    if (n < 0) n = 0;
    if (n >= count) n = count - 1;
    if (n != idx) { idx = n; g_settings_changed = true; }
}
static int clamp_margin(int v)
{
    if (v < MARGIN_MIN) return MARGIN_MIN;
    if (v > MARGIN_MAX) return MARGIN_MAX;
    return v;
}
int reading_settings_get_indent(void) { return INDENTS[g_indent_idx]; }
void reading_settings_set_indent(int em)
{
    set_idx(g_indent_idx, INDENTS_COUNT, find_index(INDENTS, INDENTS_COUNT, em, g_indent_idx));
}
int reading_settings_get_heading_align(void) { return g_heading_align; }
void reading_settings_set_heading_align(int align)
{
    if (align < 0) align = 0;
    if (align > 2) align = 2;
    if (align != g_heading_align) { g_heading_align = align; g_settings_changed = true; }
}
int reading_settings_get_indent_adjust(void) { return g_indent_adjust; }
void reading_settings_set_indent_adjust(int px)
{
    if (px < -100) px = -100;
    if (px > 100) px = 100;
    if (px != g_indent_adjust) { g_indent_adjust = px; g_settings_changed = true; }
}
void reading_settings_step_indent_adjust(int dir)
{
    reading_settings_set_indent_adjust(g_indent_adjust + dir * 4);
}
int reading_settings_get_equal_margins(void) { return g_equal_margins; }
void reading_settings_toggle_equal_margins(void)
{
    g_equal_margins = !g_equal_margins;
    if (g_equal_margins) g_margin_right = g_margin_left;
    g_settings_changed = true;
}
void reading_settings_set_size(int px)
{
    set_idx(g_font_size_idx, FONT_SIZES_COUNT, find_index(FONT_SIZES, FONT_SIZES_COUNT, px, g_font_size_idx));
}
void reading_settings_set_spacing(int x10)
{
    set_idx(g_line_spacing_idx, LINE_SPACINGS_COUNT,
            find_index(LINE_SPACINGS, LINE_SPACINGS_COUNT, x10, g_line_spacing_idx));
}
void reading_settings_set_bold(int level) { set_idx(g_bold_idx, BOLD_LEVELS_COUNT, level); }
void reading_settings_set_stroke_fine(int value)
{
    if (value < -8) value = -8;
    if (value > 8) value = 8;
    if (value != g_stroke_fine) { g_stroke_fine = value; g_settings_changed = true; }
}
void reading_settings_set_letter(int px)
{
    set_idx(g_letter_idx, LETTERS_COUNT, find_index(LETTERS, LETTERS_COUNT, px, g_letter_idx));
}
void reading_settings_set_para(int pct)
{
    set_idx(g_para_idx, PARAS_COUNT, find_index(PARAS, PARAS_COUNT, pct, g_para_idx));
}
void reading_settings_set_margins(int left, int right, int top, int bottom)
{
    g_margin_left = clamp_margin(left);
    g_margin_right = clamp_margin(right);
    g_margin_top = clamp_margin(top);
    g_margin_bottom = clamp_margin(bottom);
    if (g_equal_margins) g_margin_right = g_margin_left;
    g_settings_changed = true;
}
int reading_settings_size_steps(void)    { return FONT_SIZES_COUNT; }
int reading_settings_spacing_steps(void) { return LINE_SPACINGS_COUNT; }
int reading_settings_letter_steps(void)  { return LETTERS_COUNT; }
int reading_settings_para_steps(void)    { return PARAS_COUNT; }
void reading_settings_step_margin(int which, int dir)
{
    int *p = (which == 0) ? &g_margin_top : (which == 1) ? &g_margin_bottom :
              (which == 2) ? &g_margin_left : &g_margin_right;
    int n = *p + dir * MARGIN_STEP;
    if (n < MARGIN_MIN) n = MARGIN_MIN;
    if (n > MARGIN_MAX) n = MARGIN_MAX;
    if (n != *p) { *p = n; g_settings_changed = true; }
    if (g_equal_margins && (which == 2 || which == 3))
    {
        g_margin_left = n; g_margin_right = n; g_settings_changed = true;
    }
}
void reading_settings_step_bold(int dir)    { step_idx(g_bold_idx, BOLD_LEVELS_COUNT, dir); }
void reading_settings_step_letter(int dir)  { step_idx(g_letter_idx, LETTERS_COUNT, dir); }
void reading_settings_step_para(int dir)    { step_idx(g_para_idx, PARAS_COUNT, dir); }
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

/* ---- 排版预设：一键套用常用组合（参照 Kindle Themes / 掌阅排版预设） ----
 * 每项：字号(px), 行距(x10), 段距(%), 段首缩进(字), 左右边距(px), 上下边距(px) */
namespace {
struct LayoutPreset { int size; int spacing; int para; int indent; int margin_lr; int margin_t; int margin_b; };
const LayoutPreset kLayoutPresets[4] = {
    {28, 16, 30, 2, 28, 24, 16},   /* 标准：系统默认（上下 24/16、左右 28、行距 1.6、段距 30%、首行缩进 2 字） */
    {24, 12, 20, 0, 16, 12, 12},   /* 紧凑：小一号字、行距 1.2、无缩进、窄边距，信息量大 */
    {40, 18, 50, 2, 36, 32, 24},   /* 大字：40 号字、行距 1.8、大段距，方便年长或弱视读者 */
    {32, 14, 20, 2, 24, 20, 16},   /* 网文：32 号、行距 1.4、段距小，长段落阅读不累 */
};

bool preset_equals(const LayoutPreset &p)
{
    return FONT_SIZES[g_font_size_idx] == p.size &&
           LINE_SPACINGS[g_line_spacing_idx] == p.spacing &&
           PARAS[g_para_idx] == p.para &&
           INDENTS[g_indent_idx] == p.indent &&
           g_margin_left == p.margin_lr && g_margin_right == p.margin_lr &&
           g_margin_top == p.margin_t && g_margin_bottom == p.margin_b;
}
}  // namespace

bool reading_settings_apply_preset(int preset)
{
    if (preset < 0 || preset >= 4) return false;
    const LayoutPreset &p = kLayoutPresets[preset];
    g_font_size_idx = find_index(FONT_SIZES, FONT_SIZES_COUNT, p.size, g_font_size_idx);
    g_line_spacing_idx = find_index(LINE_SPACINGS, LINE_SPACINGS_COUNT, p.spacing, g_line_spacing_idx);
    g_para_idx = find_index(PARAS, PARAS_COUNT, p.para, g_para_idx);
    g_indent_idx = find_index(INDENTS, INDENTS_COUNT, p.indent, g_indent_idx);
    g_margin_left = p.margin_lr;
    g_margin_right = p.margin_lr;
    g_margin_top = p.margin_t;
    g_margin_bottom = p.margin_b;
    g_settings_changed = true;
    return true;
}

int reading_settings_match_preset(void)
{
    for (int i = 0; i < 4; ++i)
        if (preset_equals(kLayoutPresets[i])) return i;
    return -1;
}
void reading_settings_snapshot(int out[21])
{
  out[0]=g_font_type_idx; out[1]=g_font_size_idx; out[2]=g_bold_idx;
  out[3]=g_line_spacing_idx; out[4]=g_margin_left; out[5]=g_letter_idx;
  out[6]=g_para_idx; out[7]=g_book_images; out[8]=g_immersive;
  out[9]=g_antialias; out[10]=g_edge_idx; out[11]=g_stroke_fine; out[12]=g_reading_line;
  out[13]=g_original_style;
  out[14]=g_margin_top; out[15]=g_margin_bottom; out[16]=g_margin_right; out[17]=g_indent_idx;
  out[18]=g_heading_align; out[19]=g_indent_adjust; out[20]=g_equal_margins;
}
void reading_settings_restore(const int in[21])
{
  g_font_type_idx=in[0]; g_font_size_idx=in[1]; g_bold_idx=in[2];
  g_line_spacing_idx=in[3]; g_margin_left=in[4]; g_letter_idx=in[5];
  g_para_idx=in[6]; g_book_images=in[7]; g_immersive=in[8];
  g_antialias=in[9]; g_edge_idx=in[10]; g_stroke_fine=in[11]; g_reading_line=in[12];
  g_original_style=in[13];
  g_margin_top=in[14]; g_margin_bottom=in[15]; g_margin_right=in[16];
  if (in[17] >= 0 && in[17] < INDENTS_COUNT) g_indent_idx = in[17];
  g_heading_align = in[18]; g_indent_adjust = in[19]; g_equal_margins = in[20];
  g_settings_changed = true;
  g_font_changed = true;
}
void reading_settings_commit(Renderer *renderer)
{
    if (g_settings_changed)
    {
        reading_settings_apply(renderer);
        reading_settings_save_deferred();
        g_settings_changed = false;
        g_font_changed = false;
    }
}
