#pragma once

#include "ui_app.h"

// 相册：扫描 TF 卡 /sdcard/Photos 的 jpg/png，3 列网格 + 全屏查看。
class PageAlbum : public UiPage
{
public:
  PageAlbum();
  ~PageAlbum() override;

  const char *name() const override { return "album"; }
  bool opaque() const override { return true; }
  void enter(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
  void onPoll(UiApp &app) override;

  static const int MAX_PHOTOS = 64;
  const char *photoPath(int index) const;
  int photoCount() const { return m_count; }
  /* 外部删除照片后刷新列表与缩略图（rescan 内部按需失效缓存）。 */
  void refresh() { rescan(); }

private:
  struct PhotoEntry
  {
    char path[192];
  };

  void rescan();
  void drawStatePage(Renderer *renderer);   /* 长按操作/详情/删除确认整页 */
  bool blitThumb(Renderer *r, int index, int x, int y, int w, int h);
  void invalidateThumbs();

  PhotoEntry m_photos[MAX_PHOTOS];
  int m_count = 0;
  int m_page = 0;
  bool m_scanned = false;
  bool m_del = false;                /* 长按缩略图的删除确认整页 */
  int m_del_index = -1;
  bool m_act = false;                /* 长按缩略图的「详情 / 删除」操作整页 */
  bool m_info = false;               /* 详情整页 */
  int m_act_index = -1;
  unsigned m_thumb_seen = 0;        /* 已反映到画面的缩略图完成计数 */
  rt_tick_t m_thumb_redraw_at = 0;  /* 上次缩略图重绘时刻（节流） */
};

/* 存储暂停时相册缩略图线程是否停在任务边界（未创建也返回 1）。 */
int page_album_worker_parked(void);

// 全屏查看页（由相册 push）
class PagePhotoView : public UiPage
{
public:
  explicit PagePhotoView(PageAlbum *album, int index);
  ~PagePhotoView() override;
  const char *name() const override { return "photo"; }
  bool opaque() const override { return true; }
  void enter(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;

private:
  void drawPhoto(Renderer *renderer, uint8_t *frame, int cw, int ch, int ow, int oh);
  void loadInfo();   /* 按需读取文件名/大小/尺寸/修改时间 */
  void drawStatePage(Renderer *renderer);   /* 操作/详情/删除确认整页 */

  PageAlbum *m_album;
  int m_index;
  bool m_tools = false;
  bool m_menu = false;     /* 操作单：详情/删除 */
  bool m_info = false;     /* 详情整页 */
  bool m_del = false;      /* 删除确认 */
  char m_info_name[128] = {0};
  char m_info_size[32] = {0};
  char m_info_dim[40] = {0};
  char m_info_date[40] = {0};
};
