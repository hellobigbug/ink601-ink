#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include <rtdbg.h>
#include <map>
#include "tinyxml2.h"
#include "../ZipFile/ZipFile.h"
#include "Epub.h"
#include "epub_mem.h"
static const char *TAG = "EPUB";

bool Epub::find_content_opf_file(ZipFile &zip, std::string &content_opf_file)
{
  // open up the meta data to find where the content.opf file lives
  char *meta_info = (char *)zip.read_file_to_memory("META-INF/container.xml");
  if (!meta_info)
  {
    ulog_e(TAG, "Could not find META-INF/container.xml");
    return false;
  }
  // parse the meta data
  tinyxml2::XMLDocument meta_data_doc;
  auto result = meta_data_doc.Parse(meta_info);
  // finished with the data as it's been parsed
  epub_mem_free(meta_info);
  if (result != tinyxml2::XML_SUCCESS)
  {
    ulog_e(TAG, "Could not parse META-INF/container.xml");
    return false;
  }
  auto container = meta_data_doc.FirstChildElement("container");
  if (!container)
  {
    ulog_e(TAG, "Could not find container element in META-INF/container.xml");
    return false;
  }
  auto rootfiles = container->FirstChildElement("rootfiles");
  if (!rootfiles)
  {
    ulog_e(TAG, "Could not find rootfiles element in META-INF/container.xml");
    return false;
  }
  // find the root file that has the media-type="application/oebps-package+xml"
  auto rootfile = rootfiles->FirstChildElement("rootfile");
  while (rootfile)
  {
    const char *media_type = rootfile->Attribute("media-type");
    if (media_type && strcmp(media_type, "application/oebps-package+xml") == 0)
    {
      const char *full_path = rootfile->Attribute("full-path");
      if (full_path)
      {
        content_opf_file = full_path;
        return true;
      }
    }
    rootfile = rootfile->NextSiblingElement("rootfile");
  }
  ulog_e(TAG, "Could not get path to content.opf file");
  return false;
}

bool Epub::parse_content_opf(ZipFile &zip, std::string &content_opf_file)
{
  // read in the content.opf file and parse it
  char *contents = (char *)zip.read_file_to_memory(content_opf_file.c_str());
  // parse the contents
  tinyxml2::XMLDocument doc;
  auto result = doc.Parse(contents);
  epub_mem_free(contents);
  if (result != tinyxml2::XML_SUCCESS)
  {
    ulog_e(TAG, "Error parsing content.opf - %s", doc.ErrorIDToName(result));
    return false;
  }
  auto package = doc.FirstChildElement("package");
  if (!package)
  {
    ulog_e(TAG, "Could not find package element in content.opf");
    return false;
  }
  // get the metadata - title and cover image
  auto metadata = package->FirstChildElement("metadata");
  if (!metadata)
  {
    ulog_e(TAG, "Missing metadata");
    return false;
  }
  auto title = metadata->FirstChildElement("dc:title");
  if (!title)
  {
    ulog_e(TAG, "Missing title");
    return false;
  }
  m_title = title->GetText();
  auto cover = metadata->FirstChildElement("meta");
  while (cover && cover->Attribute("name") && strcmp(cover->Attribute("name"), "cover") != 0)
  {
    cover = cover->NextSiblingElement("meta");
  }
  if (!cover)
  {
    LOG_W(TAG, "Missing cover");
  }
  auto cover_item = cover ? cover->Attribute("content") : nullptr;
  // read the manifest and spine
  // the manifest gives us the names of the files
  // the spine gives us the order of the files
  // we can then read the files in the order they are in the spine
  auto manifest = package->FirstChildElement("manifest");
  if (!manifest)
  {
    ulog_e(TAG, "Missing manifest");
    return false;
  }
  // create a mapping from id to file name
  auto item = manifest->FirstChildElement("item");
  std::map<std::string, std::string> items;

  while (item)
  {
    std::string item_id = item->Attribute("id");
    std::string href = m_base_path + item->Attribute("href");
    // grab the cover image
    if (cover_item && item_id == cover_item)
    {
      m_cover_image_item = href;
    }
    // 目录文件：按媒体类型找（很多书的 id 并不叫 ncx），兼容旧写法
    const char *media_type = item->Attribute("media-type");
    const char *props = item->Attribute("properties");
    if (media_type && strcmp(media_type, "application/x-dtbncx+xml") == 0)
      m_toc_ncx_item = href;
    else if (item_id == "ncx" && m_toc_ncx_item.empty())
      m_toc_ncx_item = href;
    // EPUB3 导航文档
    if (props && strstr(props, "nav"))
      m_nav_item = href;
    items[item_id] = href;
    item = item->NextSiblingElement("item");
  }
  // find the spine
  auto spine = package->FirstChildElement("spine");
  if (!spine)
  {
    ulog_e(TAG, "Missing spine");
    return false;
  }
  // read the spine
  auto itemref = spine->FirstChildElement("itemref");
  while (itemref)
  {
    auto id = itemref->Attribute("idref");
    if (items.find(id) != items.end())
    {
      m_spine.push_back(std::make_pair(id, items[id]));
    }
    itemref = itemref->NextSiblingElement("itemref");
  }
  return true;
}

