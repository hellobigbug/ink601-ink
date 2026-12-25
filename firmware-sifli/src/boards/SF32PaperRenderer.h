#pragma once
extern "C" int epd_display_same_clean_frame(const unsigned char *a, const unsigned char *b, unsigned int bytes);
#include <rtdbg.h>
#include "EpdiyFrameBufferRenderer.h"
#include "miniz.h"
#include "boards/controls/SF32_TouchControls.h"
extern "C" {
#include "mem_section.h"
#include "epub_mem.h"
#include "system_bf0_ap.h"
extern void epd_display_request_full(void);
extern void epd_display_request_gl16(void);
extern void epd_display_request_gl16_clean(void);
extern int epd_display_fast_bw_pending(void);
extern void epd_display_request_wipe(int direction);
extern uint32_t epd_display_wipe_completed(void);
extern void epd_display_note_submit(void);

#ifdef SF32LB52x
#include "epd_pin_defs.h"
#endif
#if defined(SF32LB57X) && defined(BSP_USING_PSRAM2)
L2_NON_RET_BSS_SECT2_BEGIN(frambuf)
#ifdef EPDIY_EPUB_1BPP
L2_NON_RET_BSS_SECT2(frambuf, ALIGN(64) static uint8_t framebuffer1[(EPD_WIDTH * EPD_HEIGHT + 7) / 8]);//1bpp
#else
L2_NON_RET_BSS_SECT2(frambuf, ALIGN(64) static uint8_t framebuffer1[EPD_WIDTH * EPD_HEIGHT / 2]);
#endif

L2_NON_RET_BSS_SECT2_END
#else
L2_NON_RET_BSS_SECT_BEGIN(frambuf)
#ifdef EPDIY_EPUB_1BPP
L2_NON_RET_BSS_SECT(frambuf, ALIGN(64) static uint8_t framebuffer1[(EPD_WIDTH * EPD_HEIGHT + 7) / 8]);//1bpp
#else
L2_NON_RET_BSS_SECT(frambuf, ALIGN(64) static uint8_t framebuffer1[EPD_WIDTH * EPD_HEIGHT / 2]);
#endif

L2_NON_RET_BSS_SECT_END
#endif

}
class SF32PaperRenderer : public EpdiyFrameBufferRenderer {
private:
  // M5EPD_Driver driver;
  rt_device_t lcd_device = NULL;
  uint8_t idle_mode_on = 0;
  uint8_t *m_scan_buffer = nullptr;   // 异步快照扫描缓冲（PSRAM）
  bool m_rescan_pending = false;      // 扫描忙时被推迟的刷屏，poll_rescan 重试
  int m_wipe_request = 0;             // 仅属于下一个 UI 帧
  int m_wipe_deferred = 0;            // 扫描忙时没提交成功的水波纹清屏，poll_rescan 补做
  bool m_completed_once = false;      // 禁止首次或不确定状态下动画
  static struct rt_semaphore s_scan_sem;    // 扫描完成信号量（SF32Paper.cpp 定义）
public:
  SF32PaperRenderer(
      const EpdFont *regular_font,
      const EpdFont *bold_font,
      const EpdFont *italic_font,
      const EpdFont *bold_italic_font,
      const uint8_t *busy_icon,
      int busy_icon_width,
      int busy_icon_height)
      : EpdiyFrameBufferRenderer(regular_font, bold_font, italic_font, bold_italic_font, busy_icon, busy_icon_width, busy_icon_height)
  {
    lcd_device = rt_device_find("lcd");
    if (rt_device_open(lcd_device, RT_DEVICE_OFLAG_RDWR) == RT_EOK)
    {
        struct rt_device_graphic_info info;
        if (rt_device_control(lcd_device, RTGRAPHIC_CTRL_GET_INFO, &info) == RT_EOK)
        {
            rt_kprintf("Lcd info w:%d, h%d, bits_per_pixel %d, draw_align:%d\r\n",
                       info.width, info.height, info.bits_per_pixel, info.draw_align);
        }
    }
    else
    {
        rt_kprintf("Lcd open error!\n");
        return;
    }
#ifdef EPDIY_EPUB_1BPP
    uint16_t framebuffer_color_format = RTGRAPHIC_PIXEL_FORMAT_MONO;
#else
    uint16_t framebuffer_color_format = RTGRAPHIC_PIXEL_FORMAT_GRAY4;
#endif
    rt_device_control(lcd_device, RTGRAPHIC_CTRL_SET_BUF_FORMAT, &framebuffer_color_format);

     m_frame_buffer = (uint8_t *)framebuffer1;
     clear_screen();

     /* 异步快照双缓冲：独立扫描缓冲 + 完成信号量 + tx_complete 回调。
      * LCDC 常驻开启，flush 提交后立即返回，主循环不被 EPD 扫描阻塞。 */
     m_scan_buffer = (uint8_t *)epub_mem_malloc(EPD_WIDTH * EPD_HEIGHT / 2);
     rt_sem_init(&s_scan_sem, "epdscan", 1, RT_IPC_FLAG_FIFO);
     if (lcd_device)
     {
       rt_device_set_tx_complete(lcd_device, lcd_flush_done);
       powerOnLcd();
       rt_graphix_ops(lcd_device)->set_window(0, 0, LCD_HOR_RES_MAX - 1, LCD_VER_RES_MAX - 1);
     }
  }
  ~SF32PaperRenderer()
  {
    // TODO: cleanup and shutdown?
  }
  static rt_err_t lcd_flush_done(rt_device_t dev, void *buffer)
  {
      (void)dev; (void)buffer;
      rt_sem_release(&s_scan_sem);   /* EPD 扫描完成，允许下一次快照提交 */
      return RT_EOK;
  }

