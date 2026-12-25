#include <rtthread.h>
#include <rthw.h>
#include <math.h>
#include <string.h>
#include "epd_driver.h"
#include "drv_epic.h"
#include "ui_gpu.h"

extern "C" int mpu_dcache_clean(void *data, uint32_t size);
extern "C" int ui_gpu_self_test(void);
extern "C" int mpu_dcache_invalidate(void *data, uint32_t size);

namespace
{
  enum { FB_ROWS = 758, FB_COLS = 1024, FB_ROW_BYTES = FB_COLS / 2 };

  bool s_wanted = false;    /* 用户打开了开关 */
  int s_state = 0;          /* 自检状态：0 还没做，1 通过，-1 失败 */
  uint32_t s_mode = EPIC_OUTPUT_GRAY4;
  uint32_t s_lut[256];
  bool s_lut_ready = false;
  EPIC_HandleTypeDef s_epic;          /* 自己的加速器句柄：固件里没有链接 SDK 的驱动封装 */
  EZIP_HandleTypeDef s_ezip_dummy;
  EPIC_TypeDef s_ram_epic;            /* 加速器寄存器的内存副本：硬件忙时指令先写到这里排队 */
  bool s_epic_ready = false;
  bool s_upscale = false;   /* 目标可以比原图大（照片全屏查看）；阅读插图保持原大小 */

  uint8_t s_gamma[256];
  bool s_gamma_ready = false;

  /* 按“偶数 y 在低 4 位”读出一个屏幕像素（缓冲共 rows 行，每行 cols 像素） */
  inline int nibble_at(const uint8_t *buf, int rows, int cols, int x, int y)
  {
    const uint8_t b = buf[(size_t)(rows - 1 - x) * (cols / 2) + (y >> 1)];
    return (y & 1) ? (b >> 4) : (b & 0x0F);
  }

  void build_tables()
  {
    if (!s_gamma_ready)
    {
      for (int v = 0; v < 256; v++)
        s_gamma[v] = (uint8_t)(255.0f * powf(v / 255.0f, 1.0f / 0.8f) + 0.5f);
      s_gamma_ready = true;
    }
    if (!s_lut_ready)
    {
      /* L8 输入要配一张“亮度 → 颜色”的查找表；这里让颜色等于校正后的灰阶亮度 */
      for (int v = 0; v < 256; v++)
      {
        const uint32_t g = s_gamma[v];
        s_lut[v] = (0xFFu << 24) | (g << 16) | (g << 8) | g;
      }
      s_lut_ready = true;
    }
  }

  /* 一次加速器缩放：源图 in（iw 列 × ih 行，L8），输出到 out 的矩形（ow 列 × orows 行，
   * 每行 total_cols 像素，GRAY4）。返回加速器是否正常执行。 */
  bool run_epic(const uint8_t *in, int iw, int ih, uint8_t *out, int ow, int orows, int total_cols,
                uint32_t out_mode)
  {
    EPIC_TransformCfgTypeDef rot;
    EPIC_BlendingDataType fg, bg;
    HAL_EPIC_RotDataInit(&rot);
    /* 缩放系数取“不小于目标”的一侧，保证最后一个像素行/列也被画到 */
    rot.scale_x = (uint32_t)((uint64_t)iw * EPIC_INPUT_SCALE_NONE / ow);
    rot.scale_y = (uint32_t)((uint64_t)ih * EPIC_INPUT_SCALE_NONE / orows);
    if (rot.scale_x == 0) rot.scale_x = 1;
    if (rot.scale_y == 0) rot.scale_y = 1;
    rot.pivot_x = 0;
    rot.pivot_y = 0;

    HAL_EPIC_BlendDataInit(&fg);
    fg.data = (uint8_t *)in;
    fg.color_mode = EPIC_INPUT_L8;
    fg.lookup_table = (uint8_t *)s_lut;
    fg.lookup_table_size = EPIC_MAX_LOOKUP_TABLE_CNT;
    fg.width = (uint16_t)iw;
    fg.height = (uint16_t)ih;
    fg.total_width = (uint16_t)iw;
    fg.x_offset = 0;
    fg.y_offset = 0;

    HAL_EPIC_BlendDataInit(&bg);
    bg.data = out;
    bg.color_mode = out_mode;
    bg.width = (uint16_t)ow;
    bg.height = (uint16_t)orows;
    bg.total_width = (uint16_t)total_cols;
    bg.x_offset = 0;
    bg.y_offset = 0;
    bg.data_size = (uint32_t)total_cols * orows / 2;

    const size_t in_bytes = (size_t)iw * ih;
    const size_t out_bytes = (size_t)(total_cols / 2) * orows;
    mpu_dcache_clean((void *)in, in_bytes);
    mpu_dcache_clean(out, out_bytes);

    if (!s_epic_ready)
    {
      memset(&s_epic, 0, sizeof(s_epic));
      memset(&s_ezip_dummy, 0, sizeof(s_ezip_dummy));
      s_epic.Instance = hwp_epic;
      s_epic.hezip = &s_ezip_dummy;
      s_epic.RamInstance = &s_ram_epic;
      if (HAL_OK != HAL_EPIC_Init(&s_epic)) return false;
      s_epic_ready = true;
    }
    HAL_StatusTypeDef st = HAL_EPIC_Rotate(&s_epic, &rot, &fg, &bg, &bg, 0xFF);
    mpu_dcache_invalidate(out, out_bytes);
    return st == HAL_OK;
  }

