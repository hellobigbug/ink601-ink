#pragma once

// 刷新三档预设「清晰 / 均衡 / 极速」：日常面唯一刷新控件。
//
// 以前刷新由三套状态共同决定且互相静默失效：
//   - screen 全刷周期（/refresh.cfg：-1 极速黑白 / 0 每页 GC16 / 5/10/40 灰阶）
//   - ui_settings.page_wipe（阅读翻页清残影间隔 1/5/10/20/30/0）
//   - ui_settings.ripple_every_page（每页水波纹错相揭示）
// 现在只有一个状态 ui_settings.refresh_preset，底层参数全部由本表派生：
//   清晰：每页清残影全刷（白场全刷，无波纹动画），灰阶波形
//   均衡：默认；每 5 页清残影，自动（灰阶）波形，无波纹动画
//   极速：每 20 页清残影，快速黑白波形，无波纹动画
// 兼容模式（official_refresh，原厂波形）与高级实验的错相/推白是独立状态，
// 选预设不改它们；兼容开着时各入口明示（见各页面提示行），不静默失效。
//
// full_period 只编码波形族：40 = 灰阶自动（驱动 40 次局刷兜底全刷保留），
// -1 = 极速黑白。清残影间隔由 wipe_interval 在阅读翻页里唯一计数。

enum RefreshPreset
{
  REFRESH_PRESET_CLEAR = 0,    // 清晰
  REFRESH_PRESET_BALANCED = 1, // 均衡（默认）
  REFRESH_PRESET_FAST = 2,     // 极速
};

struct RefreshPresetParams
{
  int wipe_interval;     // 阅读翻页每隔多少页清一次残影（白场全刷）
  int ripple_every_page; // 每页水波纹动画：三档一律 0
  int full_period;       // screen 全刷周期：40 灰阶自动 / -1 极速黑白
};

inline RefreshPresetParams refresh_preset_params(int preset)
{
  switch (preset)
  {
  case REFRESH_PRESET_CLEAR:
    return {1, 0, 40};
  case REFRESH_PRESET_FAST:
    return {20, 0, -1};
  case REFRESH_PRESET_BALANCED:
  default:
    return {5, 0, 40};
  }
}

inline int refresh_preset_clamp(int preset)
{
  if (preset < REFRESH_PRESET_CLEAR) return REFRESH_PRESET_CLEAR;
  if (preset > REFRESH_PRESET_FAST) return REFRESH_PRESET_FAST;
  return preset;
}

inline const char *refresh_preset_name(int preset)
{
  switch (refresh_preset_clamp(preset))
  {
  case REFRESH_PRESET_CLEAR: return "清晰";
  case REFRESH_PRESET_FAST: return "极速";
  default: return "均衡";
  }
}

// 旧设置迁移到最接近档。输入为旧三套状态；period_known=0 表示 /refresh.cfg
// 不存在（用户没选过刷新模式，RAM 里的极速默认值不算选择）。
// 规则（波形族优先，不静默翻转灰阶/极速；波纹动画三档一律关）：
//   1. 三项全默认（间隔 1 + 每页波纹 + 极速/未选）= 没调过 -> 均衡（新默认）
//   2. 明确选过极速黑白（period < 0）-> 极速（间隔随预设变 20）
//   3. 明确选过每页 GC16（period == 0）-> 清晰
//   4. 灰阶/未选：有效清屏间隔 = 每页波纹 ? 1 : page_wipe；<=2 -> 清晰，其余
//      -> 均衡（间隔 20/30/永不也不翻极速波形，清残影改为每 5 页）
// 只读旧值算档位，不碰字号/字体/边距/亮度等其它设置。
inline int refresh_preset_migrate(int page_wipe, int ripple_every_page,
                                  int full_period, int period_known)
{
  if (page_wipe == 1 && ripple_every_page && (!period_known || full_period < 0))
    return REFRESH_PRESET_BALANCED;
  if (period_known && full_period < 0) return REFRESH_PRESET_FAST;
  if (period_known && full_period == 0) return REFRESH_PRESET_CLEAR;
  const int effective = ripple_every_page ? 1 : page_wipe;
  if (effective >= 1 && effective <= 2) return REFRESH_PRESET_CLEAR;
  return REFRESH_PRESET_BALANCED;
}

// 套用预设：写唯一状态 + 派生底层参数并落盘（延迟）。不动兼容模式/实验项。
void refresh_preset_apply(int preset);
// 开机：ui_settings 与 screen 周期都读完后调用。已有预设键则按预设重派生
// 底层参数（防旧固件/手改配置让三套状态再次分叉）；没有则按旧值迁移一次。
void refresh_preset_boot(void);