  void request_page_wipe(int direction) override { m_wipe_request = direction; }
  void cancel_page_wipe() override { m_wipe_request = 0; m_wipe_deferred = 0; }
  uint32_t completed_page_wipes() const override { return epd_display_wipe_completed(); }

  /* 快照当前 UI 帧到独立缓冲并异步提交。上一次扫描未完成时不阻塞主循环，
   * 置推迟标记由 poll_rescan 重试（帧缓冲内容始终是最新 UI 帧）。 */
  bool submit_async()
  {
    const int wipe = m_wipe_request;
    m_wipe_request = 0;
    if (!lcd_device || !m_scan_buffer)
    {
      if (wipe) epd_display_request_gl16();
      return false;
    }
    const uint32_t same_bytes = EPD_WIDTH * EPD_HEIGHT / 2;
    /* 画面和上一次刷出去的完全一样、上一次又是整屏清屏刷新：不用再刷（每次省下约 0.7 秒） */
    if (!wipe && m_scan_buffer && epd_display_same_clean_frame(m_frame_buffer, m_scan_buffer, same_bytes))
    {
      needs_gray_flush = false;
      return true;
    }
    const bool had_pending = m_rescan_pending;
    if (rt_sem_take(&s_scan_sem, 0) != RT_EOK)
    {
      m_rescan_pending = true;
      if (wipe)
      {
        /* 清屏请求不能丢，但绝不能退化成整屏 GC16：那会让每次翻页都黑闪。
         * 留到这一轮扫描结束后由 poll_rescan 补做，期间这一帧照常走灰阶差分。 */
        m_wipe_deferred = wipe;
        rt_kprintf("[wipe] defer busy\n");
      }
      return false;
    }
    const bool can_wipe = wipe && m_completed_once && !had_pending &&
                          epd_get_rotation() == EPD_ROT_INVERTED_PORTRAIT;
    m_completed_once = true; /* 持有信号量说明前一轮已完成，第一轮后才启用 */
    m_rescan_pending = false;
    m_wipe_deferred = 0;    /* 这一帧已经提交，旧的补做清屏作废（阅读页到期会再发起） */
    const uint32_t bytes = EPD_WIDTH * EPD_HEIGHT / 2;
    memcpy(m_scan_buffer, m_frame_buffer, bytes);
    mpu_dcache_clean(m_scan_buffer, bytes);
    /* 波形由 ui_refresh 决定：这里只处理“水波纹这一轮做不了”的机械降级。 */

    if (wipe && !can_wipe)
    {
      /* 这一轮做不了错相揭示（首帧 / 旋转不对 / 刚有推迟帧）：退回清洁灰阶差分，
       * 白底一样重新落位（只是整屏一起刷）；下一次翻页再走错相扫过。 */
      epd_display_request_gl16_clean();
      rt_kprintf("[wipe] skip pending/first/rotation -> gl16 clean\n");
    }
    else if (wipe) epd_display_request_wipe(wipe);
    /* 其余情况不再在这里改波形：ui_refresh 已经按画面内容选好了。 */
    rt_graphix_ops(lcd_device)->draw_rect_async((const char *)m_scan_buffer,
        0, 0, LCD_HOR_RES_MAX - 1, LCD_VER_RES_MAX - 1);
    epd_display_note_submit();
    return true;
  }

