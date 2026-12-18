#include "ui_settings.h"

#include <rtthread.h>
#include <string.h>
#include <stdlib.h>
#include <dfs_posix.h>

#define UI_CFG_PATH "/ui.cfg"
#define UI_CFG_BUF  1024

static UiSettingsData s_settings = {30, 0, 40, 40, 0, 0, 0, 0, 0, 5, 0, 0, 0, "/sdcard/Documents", 0, 30, 1};
static char s_cfg_buf[UI_CFG_BUF];

UiSettingsData &ui_settings(void)
{
  return s_settings;
}

void ui_settings_load(void)
{
  int fd = open(UI_CFG_PATH, O_RDONLY);
  if (fd < 0)
  {
    return;
  }
  int n = read(fd, s_cfg_buf, sizeof(s_cfg_buf) - 1);
  close(fd);
  if (n <= 0)
  {
    return;
  }
  s_cfg_buf[n] = '\0';

  char *line = s_cfg_buf;
  while (line && *line)
  {
    char *nl = strchr(line, '\n');
    if (nl)
    {
      *nl = '\0';
    }
    char *eq = strchr(line, '=');
    if (eq)
    {
      *eq = '\0';
      const char *key = line;
      int val = atoi(eq + 1);
      if (!strcmp(key, "shelf_path")) {
        strncpy(s_settings.shelf_path, eq + 1, sizeof(s_settings.shelf_path) - 1);
        s_settings.shelf_path[sizeof(s_settings.shelf_path) - 1] = '\0';
        /* 行尾可能带 \r 等杂散字符（曾导致书架目录失效、扫描结果为空） */
        for (int i = (int)strlen(s_settings.shelf_path) - 1;
             i >= 0 && (unsigned char)s_settings.shelf_path[i] <= ' '; i--)
          s_settings.shelf_path[i] = '\0';
      }
      else if (!strcmp(key, "timeout_min")) s_settings.timeout_min = val;
      else if (!strcmp(key, "bt_enabled")) s_settings.bt_enabled = val ? 1 : 0;
      else if (!strcmp(key, "cold")) s_settings.cold = val;
      else if (!strcmp(key, "warm")) s_settings.warm = val;
      else if (!strcmp(key, "light_on")) s_settings.light_on = val ? 1 : 0;
      else if (!strcmp(key, "pct_badge")) s_settings.pct_badge = val ? 1 : 0;
      else if (!strcmp(key, "batt_pct")) s_settings.batt_pct = val ? 1 : 0;
      else if (!strcmp(key, "sound")) s_settings.sound = val ? 1 : 0;
      else if (!strcmp(key, "double_unlock")) s_settings.double_unlock = val ? 1 : 0;
      else if (!strcmp(key, "auto_turn")) s_settings.auto_turn = val ? 1 : 0;
      else if (!strcmp(key, "turn_sec")) s_settings.turn_sec = val;
      else if (!strcmp(key, "lock_style")) s_settings.lock_style = val;
      else if (!strcmp(key, "shelf_list")) s_settings.shelf_list = val ? 1 : 0;
      else if (!strcmp(key, "ui_gray_aa")) s_settings.ui_gray_aa = val ? 1 : 0;
      else if (!strcmp(key, "official_refresh")) s_settings.official_refresh = val ? 1 : 0;
      else if (!strcmp(key, "page_wipe_interval")) {
        if (val == 0 || val == 5 || val == 10 || val == 20 || val == 30) s_settings.page_wipe = val;
      }
      /* 旧实验开关 0/1 不改变新默认周期；只有明确设定的周期需要迁移。 */
      else if (!strcmp(key, "page_wipe") && val > 1) {
        if (val == 5 || val == 10 || val == 20 || val == 30) s_settings.page_wipe = val;
      }
    }
    line = nl ? nl + 1 : NULL;
  }

  if (s_settings.cold < 0) s_settings.cold = 0;
  if (s_settings.cold > 100) s_settings.cold = 100;
  if (s_settings.warm < 0) s_settings.warm = 0;
  if (s_settings.warm > 100) s_settings.warm = 100;
  if (s_settings.timeout_min < 0) s_settings.timeout_min = 0;
  if (!s_settings.shelf_path[0])
    strncpy(s_settings.shelf_path, "/sdcard/Documents", sizeof(s_settings.shelf_path) - 1);
}

static bool s_save_pending = false;

void ui_settings_save(void)
{
  s_save_pending = false;
  char buf[384];
  int len = rt_snprintf(buf, sizeof(buf),
                        "timeout_min=%d\nbt_enabled=%d\ncold=%d\nwarm=%d\n"
                        "pct_badge=%d\nbatt_pct=%d\nsound=%d\ndouble_unlock=%d\n"
                        "auto_turn=%d\nturn_sec=%d\nlock_style=%d\nshelf_list=%d\n"
                        "ui_gray_aa=%d\nofficial_refresh=%d\npage_wipe_interval=%d\n"
                        "light_on=%d\nshelf_path=%s\n",
                        s_settings.timeout_min,
                        s_settings.bt_enabled,
                        s_settings.cold,
                        s_settings.warm,
                        s_settings.pct_badge,
                        s_settings.batt_pct,
                        s_settings.sound,
                        s_settings.double_unlock,
                        s_settings.auto_turn,
                        s_settings.turn_sec,
                        s_settings.lock_style,
                        s_settings.shelf_list,
                        s_settings.ui_gray_aa,
                        s_settings.official_refresh ? 1 : 0,
                        s_settings.page_wipe,
                        s_settings.light_on ? 1 : 0,
                        s_settings.shelf_path);
  int fd = open(UI_CFG_PATH, O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0)
  {
    rt_kprintf("[ui] open %s for write failed\n", UI_CFG_PATH);
    return;
  }
  write(fd, buf, len);
  close(fd);
}

void ui_settings_save_deferred(void)
{
  s_save_pending = true;
}

void ui_settings_flush_save(void)
{
  if (s_save_pending) ui_settings_save();
}
