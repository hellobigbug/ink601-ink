/**
 * @file font_manager.c
 * @brief 字体管理器实现（FreeType 版）
 */

#include <rtthread.h>
#include <dfs_posix.h>
#include <string.h>
#include "font_manager.h"
#include "font_ft.h"

#define LOG_TAG "font_mgr"
#include <rtdbg.h>

/*==========================================================================
 * 字体列表
 *========================================================================*/

#define FONT_MAX_COUNT   64
#define FONT_NAME_MAX    64
#define FONT_PATH_MAX   128

typedef struct {
    char name[FONT_NAME_MAX];
    char path[FONT_PATH_MAX];
    int  is_builtin;
} FontEntry;

static FontEntry g_font_list[FONT_MAX_COUNT];
static int g_font_count = 0;
static int g_current_font = 0;

/*==========================================================================
 * 辅助
 *========================================================================*/

static int is_ttf_file(const char *filename)
{
    const char *dot = strrchr(filename, '.');
    if (!dot) return 0;
    return (strcmp(dot, ".ttf") == 0 || strcmp(dot, ".TTF") == 0 ||
            strcmp(dot, ".otf") == 0 || strcmp(dot, ".OTF") == 0);
}

static void extract_display_name(const char *filename, char *name, int max_len)
{
    const char *dot = strrchr(filename, '.');
    int len = dot ? (int)(dot - filename) : (int)strlen(filename);
    if (len >= max_len) len = max_len - 1;
    memcpy(name, filename, len);
    name[len] = '\0';
}

/*==========================================================================
 * 公共 API
 *========================================================================*/

static void scan_font_dir(const char *font_dir)
{
    DIR *dir = opendir(font_dir);
    if (!dir) return;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (g_font_count >= FONT_MAX_COUNT) break;
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        if (!is_ttf_file(entry->d_name)) continue;

        FontEntry *fe = &g_font_list[g_font_count];
        snprintf(fe->path, FONT_PATH_MAX, "%s/%s", font_dir, entry->d_name);
        extract_display_name(entry->d_name, fe->name, FONT_NAME_MAX);
        fe->is_builtin = 0;
        g_font_count++;

        rt_kprintf("[font_mgr] Found font: [%d] %s (%s)\n",
                   g_font_count - 1, fe->name, fe->path);
    }
    closedir(dir);
}

int font_manager_init(const char *font_dir)
{
    /* 0 = 书籍原版（思源黑体，保留书籍自带样式），1 = 系统默认（思源宋体裁剪版）。 */
    strcpy(g_font_list[0].name, "书籍原版");
    g_font_list[0].path[0] = '\0';
    g_font_list[0].is_builtin = 1;
    strcpy(g_font_list[1].name, "思源宋体(系统默认)");
    strcpy(g_font_list[1].path, "builtin-serif");
    g_font_list[1].is_builtin = 2;
    g_font_count = 2;
    g_current_font = 1;

    /* 用户字体实际放在 TF 卡 /sdcard/fonts（/fonts 是内部盘旧位置）。
     * 两处都扫，先内后外；目录不存在直接跳过。 */
    if (font_dir && font_dir[0])
        scan_font_dir(font_dir);
    if (!font_dir || strcmp(font_dir, "/sdcard/fonts") != 0)
        scan_font_dir("/sdcard/fonts");

    rt_kprintf("[font_mgr] Total %d fonts available\n", g_font_count);
    return g_font_count;
}

int font_manager_get_count(void)  { return g_font_count; }

const char *font_manager_get_name(int index)
{
    if (index < 0 || index >= g_font_count) return "???";
    return g_font_list[index].name;
}

const char *font_manager_get_path(int index)
{
    if (index <= 0 || index >= g_font_count) return "";
    return g_font_list[index].path;
}

int font_manager_get_current(void) { return g_current_font; }

int font_manager_select(int index, int pixel_size)
{
    if (index < 0 || index >= g_font_count) return -1;

    rt_kprintf("[font_mgr] Switching to font [%d] %s\n",
               index, g_font_list[index].name);

    /* 两个字体常驻：这里只切换“当前字体”，不清字形缓存（见 font_ft.c） */

    if (g_font_list[index].is_builtin) {
        /* 内置字体：Flash XIP，通过 FT_New_Memory_Face（1 = 书籍原版，2 = 系统默认） */
        int ret = g_font_list[index].is_builtin == 1 ? epd_font_ft_init_builtin_sans(pixel_size)
                                                     : epd_font_ft_init_builtin(pixel_size);
        if (ret != 0) {
            rt_kprintf("[font_mgr] ERROR: init builtin failed: %d\n", ret);
            return -2;
        }
    } else {
        /* TF 卡字体：FreeType 直接从文件读取，不占 PSRAM */
        int ret = epd_font_ft_init_from_file(g_font_list[index].path, pixel_size);
        if (ret != 0) {
            rt_kprintf("[font_mgr] ERROR: init from file failed: %s\n",
                       g_font_list[index].path);
            /* 回退到系统默认字体 */
            epd_font_ft_init_builtin(pixel_size);
            g_current_font = 1;
            return -4;
        }
    }

    g_current_font = index;
    rt_kprintf("[font_mgr] Font switched OK: [%d] %s\n",
               index, g_font_list[index].name);
    return 0;
}

void font_manager_deinit(void)
{
    epd_font_ft_cache_clear();
    epd_font_ft_deinit();
    g_font_count = 0;
    g_current_font = 0;
}
