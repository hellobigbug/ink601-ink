#pragma once
/*
 * ui_refresh — 刷新策略的唯一决策点。
 *
 * 以前刷新决策散在三层：ui_app 的六个一次性标志加四个计数器、
 * SF32PaperRenderer 的 needs_gray_flush 兜底、epd_display 的七个 force_*_next。
 * 每一层都会覆盖上层的决定，出问题很难查——这一轮照片的暗端整形就是被后台解码
 * 线程置了标志，漏到了无关的帧上。
 *
 * 现在只有这个模块向驱动发刷新请求。页面只表达意图（为什么要刷），不点名波形；
 * 画面内容由调用方用 UiFrame 描述。优先级和计数器全部收在这里，改刷新行为只改
 * 这一个文件。
 */
#include <stdint.h>
#include <rtthread.h>

class Renderer;

#ifdef __cplusplus
extern "C" {
#endif

/* 一帧画面的内容特征：谁在画，谁填这里。决策只看内容，不看是谁调的。 */
typedef struct
{
  uint8_t gray;       /* 0 = 纯黑白；1 = 有抗锯齿灰阶；2 = 照片 / 16 级抖动图 */
  uint8_t fast_page;  /* 页面声明自己可以走快速刷新 */
  uint8_t gray_exact; /* 这一帧灰阶必须一次到位，不能先快翻再补 */
  int wipe_dir;       /* 水波纹翻页方向：0 = 无，+1 / -1 */
  int region_x0;      /* 小控件局部刷新脏区（UI x 区间 [x0,x1)）；x1<=x0 = 整页。
                       * 只在没有更强整页意图时生效，走 GL16 clean + 驱动脏区；
                       * 调用方保证本帧变化全在区间内（开关/步进/滑条/状态栏）。 */
  int region_x1;
} UiFrame;

/* 一次性意图：调用方只说“为什么要刷”，用哪个波形由这里决定。可多次、可合并。 */
enum
{
  UI_REFRESH_CLEAN = 1,   /* 必须把上一页残影彻底清掉（打开书籍 / 设置 / 下拉栏） */
  UI_REFRESH_WHITE_FIRST, /* 先整屏刷白再落位（照片换图，灰阶才准） */
  UI_REFRESH_GRAY_ONCE,   /* 这一帧走灰阶差分（tab 切换等大面积变化） */
  UI_REFRESH_GL16_CLEAN,  /* 清洁灰阶差分：GL16 + 白底/黑字对角维护（翻页与 UI 控件清残影） */
  UI_REFRESH_REINFORCE,   /* 无黑闪的整屏重驱 */
  UI_REFRESH_ALL_ROWS,    /* 整页全行刷新，消除页边竖向侧痕 */
  UI_REFRESH_WHITE_FULL,  /* 白场全刷：清残影但不黑闪 */
  UI_REFRESH_FAST_BW,     /* 抗锯齿快翻：先黑白 10 帧，停顿后再补灰阶 */
};

/* 空闲时该做什么 */
enum
{
  UI_IDLE_NONE = 0,
  UI_IDLE_POLISH,   /* 用当前帧缓冲补一次 GL16，不重绘（抗锯齿润色 / 静置抗衰减） */
  UI_IDLE_REDRAW,   /* 意图已经置好，调用方 markDirty 后正常走一帧 */
};

/* ---- 页面侧 ---- */
void ui_refresh_request(int what);
/* 整页切换（入栈 / 出栈 / tab 切换）：内部按设置决定走水波纹还是灰阶差分 */
void ui_refresh_page_switch(int direction, int ripple_on);
void ui_refresh_cancel_wipe(void);

/* ---- 每帧唯一出口 ---- */
/* 画之前调：需要先整屏刷白时就把白刷掉，返回是否刷了 */
int ui_refresh_white_first(Renderer *r);
/* 画完、flush 之前调：决策并通知驱动。返回这一帧实际选的波形名（诊断用） */
const char *ui_refresh_frame(Renderer *r, const UiFrame *f);
/* flush 完成：记账 */
void ui_refresh_note_flush(void);
/* 系统页 / 提示页绕过 UiApp 时使用：仍由本模块选波形并提交，调用方不再碰驱动。 */
void ui_refresh_flush_direct(Renderer *r, int what);
/* 不重绘、直接用当前帧缓冲补一次 GL16（抗锯齿润色 / 静置抗衰减） */
void ui_refresh_polish(Renderer *r);
/* 主循环空闲时调：停顿补刷 / 清残影 / 抗衰减 */
int ui_refresh_idle(Renderer *r, int dirty, int top_is_reader);

/* 刷新配置唯一入口是刷新三档预设（refresh_preset.h），不在这里另开后门。 */
/* ---- 诊断 ---- */
void ui_refresh_dump(void);

#ifdef __cplusplus
}
#endif