namespace
{
void toc_push_trimmed(std::vector<EpubTocEntry> &toc, std::string &title,
                      const std::string &href, const std::string &anchor, int level);
std::string toc_trim(const char *s)
{
  if (!s) return std::string();
  const char *p = s;
  while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
  std::string r = p;
  while (!r.empty() && (r.back() == ' ' || r.back() == '\t' || r.back() == '\r' || r.back() == '\n'))
    r.pop_back();
  return r;
}

/* 去掉链接里的 #锚点（章内定位暂不支持），返回文件部分 */
std::string toc_href_file(const char *src, std::string &anchor)
{
  std::string h = src ? src : "";
  size_t pos = h.find('#');
  if (pos != std::string::npos)
  {
    anchor = h.substr(pos + 1);
    h = h.substr(0, pos);
  }
  return h;
}

/* 收集一个元素下的全部文字（标题可能被 span 等标签拆开） */
void toc_collect_text(tinyxml2::XMLElement *el, std::string &out)
{
  if (!el) return;
  for (auto node = el->FirstChild(); node; node = node->NextSibling())
  {
    auto t = node->ToText();
    if (t && t->Value()) out += t->Value();
    auto e = node->ToElement();
    if (e) toc_collect_text(e, out);
  }
}

/* NCX：navPoint 可以嵌套（卷 -> 章 -> 节），逐层读取并记录层级 */
void toc_walk_navpoint(tinyxml2::XMLElement *np, int level, const std::string &base,
                       std::vector<EpubTocEntry> &toc)
{
  for (; np; np = np->NextSiblingElement("navPoint"))
  {
    std::string title;
    auto label = np->FirstChildElement("navLabel");
    if (label)
    {
      auto text = label->FirstChildElement("text");
      if (text) toc_collect_text(text, title);
    }
    std::string href, anchor;
    auto content = np->FirstChildElement("content");
    if (content) href = toc_href_file(content->Attribute("src"), anchor);
    toc_push_trimmed(toc, title, base + href, anchor, level);
    if (level < 8)
    {
      auto child = np->FirstChildElement("navPoint");
      if (child) toc_walk_navpoint(child, level + 1, base, toc);
    }
  }
}

void toc_push_trimmed(std::vector<EpubTocEntry> &toc, std::string &title, const std::string &href,
                      const std::string &anchor, int level)
{
  title = toc_trim(title.c_str());
  if (title.empty()) title = "(未命名)";
  toc.push_back(EpubTocEntry(title, href, anchor, level));
}

/* EPUB3 导航文档：<nav epub:type="toc"> 里的嵌套 <ol>/<li>/<a> */
void toc_walk_ol(tinyxml2::XMLElement *ol, int level, const std::string &base,
                 std::vector<EpubTocEntry> &toc)
{
  for (auto li = ol->FirstChildElement("li"); li; li = li->NextSiblingElement("li"))
  {
    auto a = li->FirstChildElement("a");
    if (a)
    {
      std::string title, anchor;
      toc_collect_text(a, title);
      std::string href = toc_href_file(a->Attribute("href"), anchor);
      toc_push_trimmed(toc, title, base + href, anchor, level);
    }
    if (level < 8)
    {
      auto child = li->FirstChildElement("ol");
      if (child) toc_walk_ol(child, level + 1, base, toc);
    }
  }
}
}

