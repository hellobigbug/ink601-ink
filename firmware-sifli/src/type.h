#ifndef TYPES_H
#define TYPES_H

/* 系统页状态（常规页面由 src/ui 的 UiApp 页面栈管理，不走此枚举） */
typedef enum {
  MAIN_PAGE,           // 新 UI 主页（页面栈运行中）
  WELCOME_PAGE,        // 欢迎页面（空闲休眠）
  LOW_POWER_PAGE,      // 低电量页面
  CHARGING_PAGE        // 充电页面
} AppUIState;
#endif