  bool flush_pending() const override { return m_rescan_pending; }

  void poll_rescan() override
  {
    if (!m_rescan_pending || !lcd_device || !m_scan_buffer)
    {
      return;
    }
    const int wipe = m_wipe_deferred;
    /* 有补做的清屏时不能走"画面没变就跳过"：清屏本来就是为了清残影。 */
    if (!wipe && epd_display_same_clean_frame(m_frame_buffer, m_scan_buffer, EPD_WIDTH * EPD_HEIGHT / 2))
    {
      m_rescan_pending = false;   /* 推迟的那一帧和刚刷完的一样，不重复刷 */
      return;
    }
    if (rt_sem_take(&s_scan_sem, 0) != RT_EOK)
    {
      return;
    }
    m_rescan_pending = false;
    m_completed_once = true;
    m_wipe_deferred = 0;
    if (wipe && epd_get_rotation() == EPD_ROT_INVERTED_PORTRAIT)
    {
      epd_display_request_wipe(wipe);   /* 上一轮扫描已完成，这时做清屏是安全的 */
      rt_kprintf("[wipe] deferred run dir=%d\n", wipe);
    }
    /* 补做的清屏之外不再改波形：ui_refresh 已经选好。 */



    needs_gray_flush = false;
    const uint32_t bytes = EPD_WIDTH * EPD_HEIGHT / 2;
    memcpy(m_scan_buffer, m_frame_buffer, bytes);
    mpu_dcache_clean(m_scan_buffer, bytes);
    rt_graphix_ops(lcd_device)->draw_rect_async((const char *)m_scan_buffer,
        0, 0, LCD_HOR_RES_MAX - 1, LCD_VER_RES_MAX - 1);
  }

  void powerOffLcd()
  {    
    // uint8_t idle_mode_on;  
    if (lcd_device)
    {
      idle_mode_on = 1;
        rt_device_control(lcd_device, RTGRAPHIC_CTRL_SET_MODE, (void *)&idle_mode_on);
        rt_kprintf("LCD close\n");

    }
    else
    {
      rt_kprintf("no find lcd device\n");
    }
  }

  void powerOnLcd()
  {

    if (lcd_device)
    {
      idle_mode_on = 0;
      rt_device_control(lcd_device, RTGRAPHIC_CTRL_SET_MODE, (void *)&idle_mode_on);

      rt_kprintf("LCD Open\n");
    }
    else
    {
      rt_kprintf("no find lcd device\n");
    }
  }
 
  void flush_display()
  {
    if (submit_async())
    {
      needs_gray_flush = false;
    }
  }

  bool has_gray()
  {
    return needs_gray_flush;
  }



  void flush_area(int x, int y, int width, int height)
  {
    // 全屏提交；波形选择与快照的实际提交绑定。
    (void)x; (void)y; (void)width; (void)height;
    if (submit_async())
    {
      needs_gray_flush = false;
    }
  }
  virtual bool hydrate()
  {
    ulog_i("M5P", "Hydrating EPD");
    if (EpdiyFrameBufferRenderer::hydrate())
    {
      ulog_i("M5P", "Hydrated EPD");
      // driver.WriteFullGram4bpp(m_frame_buffer);
      // driver.UpdateFull(UPDATE_MODE_GC16);
      return true;
    }
    else
    {
      ulog_i("M5P", "Hydrate EPD failed");
      // reset();
      return false;
    }
  }
  virtual void reset()
  {
    ulog_i("M5P", "Full clear");
    // clear_screen();
    // // flushing to white
    // needs_gray_flush = false;
    // flush_display();
  };
};
