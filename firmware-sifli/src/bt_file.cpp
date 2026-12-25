/*
 * 蓝牙传文件（SPP 接收端）。
 *
 * 协议（小端）：
 *   发送端 → 设备  头 16 字节：'I','N','K','F', ver=1, name_len(u8),
 *                保留(u16), file_size(u32), crc32(u32)，随后 name_len
 *                字节 UTF-8 文件名，再后是 file_size 字节原始内容。
 *   设备 → 发送端  应答 9 字节：'I','N','K','A', status(u8), received(u32)。
 *                status 0=继续 1=完成 2=出错。停等式流控：发送端每发
 *                一段数据等一个应答再继续。
 *
 * 文件保存到 /sdcard/Bluetooth/，先写 .part 临时文件，CRC 校验通过后改名。
 */
#include "bt_file.h"
#include "bt_history.h"

#include <string.h>
#include <stdio.h>
#include <sys/stat.h>
#include <dfs_posix.h>

#include "bts2_app_inc.h"
#include "spp_api.h"
#include "ui/ui_settings.h"
#include "ui/page_root.h"

extern volatile int ui_request_redraw;

/* SPP 被关掉时（定位经典蓝牙问题时临时这么配），整个模块编译成空壳。 */
#ifndef CFG_SPP_SRV
extern "C" {
void bt_file_event(uint16_t type, uint16_t event_id, uint8_t *data, uint16_t data_len)
{ (void)type; (void)event_id; (void)data; (void)data_len; }
int bt_file_state(void) { return 0; }
int bt_file_enabled(void) { return 0; }
int bt_file_parked(void) { return 1; }
void bt_file_set_enabled(int enabled) { (void)enabled; }
const char *bt_file_name(void) { return ""; }
uint32_t bt_file_received(void) { return 0; }
uint32_t bt_file_total(void) { return 0; }
const char *bt_file_status_text(void) { return "未启用"; }
}
#else

