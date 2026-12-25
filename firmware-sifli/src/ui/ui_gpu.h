#pragma once
/**
 * ui_gpu.h — GPU 加速（实验项）
 *
 * 芯片里的图形加速器（EPIC）负责“把一张图缩放后画到屏幕上”这一步。
 * 目前用在照片查看和书籍插图：解码器只管把图片解成灰阶图，
 * 缩放和写进屏幕缓冲由加速器完成，代替原来逐个像素的软件计算。
 *
 * 帧缓冲是横着存的（一行对应屏幕的一列 x，行内是 y），所以交给加速器的
 * 源图要先“转置 + 左右镜像”。UiGpuCapture 在解码时直接按这个摆法写，
 * 省掉一次整图拷贝。
 */
#include <stdint.h>
#include "Renderer.h"

#ifdef __cplusplus
extern "C" {
#endif

void ui_gpu_init(void);
void ui_gpu_set_enabled(int on);
/* 用户是否打开了 GPU 加速 */
int ui_gpu_enabled(void);
/* 加速器自检是否通过（第一次使用时自检；不通过会自动停用并走软件画法） */
int ui_gpu_available(void);
/* 本次运行中停用加速器（出过错时调用，之后都走软件画法） */
void ui_gpu_abort(void);
/* 允许把小图放大到目标框（照片全屏查看用），用完记得关掉 */
void ui_gpu_set_upscale(int on);
/* 给定原图边长和目标框边长，返回加速器路径应画的边长 */
int ui_gpu_target(int src, int box);

/* 目标矩形能否交给加速器：奇偶对齐、不出屏 */
int ui_gpu_rect_ok(int x, int y, int w, int h);

/* 把转置灰阶图 t（sw 行 × sh 列，每像素 1 字节亮度，255 为白）缩放后写进界面帧缓冲 fb
 * 的屏幕矩形 (x, y, w, h)。t[k * sh + j] 是原图第 (sw - 1 - k, j) 个像素。
 * 返回 1 = 已画好；0 = 没画，调用方改用原来的软件画法。 */
int ui_gpu_scale_t(const uint8_t *t, int sw, int sh, uint8_t *fb, int x, int y, int w, int h);

#ifdef __cplusplus
}

/* 解码器输出用的“接收器”：把像素按加速器要的摆法写进缓冲（含软件画法同样的灰阶校正）。 */
class UiGpuCapture : public Renderer
{
public:
  UiGpuCapture(uint8_t *buf, int sw, int sh) : m_buf(buf), m_sw(sw), m_sh(sh) {}
  void draw_pixel(int x, int y, uint8_t color) override
  {
    if (x < 0 || x >= m_sw || y < 0 || y >= m_sh) return;
    m_buf[(size_t)(m_sw - 1 - x) * m_sh + y] = gpu_gamma(color);
  }
  int get_text_width(const char *, bool, bool) override { return 0; }
  int get_fixed_width_words(const char *, const char **, int, bool, bool) override { return 0; }
  void draw_text(int, int, const char *, bool, bool) override {}
  int draw_text2(int, int, const char *, bool, bool) override { return 0; }
  void draw_rect(int, int, int, int, uint8_t) override {}
  void draw_triangle(int, int, int, int, int, int, uint8_t) override {}
  void draw_circle(int, int, int, uint8_t) override {}
  void fill_triangle(int, int, int, int, int, int, uint8_t) override {}
  void fill_rect(int, int, int, int, uint8_t) override {}
  void fill_circle(int, int, int, uint8_t) override {}
  void needs_gray(uint8_t) override {}
  bool has_gray() override { return false; }
  void show_busy() override {}
  void show_img(int, int, int, int, const uint8_t *) override {}
  void clear_screen() override {}
  int get_page_width() override { return m_sw; }
  int get_page_height() override { return m_sh; }
  int get_space_width() override { return 0; }
  int get_line_height() override { return 0; }

  /* 与 EpdiyFrameBufferRenderer::draw_pixel 相同的灰阶校正（255 * (v/255)^(1/0.8)） */
  static uint8_t gpu_gamma(uint8_t v)
  {
    return gpu_gamma_table()[v];
  }

private:
  static const uint8_t *gpu_gamma_table();

  uint8_t *m_buf;
  int m_sw, m_sh;
};
#endif