  /* 自检：用一张四个色块的图核对方向、镜像、缩放和半字节顺序 */
  bool self_test(uint32_t mode)
  {
    /* 源图 64 × 32：左半暗、右半亮，上下镜像成交错的四块 */
    static uint8_t tin[64 * 32];
    static uint8_t tout[128 * 64 / 2];
    const int sw = 64, sh = 32;
    for (int k = 0; k < sw; k++)
      for (int j = 0; j < sh; j++)
        tin[k * sh + j] = (((k < sw / 2) != (j < sh / 2)) ? 32 : 224);

    /* 1:1 画到 64 × 32，逐像素核对 */
    memset(tout, 0x55, sizeof(tout));
    if (!run_epic(tin, sh, sw, tout, sh, sw, sh, mode)) return false;
    for (int x = 0; x < sw; x++)
      for (int y = 0; y < sh; y++)
      {
        const int want = (((x < sw / 2) != (y < sh / 2)) ? 224 : 32) >> 4;
        const int got = nibble_at(tout, sw, sh, x, y);
        if (got < want - 1 || got > want + 1) return false;
      }

    /* 再放大 2 倍画到 128 × 64，核对四个色块的中心 */
    memset(tout, 0x55, sizeof(tout));
    if (!run_epic(tin, sh, sw, tout, sh * 2, sw * 2, sh * 2, mode)) return false;
    const int px[4] = {32, 96, 32, 96}, py[4] = {16, 16, 48, 48};
    const int pw[4] = {224, 32, 32, 224};
    for (int i = 0; i < 4; i++)
    {
      const int want = pw[i] >> 4;
      const int got = nibble_at(tout, sw * 2, sh * 2, px[i], py[i]);
      if (got < want - 1 || got > want + 1) return false;
    }
    return true;
  }
}

const uint8_t *UiGpuCapture::gpu_gamma_table()
{
  if (!s_gamma_ready)
  {
    for (int v = 0; v < 256; v++)
      s_gamma[v] = (uint8_t)(255.0f * powf(v / 255.0f, 1.0f / 0.8f) + 0.5f);
    s_gamma_ready = true;
  }
  return s_gamma;
}

extern "C" void ui_gpu_init(void)
{
  s_wanted = false;
  s_state = 0;
}

extern "C" void ui_gpu_set_enabled(int on)
{
  s_wanted = on != 0;
  rt_kprintf("[gpu] acceleration %s\n", s_wanted ? "on" : "off");
}

extern "C" int ui_gpu_enabled(void)
{
  return s_wanted ? 1 : 0;
}

extern "C" void ui_gpu_set_upscale(int on)
{
  s_upscale = on != 0;
}

extern "C" int ui_gpu_target(int src, int box)
{
  return (s_upscale || src > box) ? box : src;
}

#ifdef RT_USING_FINSH
#include <finsh.h>
static void gputest(int argc, char **argv)
{
  (void)argc; (void)argv;
  rt_kprintf("[gpu] test start\n");
  const int t = ui_gpu_self_test();
  rt_kprintf("[gpu] test result %d\n", t);
}
MSH_CMD_EXPORT(gputest, run graphics accelerator self test);
#endif

extern "C" void ui_gpu_abort(void)
{
  s_state = -1;
}

extern "C" int ui_gpu_available(void)
{
  return (s_wanted && s_state >= 0) ? 1 : 0;   /* 还没自检时先按可用处理，第一次使用时自检 */
}

extern "C" int ui_gpu_self_test(void)
{
  build_tables();
  if (self_test(EPIC_OUTPUT_GRAY4)) { s_mode = EPIC_OUTPUT_GRAY4; return 1; }
  if (self_test(EPIC_OUTPUT_GRAY4_SWAP)) { s_mode = EPIC_OUTPUT_GRAY4_SWAP; return 2; }
  return 0;
}

extern "C" int ui_gpu_rect_ok(int x, int y, int w, int h)
{
  if (w < 8 || h < 8) return 0;
  if (x < 0 || y < 0 || x + w > FB_ROWS || y + h > FB_COLS) return 0;
  /* 半字节对齐：加速器按整字节写，目标矩形的上下边要落在偶数行上 */
  if (y & 1) return 0;
  if (h & 1) return 0;
  return 1;
}

extern "C" int ui_gpu_scale_t(const uint8_t *t, int sw, int sh, uint8_t *fb, int x, int y, int w, int h)
{
  if (!s_wanted || s_state < 0) return 0;
  if (!t || !fb || !ui_gpu_rect_ok(x, y, w, h) || sw < 1 || sh < 1) return 0;
  if (s_state == 0)
  {
    build_tables();
    /* 先按“偶数像素在低 4 位”试，不对再试另一种半字节顺序 */
    const int t = ui_gpu_self_test();
    if (t == 1 || t == 2) s_state = 1; else s_state = -1;
    rt_kprintf("[gpu] self test %s\n", s_state == 1 ? "passed" : "FAILED, software path kept");
    if (s_state < 0) return 0;
  }
  /* 屏幕矩形 (x, y, w, h) 在帧缓冲里是：行 757-x-w+1 … 757-x，列 y … y+h-1 */
  uint8_t *out = fb + (size_t)(FB_ROWS - x - w) * FB_ROW_BYTES + (y >> 1);
  const rt_tick_t t0 = rt_tick_get();
  const bool ok = run_epic(t, sh, sw, out, h, w, FB_COLS, s_mode);
  rt_kprintf("[gpu] scale %dx%d -> %dx%d %s %dms\n", sw, sh, w, h, ok ? "ok" : "FAILED",
             (int)(rt_tick_get() - t0));
  return ok ? 1 : 0;
}