namespace
{

/* 上限放到 128MB：收文件是边收边写盘，内存占用和文件大小无关。 */
const uint32_t MAX_FILE_BYTES = 128u * 1024u * 1024u;
const int NAME_CAP = 120;
const char *const SAVE_DIR = "/sdcard/Bluetooth";

enum Phase { PH_IDLE, PH_HEADER, PH_NAME, PH_DATA, PH_DONE, PH_ERROR };

struct Session
{
  bool connected;
  uint8_t chl;
  bt_notify_device_mac_t mac;
  Phase phase;
  uint8_t hdr[16];
  int hdr_got;
  char name[NAME_CAP + 1];
  int name_len;
  int name_got;
  uint32_t size;
  uint32_t crc_expect;
  uint32_t received;
  uint32_t crc_run;
  int fd;
  char final_path[160];
  char tmp_path[168];
};

Session s_sess;
volatile int s_state = 0;      /* 0 等待 1 接收中 2 完成 3 失败 */
char s_status[80] = "等待连接";
uint32_t s_last_redraw_bytes = 0;
/* 1 = 蓝牙回调正在跑（可能正在写卡）。写卡只发生在回调里，
 * 所以主循环卸载 /sdcard 前只要看到它为 0 且没有打开的句柄就是安全的。 */
volatile int s_cb_busy = 0;

uint32_t s_crc_table[256];
bool s_crc_table_ready = false;

void crc_init()
{
  if (s_crc_table_ready) return;
  for (uint32_t i = 0; i < 256; ++i)
  {
    uint32_t c = i;
    for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    s_crc_table[i] = c;
  }
  s_crc_table_ready = true;
}

uint32_t crc_update(uint32_t crc, const uint8_t *p, size_t n)
{
  crc = ~crc;
  for (size_t i = 0; i < n; ++i) crc = s_crc_table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

void set_status(const char *text)
{
  rt_snprintf(s_status, sizeof(s_status), "%s", text);
}

void request_redraw(bool force)
{
  if (force || s_sess.received - s_last_redraw_bytes >= 256 * 1024)
  {
    s_last_redraw_bytes = s_sess.received;
    ui_request_redraw = 1;
  }
}

void send_ack(uint8_t status)
{
  /* bt_interface_spp_send_data_ext 会把 data 交给协议栈，之后由协议栈释放，
   * 传栈上数组会在发送完成后被当成堆指针释放，直接触发内存断言。 */
  uint8_t *ack = (uint8_t *)rt_malloc(9);
  if (!ack) return;
  ack[0] = 'I'; ack[1] = 'N'; ack[2] = 'K'; ack[3] = 'A';
  ack[4] = status;
  uint32_t r = s_sess.received;
  ack[5] = (uint8_t)(r & 0xFF);
  ack[6] = (uint8_t)((r >> 8) & 0xFF);
  ack[7] = (uint8_t)((r >> 16) & 0xFF);
  ack[8] = (uint8_t)((r >> 24) & 0xFF);
  bt_interface_spp_send_data_ext(ack, 9, &s_sess.mac, s_sess.chl);
}

void close_session(bool remove_tmp)
{
  if (s_sess.fd >= 0)
  {
    close(s_sess.fd);
    s_sess.fd = -1;
  }
  if (remove_tmp && s_sess.tmp_path[0]) unlink(s_sess.tmp_path);
}

void fail(const char *why)
{
  close_session(true);
  if (s_sess.name[0])
    bt_history_add_file("蓝牙", s_sess.name, s_sess.received, 0);
  s_sess.phase = PH_ERROR;
  s_state = 3;
  set_status(why);
  send_ack(2);
  request_redraw(true);
}

/* 文件名只保留最后一段，拒绝路径分隔与控制字符。 */
bool sanitize_name(const char *raw, int len, char *out, int cap)
{
  if (len <= 0 || len > NAME_CAP) return false;
  int o = 0;
  for (int i = 0; i < len && o < cap - 1; ++i)
  {
    unsigned char c = (unsigned char)raw[i];
    if (c == '/' || c == '\\' || c == ':' || c < 32) return false;
    out[o++] = (char)c;
  }
  out[o] = 0;
  while (o > 0 && (out[o - 1] == ' ' || out[o - 1] == '.')) out[--o] = 0;
  if (o == 0) { rt_snprintf(out, cap, "received.bin"); }
  return true;
}

bool begin_file()
{
  struct statfs st;
  if (statfs("/sdcard", &st) != 0 || st.f_blocks == 0)
  {
    fail("存储卡未挂载");
    return false;
  }
  mkdir(SAVE_DIR, 0777);
  rt_snprintf(s_sess.final_path, sizeof(s_sess.final_path), "%s/%s", SAVE_DIR, s_sess.name);
  rt_snprintf(s_sess.tmp_path, sizeof(s_sess.tmp_path), "%s/.part_%s", SAVE_DIR, s_sess.name);
  unlink(s_sess.tmp_path);
  s_sess.fd = open(s_sess.tmp_path, O_WRONLY | O_CREAT | O_TRUNC);
  if (s_sess.fd < 0)
  {
    fail("无法创建文件");
    return false;
  }
  s_sess.phase = PH_DATA;
  s_state = 1;
  char msg[96];
  rt_snprintf(msg, sizeof(msg), "正在接收 %s", s_sess.name);
  set_status(msg);
  request_redraw(true);
  return true;
}

void finish_file()
{
  if (s_sess.fd >= 0) { close(s_sess.fd); s_sess.fd = -1; }
  if (s_sess.crc_run != s_sess.crc_expect)
  {
    unlink(s_sess.tmp_path);
    bt_history_add_file("蓝牙", s_sess.name, s_sess.received, 0);
    s_sess.phase = PH_ERROR;
    s_state = 3;
    set_status("校验失败，文件已丢弃");
    send_ack(2);
    request_redraw(true);
    return;
  }
  unlink(s_sess.final_path);
  if (rename(s_sess.tmp_path, s_sess.final_path) != 0)
  {
    unlink(s_sess.tmp_path);
    bt_history_add_file("蓝牙", s_sess.name, s_sess.received, 0);
    s_sess.phase = PH_ERROR;
    s_state = 3;
    set_status("保存失败");
    send_ack(2);
    request_redraw(true);
    return;
  }
  s_sess.phase = PH_DONE;
  s_state = 2;
  char msg[96];
  rt_snprintf(msg, sizeof(msg), "已保存 %s", s_sess.name);
  set_status(msg);
  send_ack(1);
  request_redraw(true);
  rt_kprintf("[btfile] saved %s (%u bytes)\n", s_sess.final_path, (unsigned)s_sess.received);
  bt_history_add_file("蓝牙", s_sess.name, s_sess.received, 1);
  bt_file_received_refresh(s_sess.final_path);
}

/* 逐字节推进状态机；数据段直接写卡。 */
void feed(const uint8_t *p, size_t n)
{
  size_t i = 0;
  while (i < n)
  {
    if (s_sess.phase == PH_HEADER)
    {
      while (i < n && s_sess.hdr_got < 16) s_sess.hdr[s_sess.hdr_got++] = p[i++];
      if (s_sess.hdr_got < 16) return;
      const uint8_t *h = s_sess.hdr;
      if (h[0] != 'I' || h[1] != 'N' || h[2] != 'K' || h[3] != 'F' || h[4] != 1)
      { fail("协议不匹配"); return; }
      s_sess.name_len = h[5];
      s_sess.size = (uint32_t)h[8] | ((uint32_t)h[9] << 8) | ((uint32_t)h[10] << 16) | ((uint32_t)h[11] << 24);
      s_sess.crc_expect = (uint32_t)h[12] | ((uint32_t)h[13] << 8) | ((uint32_t)h[14] << 16) | ((uint32_t)h[15] << 24);
      if (s_sess.name_len <= 0 || s_sess.name_len > NAME_CAP ||
          s_sess.size == 0 || s_sess.size > MAX_FILE_BYTES)
      { fail("文件头无效"); return; }
      s_sess.name_got = 0;
      s_sess.phase = PH_NAME;
      continue;
    }
    if (s_sess.phase == PH_NAME)
    {
      while (i < n && s_sess.name_got < s_sess.name_len)
        s_sess.name[s_sess.name_got++] = (char)p[i++];
      if (s_sess.name_got < s_sess.name_len) return;
      s_sess.name[s_sess.name_got] = 0;
      if (!sanitize_name(s_sess.name, s_sess.name_got, s_sess.name, sizeof(s_sess.name)))
      { fail("文件名无效"); return; }
      crc_init();
      s_sess.crc_run = 0;
      s_sess.received = 0;
      if (!begin_file()) return;
      send_ack(0);
      continue;
    }
    if (s_sess.phase == PH_DATA)
    {
      size_t left = s_sess.size - s_sess.received;
      size_t take = (n - i) < left ? (n - i) : left;
      if (take)
      {
        if (write(s_sess.fd, p + i, take) != (ssize_t)take)
        { fail("写入失败，存储卡可能已满"); return; }
        s_sess.crc_run = crc_update(s_sess.crc_run, p + i, take);
        s_sess.received += (uint32_t)take;
        i += take;
      }
      if (s_sess.received >= s_sess.size) { finish_file(); return; }
      if (i >= n) { send_ack(0); request_redraw(false); return; }
      /* 对端多发（超出声明大小）：丢弃并报错。 */
      fail("数据超出声明大小");
      return;
    }
    /* PH_IDLE / PH_DONE / PH_ERROR：丢弃杂散数据。 */
    return;
  }
}

void reset_session()
{
  close_session(true);
  memset(&s_sess, 0, sizeof(s_sess));
  s_sess.fd = -1;
  s_sess.phase = PH_IDLE;
}

/* s_sess 是静态零初始化：fd 必须是 -1 才代表“未打开”，开机第一次进回调时补上。 */
bool s_sess_inited = false;
void session_ensure_init()
{
  if (s_sess_inited) return;
  s_sess.fd = -1;
  s_sess.phase = PH_IDLE;
  s_sess_inited = true;
}

/* 存储暂停（U 盘模式卸载 /sdcard 前）：断开对端、关掉 .part 句柄并删掉半截文件。
 * 只在蓝牙回调里调用，写卡与卸载不会并发。 */
void abort_for_storage_pause()
{
  bool mid_transfer = (s_sess.phase == PH_HEADER || s_sess.phase == PH_NAME ||
                       s_sess.phase == PH_DATA);
  if (!s_sess.connected && !mid_transfer) return;
  if (s_sess.connected)
    bt_interface_dis_spp_by_addr_and_chl_ext(&s_sess.mac, s_sess.chl);
  reset_session();
  s_sess.connected = false;
  if (mid_transfer)
  {
    s_state = 3;
    set_status("存储已暂停，传输取消");
  }
  else if (s_state == 0)
  {
    set_status("等待连接");
  }
  request_redraw(true);
}

}  // namespace

extern "C" {

/* SDK 会自动注册标准 SPP UUID(0x1101)，这里不再重复注册，
 * 仅覆盖弱符号避免 SDK 默认的三个演示 UUID 被注册。 */
void bt_spp_srv_add_uuid_list(void)
{
}

void bt_file_event(uint16_t type, uint16_t event_id, uint8_t *data, uint16_t data_len)
{
  (void)data_len;
  if (type != BT_NOTIFY_SPP) return;

  session_ensure_init();
  s_cb_busy = 1;

  /* 存储暂停期间一律不接新连接、不写卡：先把可能开着的 .part 句柄收掉。 */
  if (ui_storage_pause_req) abort_for_storage_pause();

  switch (event_id)
  {
  case BT_NOTIFY_SPP_CONN_REQ_IND:
  {
    bt_notify_spp_connect_req_t *req = (bt_notify_spp_connect_req_t *)data;
    /* SDK 约定：0=接受，1=拒绝（SPP_NOTIFY_RESULT_ACCEPT / REJECT）。 */
    req->is_accept = (ui_settings().bt_file_enabled && !ui_storage_pause_req) ? 0 : 1;
    break;
  }
  case BT_NOTIFY_SPP_CONN_IND:
  {
    bt_notify_spp_conn_ind_t *ind = (bt_notify_spp_conn_ind_t *)data;
    if (!ui_settings().bt_file_enabled || ui_storage_pause_req)
    {
      bt_interface_dis_spp_by_addr_and_chl_ext(&ind->mac, ind->srv_chl);
      break;
    }
    reset_session();
    s_sess.connected = true;
    s_sess.mac = ind->mac;
    s_sess.chl = ind->srv_chl;
    s_sess.phase = PH_HEADER;
    s_state = 0;
    set_status("已连接，等待文件");
    request_redraw(true);
    break;
  }
  case BT_NOTIFY_SPP_DATA_IND:
  {
    bt_notify_spp_data_ind_t *ind = (bt_notify_spp_data_ind_t *)data;
    /* 停等流控：写卡完成后再放行下一包。 */
    *(ind->is_flow_ctrl) = 1;
    /* 存储暂停时不再喂数据（上面已收掉句柄），只回数据应答让协议栈继续收包丢弃。 */
    if (s_sess.connected && ind->srv_chl == s_sess.chl && !ui_storage_pause_req)
      feed(ind->payload, ind->payload_len);
    bt_interface_spp_srv_data_rsp_ext(&ind->mac, ind->srv_chl);
    break;
  }
  case BT_NOTIFY_SPP_DISC_IND:
  {
    bt_notify_spp_disc_ind_t *ind = (bt_notify_spp_disc_ind_t *)data;
    if (s_sess.connected && ind->srv_chl == s_sess.chl)
    {
      bool mid_transfer = (s_sess.phase == PH_DATA || s_sess.phase == PH_HEADER ||
                           s_sess.phase == PH_NAME);
      reset_session();
      s_sess.connected = false;
      if (mid_transfer)
      {
        s_state = 3;
        set_status("连接中断，接收已取消");
      }
      else if (s_state == 0)
      {
        set_status("等待连接");
      }
      request_redraw(true);
    }
    break;
  }
  default:
    break;
  }

  s_cb_busy = 0;
}

int bt_file_state(void) { return s_state; }
int bt_file_enabled(void) { return ui_settings().bt_file_enabled ? 1 : 0; }
/* 存储暂停时本模块是否停在任务边界：回调不在跑且没有打开的卡句柄。 */
int bt_file_parked(void)
{
  if (s_cb_busy) return 0;
  /* 只有 PH_DATA 会持有 .part 句柄；其余阶段没有卡 I/O，可安全卸载。 */
  return (s_sess.phase == PH_DATA && s_sess.fd >= 0) ? 0 : 1;
}

void bt_file_set_enabled(int enabled)
{
  ui_settings().bt_file_enabled = enabled ? 1 : 0;
  ui_settings_save_deferred();
  if (!enabled && s_sess.connected)
  {
    bt_interface_dis_spp_by_addr_and_chl_ext(&s_sess.mac, s_sess.chl);
    reset_session();
    s_sess.connected = false;
  }
  s_state = 0;
  set_status(enabled ? "等待连接" : "已关闭");
  ui_request_redraw = 1;
}

const char *bt_file_name(void) { return s_sess.name; }
uint32_t bt_file_received(void) { return s_sess.received; }
uint32_t bt_file_total(void) { return s_sess.size; }
const char *bt_file_status_text(void) { return s_status; }

}  /* extern "C" */
#endif /* CFG_SPP_SRV */
