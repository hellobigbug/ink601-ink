#pragma once

#include "ui_app.h"

// 相册：扫描 TF 卡 /sdcard/Photos 的 jpg/png，3 列网格 + 全屏查看。
class PageAlbum : public UiPage
{
public:
  PageAlbum();
  ~PageAlbum() override;

  const char *name() const override { return "album"; }
  void enter(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;

  static const int MAX_PHOTOS = 64;
  const char *photoPath(int index) const;
  int photoCount() const { return m_count; }

private:
  struct PhotoEntry
  {
    char path[192];
  };

  void rescan();
  bool blitThumb(Renderer *r, int index, int x, int y, int w, int h);
  void invalidateThumbs();

  PhotoEntry m_photos[MAX_PHOTOS];
  int m_count = 0;
  int m_page = 0;
  bool m_scanned = false;
};

// 全屏查看页（由相册 push）
class PagePhotoView : public UiPage
{
public:
  explicit PagePhotoView(PageAlbum *album, int index);
  const char *name() const override { return "photo"; }
  bool opaque() const override { return true; }
  void enter(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;

private:
  void drawPhoto(Renderer *renderer, int ox, int oy, int ow, int oh);

  PageAlbum *m_album;
  int m_index;
  bool m_tools = false;
};