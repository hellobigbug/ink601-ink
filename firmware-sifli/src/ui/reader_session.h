#pragma once

#include <stddef.h>

class Renderer;

/**
 * 新版阅读会话：把 book2 书源、排版与 TTF 字体引擎接到现有页面栈。
 *
 * 所有文件访问在调用线程同步完成，不创建后台排版线程。会话持有当前章节
 * 文本与页表，关闭或更换章节前由调用方保证只从 UI 主循环访问。
 */
class ReaderSession
{
public:
  ReaderSession();
  ~ReaderSession();

  ReaderSession(const ReaderSession &) = delete;
  ReaderSession &operator=(const ReaderSession &) = delete;

  bool open(const char *path, int chapter, int page);
  /** 按章节内正文偏移打开，用于恢复进度与书签。 */
  bool openAt(const char *path, int chapter, size_t chapter_offset);
  void close();
  bool isOpen() const;

  /** 释放全部文件句柄与 PSRAM，保留阅读位置；用于 U 盘模式与休眠前。 */
  void suspend();
  /** 挂起后按保存的位置重新打开。 */
  bool resume();
  bool isSuspended() const;

  int chapterCount() const;
  int chapter() const;
  int page() const;
  int pageCount() const;

  /** 当前页在整章规范化正文里的偏移（跨分段累加），用于持久化。 */
  size_t chapterOffset() const;
  /** 当前页在已加载分段内的偏移，用于重排后恢复。 */
  size_t partOffset() const;
  /** 本章是否被切成多个分段。 */
  bool chapterIsWindowed() const;
  /** 全书进度百分比（0..100），按章节原始字节累计估算。 */
  int bookProgressPct() const;

  bool next();
  bool prev();
  bool goToChapter(int chapter, int page = 0);
  bool goToChapterOffset(int chapter, size_t offset);
  bool goToPage(int page);

  /** 重新读取当前排版设置；part_offset 用于重排后恢复到同一正文位置。 */
  bool refreshLayout(size_t part_offset);

  bool currentPageHasImage() const;

  int navigationCount() const;
  int navigationChapter(int position) const;
  int navigationLevel(int position) const;
  const char *navigationTitle(int position);
  bool goToNavigation(int position);

  void render(Renderer *renderer, unsigned char *framebuffer);

  /** 空闲时推进下一页正文的预绘：每次最多画一行/列，max_ms 时间预算。
   *  返回 1 完成、0 进行中、-1 不可预绘（无下一页/插图页/失败）。 */
  int prefetchStep(int max_ms);
  /** 当前页命中缓存时直接出图（正文拷贝 + 页脚），返回 true；未命中返回 false。 */
  bool renderCached(Renderer *renderer, unsigned char *framebuffer);
  /** 重绘新页面前调用：把仍在屏幕上的上一页整帧存下，供立即回翻命中。 */
  void stashShown(unsigned char *framebuffer);
  /** 浮层返回后帧缓冲已不是书页内容：丢弃“屏幕上是什么页”的记录。 */
  void forgetShown();

  /** 调试：把当前页起始的正文按十六进制打印到串口（msh dumptext）。 */
  void debugDumpText(size_t bytes);
  /** 调试：把整章已加载正文按十六进制打印到串口（msh dumptext all）。 */
  void debugDumpAll(size_t start, size_t bytes);

private:
  struct Impl;
  Impl *m_impl;
};

/* 最近阅读页提取的书摘（供书架继续阅读卡片） */
const char *ui_book_excerpt_for(const char *path);
