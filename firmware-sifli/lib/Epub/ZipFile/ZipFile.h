#pragma once

#include <string>

class ZipFile
{
private:
  std::string m_filename;
  void *m_arch = nullptr;      /* mz_zip_archive*：只解析一次压缩包目录 */
  bool m_arch_tried = false;

  bool ensure_open();

public:
  explicit ZipFile(const char *filename)
  {
    m_filename = filename;
  }
  ~ZipFile();
  ZipFile(const ZipFile &) = delete;
  ZipFile &operator=(const ZipFile &) = delete;
  // read a file from the zip file allocating the required memory for the data
  uint8_t *read_file_to_memory(const char *filename, size_t *size = nullptr);
  bool read_file_to_file(const char *filename, const char *dest);
};