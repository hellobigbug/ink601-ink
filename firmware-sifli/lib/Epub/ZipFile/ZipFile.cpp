#ifndef UNIT_TEST
#include <rtdbg.h>
#else
#define LOG_E(args...)
#define LOG_I(args...)
#endif
#include "ZipFile.h"

#include "miniz.h"
#include "epub_mem.h"
#include <string.h>
#define TAG "ZIP"

ZipFile::~ZipFile()
{
  if (m_arch) mz_zip_reader_end((mz_zip_archive *)m_arch);
  if (m_arch) epub_mem_free(m_arch);
}

/* 压缩包目录只解析一次并复用。以前每读一个文件都重新 init：一次要读完整张
 * 中央目录（剑来 48KB，TF 约 256KB/s），开书要读 3 遍、每章再读 1 遍。 */
bool ZipFile::ensure_open()
{
  if (m_arch) return true;
  if (m_arch_tried) return false;
  m_arch_tried = true;
  mz_zip_archive *za = (mz_zip_archive *)epub_mem_malloc(sizeof(mz_zip_archive));
  if (!za) return false;
  memset(za, 0, sizeof(*za));
  if (!mz_zip_reader_init_file(za, m_filename.c_str(), 0))
  {
    ulog_e(TAG, "mz_zip_reader_init_file() failed!");
    ulog_e(TAG, "Error %s\n", mz_zip_get_error_string(za->m_last_error));
    epub_mem_free(za);
    return false;
  }
  m_arch = za;
  return true;
}

uint8_t *ZipFile::read_file_to_memory(const char *filename, size_t *size)
{
  if (!ensure_open()) return nullptr;
  mz_zip_archive *zip_archive = (mz_zip_archive *)m_arch;
  mz_uint32 file_index = 0;
  if (!mz_zip_reader_locate_file_v2(zip_archive, filename, nullptr, 0, &file_index))
  {
    ulog_e(TAG, "Could not find file %s", filename);
    return nullptr;
  }
  mz_zip_archive_file_stat file_stat;
  if (!mz_zip_reader_file_stat(zip_archive, file_index, &file_stat))
  {
    ulog_e(TAG, "mz_zip_reader_file_stat() failed!");
    ulog_e(TAG, "Error %s\n", mz_zip_get_error_string(zip_archive->m_last_error));
    return nullptr;
  }
  size_t file_size = file_stat.m_uncomp_size;
  uint8_t *file_data = (uint8_t *)epub_mem_calloc(file_size + 1, 1);
  if (!file_data)
  {
    ulog_e(TAG, "Failed to allocate memory for %s\n", file_stat.m_filename);
    return nullptr;
  }
  if (!mz_zip_reader_extract_to_mem(zip_archive, file_index, file_data, file_size, 0))
  {
    ulog_e(TAG, "mz_zip_reader_extract_to_mem() failed!");
    ulog_e(TAG, "Error %s\n", mz_zip_get_error_string(zip_archive->m_last_error));
    epub_mem_free(file_data);
    return nullptr;
  }
  if (size) *size = file_size;
  return file_data;
}

bool ZipFile::read_file_to_file(const char *filename, const char *dest)
{
  if (!ensure_open()) return false;
  mz_zip_archive *zip_archive = (mz_zip_archive *)m_arch;
  for (int i = 0; i < (int)mz_zip_reader_get_num_files(zip_archive); i++)
  {
    mz_zip_archive_file_stat file_stat;
    if (!mz_zip_reader_file_stat(zip_archive, i, &file_stat))
    {
      ulog_e(TAG, "mz_zip_reader_file_stat() failed!");
      return false;
    }
    if (strcmp(filename, file_stat.m_filename) == 0)
    {
      ulog_i(TAG, "Extracting %s\n", file_stat.m_filename);
      bool ok = mz_zip_reader_extract_file_to_file(zip_archive, file_stat.m_filename, dest, 0) == MZ_TRUE;
      return ok;
    }
  }
  return false;
}
