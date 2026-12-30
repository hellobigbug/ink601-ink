#include "refresh_preset.h"

#include <rtthread.h>

#include "epub_screen.h"
#include "ui_board.h"
#include "ui_settings.h"

void refresh_preset_apply(int preset)
{
  preset = refresh_preset_clamp(preset);
  const RefreshPresetParams p = refresh_preset_params(preset);
  UiSettingsData &s = ui_settings();
  s.refresh_preset = preset;
  s.page_wipe = p.wipe_interval;
  s.ripple_every_page = p.ripple_every_page;
  /* 兼容模式（official_refresh）与实验项不在这里动：它们是独立状态，
   * 开着时由各入口的提示行明示，而不是选预设时悄悄关掉。 */
  if (screen_get_full_refresh_period() != p.full_period)
    screen_set_full_refresh_period(p.full_period);   // 写 /refresh.cfg
  ui_board_epd_set_full_refresh_period(p.full_period);
  ui_settings_save_deferred();
}

void refresh_preset_boot(void)
{
  UiSettingsData &s = ui_settings();
  if (s.refresh_preset >= REFRESH_PRESET_CLEAR &&
      s.refresh_preset <= REFRESH_PRESET_FAST)
  {
    /* 已有预设：底层参数一律按预设重派生，旧键残值不许再分叉。 */
    refresh_preset_apply(s.refresh_preset);
    return;
  }
  const int period = screen_get_full_refresh_period();
  const int known = screen_full_refresh_period_known() ? 1 : 0;
  const int preset = refresh_preset_migrate(s.page_wipe, s.ripple_every_page,
                                            period, known);
  rt_kprintf("[refresh] preset migrate wipe=%d ripple=%d period=%d known=%d -> %s\n",
             s.page_wipe, s.ripple_every_page, period, known,
             refresh_preset_name(preset));
  refresh_preset_apply(preset);
}