bool Epub::parse_toc_ncx_file(ZipFile &zip)
{
  // the ncx file should have been specified in the content.opf file
  if (m_toc_ncx_item.empty())
  {
    return false;
  }

  char *ncx_data = (char *)zip.read_file_to_memory(m_toc_ncx_item.c_str());
  if (!ncx_data)
  {
    ulog_e(TAG, "Could not find %s", m_toc_ncx_item.c_str());
    return false;
  }
  tinyxml2::XMLDocument doc;
  auto result = doc.Parse(ncx_data);
  epub_mem_free(ncx_data);
  if (result != tinyxml2::XML_SUCCESS)
  {
    ulog_e(TAG, "Error parsing toc %s", doc.ErrorIDToName(result));
    return false;
  }
  auto ncx = doc.FirstChildElement("ncx");
  if (!ncx) return false;
  auto navMap = ncx->FirstChildElement("navMap");
  if (!navMap) return false;

  /* 链接相对于 OPF 所在目录 */
  toc_walk_navpoint(navMap->FirstChildElement("navPoint"), 0, m_base_path, m_toc);
  ulog_i(TAG, "toc(ncx): %d entries", (int)m_toc.size());
  return !m_toc.empty();
}

bool Epub::parse_toc_nav_file(ZipFile &zip)
{
  if (m_nav_item.empty()) return false;

  char *data = (char *)zip.read_file_to_memory(m_nav_item.c_str());
  if (!data) return false;
  tinyxml2::XMLDocument doc;
  auto result = doc.Parse(data);
  epub_mem_free(data);
  if (result != tinyxml2::XML_SUCCESS) return false;

  /* 找到目录用的那个 nav：epub:type="toc"，找不到就用第一个带 <ol> 的 nav */
  tinyxml2::XMLElement *toc_nav = nullptr;
  for (auto nav = doc.FirstChildElement("nav"); nav; nav = nav->NextSiblingElement("nav"))
  {
    const char *t = nav->Attribute("epub:type");
    if (t && strstr(t, "toc")) { toc_nav = nav; break; }
    if (!toc_nav && nav->FirstChildElement("ol")) toc_nav = nav;
  }
  auto ol = toc_nav ? toc_nav->FirstChildElement("ol") : nullptr;
  if (!ol) return false;

  const std::string base = m_nav_item.substr(0, m_nav_item.find_last_of('/') + 1);
  toc_walk_ol(ol, 0, base, m_toc);
  ulog_i(TAG, "toc(nav): %d entries", (int)m_toc.size());
  return !m_toc.empty();
}

Epub::Epub(const std::string &path) : m_path(path)
{
}

