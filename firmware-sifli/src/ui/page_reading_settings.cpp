#include "page_reading_settings.h"

// 实现全部在 ReaderToolbarPage（浮层与整页共用同一绘制/处理函数，
// 见 overlay_reader_toolbar.cpp）。本文件只保留入口类，避免两套设置面分叉：
// 旧版的分类总览、四 tab 独立实现、预览区与取消/确定确认模型已删除，
// 专家项统一收进排版 tab 的「高级排版」，手势项吸收进翻页 tab。