// load in the meta data for the epub file
bool Epub::load()
{
  ZipFile zip(m_path.c_str());
  std::string content_opf_file;
  if (!find_content_opf_file(zip, content_opf_file))
  {
    #ifndef UNIT_TEST
      #ifdef USE_SPIFFS
        ulog_i(TAG, "Is SPIFFs data uploaded?\npio run -t uploadfs");
      #endif
      /* 不再 RT_ASSERT(0)：扫描书库时遇到损坏/非标准 epub 只应跳过该书，
       * 否则一本书坏了会导致整个书架扫描崩掉系统。 */
      ulog_e(TAG, "Could not open ePub: %s (skipped)", m_path.c_str());
    #endif
    return false;
  }
  // get the base path for the content
  m_base_path = content_opf_file.substr(0, content_opf_file.find_last_of('/') + 1);
  if (!parse_content_opf(zip, content_opf_file))
  {
    return false;
  }
  /* TOC 不是必需：很多 EPUB（尤其 EPUB3/仅 nav.xhtml）没有 NCX。
   * 以前这里 return false 会把整本书判成“打不开”→ 阅读页白屏。
   * 现在缺失 TOC 只记录警告，正文按 spine 继续读。 */
  if (!parse_toc_ncx_file(zip))
  {
    m_toc.clear();
    parse_toc_nav_file(zip);
  }
  if (m_toc.empty())
  {
    LOG_W(TAG, "TOC unavailable, continue without TOC: %s", m_path.c_str());
  }
  return true;
}

const std::string &Epub::get_title()
{
  return m_title;
}

const std::string &Epub::get_cover_image_item()
{
  return m_cover_image_item;
}

std::string normalise_path(const std::string &path)
{
  std::vector<std::string> components;
  std::string component;
  for (auto c : path)
  {
    if (c == '/')
    {
      if (!component.empty())
      {
        if (component == "..")
        {
          if (!components.empty())
          {
            components.pop_back();
          }
        }
        else
        {
          components.push_back(component);
        }
        component.clear();
      }
    }
    else
    {
      component += c;
    }
  }
  if (!component.empty())
  {
    components.push_back(component);
  }
  std::string result;
  for (auto &component : components)
  {
    if (result.size() > 0)
    {
      result += "/";
    }
    result += component;
  }
  return result;
}

Epub::~Epub()
{
  delete (ZipFile *)m_zip;
}

uint8_t *Epub::get_item_contents(const std::string &item_href, size_t *size)
{
  /* 复用同一个 ZipFile：压缩包目录只在第一次读正文时解析一次 */
  if (!m_zip) m_zip = new ZipFile(m_path.c_str());
  ZipFile *zip = (ZipFile *)m_zip;
  std::string path = normalise_path(item_href);
  auto content = zip->read_file_to_memory(path.c_str(), size);
  if (!content)
  {
    ulog_e(TAG, "Failed to read item %s", path.c_str());
    return nullptr;
  }
  return content;
}

int Epub::get_spine_items_count()
{
  return m_spine.size();
}

std::string &Epub::get_spine_item(int spine_index)
{
#ifdef __EPUB_SF32LB5x__
  if(spine_index < m_spine.size())
  {
      return m_spine.at(spine_index).second;
  }
  else
  {
      ulog_i(TAG, "get_spine_item index:%d is out_of_range", spine_index);
      spine_index = 0;
      return m_spine.at(spine_index).second;
  }
#else
  try
    {
      return m_spine.at(spine_index).second;
    } catch (const std::out_of_range &oor) {
      
      ulog_i(TAG, "get_spine_item index:%d is out_of_range", spine_index);
      spine_index = 0;
    }
    // if exception is catched return last page
    return m_spine.at(spine_index).second;
#endif
}

EpubTocEntry &Epub::get_toc_item(int toc_index)
{
  return m_toc[toc_index];
}

int Epub::get_toc_items_count()
{
  return m_toc.size();
}

// work out the section index for a toc index
int Epub::get_spine_index_for_toc_index(int toc_index)
{
  // the toc entry should have an href that matches the spine item
  // so we can find the spine index by looking for the href
  for (int i = 0; i < m_spine.size(); i++)
  {
    if (normalise_path(m_spine[i].second) == normalise_path(m_toc[toc_index].href))
    {
      return i;
    }
  }
  ulog_i(TAG, "Section not found");
  // not found - default to the start of the book
  return 0;
}
