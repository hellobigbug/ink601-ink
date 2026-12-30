/*
 * 无线传书 HTTP 上传服务。见 web_upload.h。
 * 套接字经 web_upload_net.c 封装（隔离 lwIP 宏）。单线程顺序处理连接，一次传一个
 * 文件，浏览器端排队逐个上传。静态缓冲避免大栈。默认关闭，独立线程不阻塞 UI。
 */
#include "web_upload.h"
#include "web_upload_net.h"
#include "bt_history.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/stat.h>
#include <dfs_posix.h>

#include "ui/page_root.h"
#include "ota_stage.h"
#include "mem_section.h"

extern volatile int ui_request_redraw;

namespace
{

const uint16_t PORT = 8080;
/* 上限放到 128MB：上传是流式写盘，内存占用和文件大小无关。 */
const uint32_t MAX_BYTES = 128u * 1024u * 1024u;
const char *const SAVE_DIR = "/sdcard/Bluetooth";

rt_mailbox_t s_mb = RT_NULL;
rt_thread_t s_thread = RT_NULL;
/* 线程栈放 PSRAM：SRAM 堆只有 ~125KB，开机阶段触摸驱动还要临时建一个 4KB 线程，
 * 动态栈把堆吃满会触发断言重启（重启后 TF 卡又可能识别不上）。 */
static struct rt_thread s_thread_obj;
L2_NON_RET_BSS_SECT_BEGIN(webup_stack)
L2_NON_RET_BSS_SECT(webup_stack, ALIGN(8) static uint8_t s_thread_stack[6144]);
L2_NON_RET_BSS_SECT_END
volatile int s_want = 0;
volatile int s_running = 0;
volatile int s_state = 0;
/* 1 = 本线程当前不持有任何 /sdcard 句柄、也不会去开新句柄（主循环卸载前据此判断）。
 * 只在处理连接期间为 0：处理完立刻回 1，暂停请求到来时停在任务边界。 */
volatile int s_parked = 1;
/* 暂停等待信号量：存储暂停广播唤醒恢复，1s 超时兜底（同 ui_covers）。 */
struct rt_semaphore s_wake;
volatile int s_wake_ready = 0;
char s_url[64] = "http://0.0.0.0:8080/";
char s_status[80] = "已停止";
char s_last_name[120] = "";
volatile uint32_t s_rx = 0;
volatile uint32_t s_total = 0;
volatile int s_count = 0;

char s_hdr[8192];
uint8_t s_buf[4096];

const char PAGE[] = R"HTML(<!doctype html><html lang=zh><head><meta charset=utf-8>
<meta name=viewport content="width=device-width,initial-scale=1">
<title>INK601 无线传书</title><style>
body{font-family:-apple-system,"PingFang SC","Noto Sans CJK SC","Microsoft YaHei",sans-serif;margin:0;padding:32px 20px;background:#fff;color:#000;max-width:720px;margin:0 auto;line-height:1.6}
h1{font-size:30px;font-weight:600;margin:0 0 8px;letter-spacing:.02em}
p{color:#000;margin:0 0 20px}
#drop{display:block;width:100%;box-sizing:border-box;border:1.5px solid #000;border-radius:6px;padding:26px 16px;text-align:center;font-size:17px;color:#000;background:#fff;cursor:pointer;margin:0 0 8px}
#drop.over,#drop:active{background:#000;color:#fff}
.visually-hidden{position:absolute;width:1px;height:1px;overflow:hidden;clip:rect(0 0 0 0);white-space:nowrap}
hint{display:block;color:#000;font-size:14px;margin:0 0 24px}
ul{list-style:none;padding:0;margin:0}li{border-top:1px solid #000;padding:12px 0;margin:0}
.n{display:block;font-weight:600;word-break:break-all}.s{float:right;font-size:14px}
.bar{height:3px;background:#e5e5e5;margin-top:10px;overflow:hidden}.bar i{display:block;height:100%;width:0;background:#000}
</style></head><body>
<h1>INK601 无线传书</h1>
<p>把书籍传到设备，传完会自动出现在书架。支持 EPUB、TXT 等格式，单个文件不超过 128MB。</p>
<label id=drop for=f role=button tabindex=0>选择文件，或拖到此处</label>
<input id=f class=visually-hidden type=file multiple aria-label="选择要传的书籍文件">
<span class=hint>可以一次选多个文件。传输期间请保持本页打开。</span>
<ul id=list aria-live=polite></ul>
<script>
var f=document.getElementById('f'),list=document.getElementById('list'),drop=document.getElementById('drop');
var queue=[],busy=false;
var why={name:'文件名无效，请改名后重试',size:'文件过大，单个文件不能超过 128MB',sd:'设备存储卡没准备好，请检查后再传',open:'无法写入设备存储卡',short:'传输中断，请重新上传'};
f.onchange=function(){upload([].slice.call(f.files));f.value='';};
drop.onkeydown=function(e){if(e.key=='Enter'||e.key==' '){e.preventDefault();f.click();}};
drop.ondragover=function(e){e.preventDefault();drop.className='over';};
drop.ondragleave=function(){drop.className='';};
drop.ondrop=function(e){e.preventDefault();drop.className='';upload([].slice.call(e.dataTransfer.files));};
function upload(fs){for(var i=0;i<fs.length;i++)queue.push(fs[i]);pump();}
function pump(){if(busy||!queue.length)return;busy=true;var file=queue.shift();if(file.size>128*1024*1024){skip(file,'文件过大，单个文件不能超过 128MB');return;}
var li=document.createElement('li');li.innerHTML='<span class=s></span><span class=n></span><div class=bar><i></i></div>';
li.querySelector('.n').textContent=file.name;list.appendChild(li);
var s=li.querySelector('.s'),bar=li.querySelector('.bar i');s.textContent='等待';
var xhr=new XMLHttpRequest();xhr.open('POST','/upload?name='+encodeURIComponent(file.name));
xhr.upload.onprogress=function(e){if(e.lengthComputable){var p=e.loaded/e.total*100;bar.style.width=p+'%';s.textContent=Math.round(p)+'%';}};
xhr.onload=function(){if(xhr.status==200){s.textContent='完成';bar.style.width='100%';}else{var k='';try{k=JSON.parse(xhr.responseText).err||'';}catch(e){}s.textContent=why[k]||('上传失败（'+xhr.status+'）');}busy=false;pump();};
xhr.onerror=function(){s.textContent='传输中断，请重新上传';busy=false;pump();};
xhr.send(file);}
function skip(file,msg){var li=document.createElement('li');li.innerHTML='<span class=s></span><span class=n></span>';li.querySelector('.n').textContent=file.name;li.querySelector('.s').textContent=msg;list.appendChild(li);busy=false;pump();}
</script></body></html>)HTML";

void set_status(const char *t) { rt_snprintf(s_status, sizeof(s_status), "%s", t); }

/* 接收并顺带检查存储暂停请求。
 * 单次阻塞上限 1s（见 handle_conn 的 net_set_recv_timeout(cfd, 1)），超时继续等，
 * 累计 10 次无数据才判死，与原来 10s 超时语义一致；一旦主循环请求暂停立刻返回，
 * 这样卸载 /sdcard 前最多 1s 就能让出，而不是卡在 10s 的 recv 上。 */
const int RECV_PAUSED = -2;
int recv_parkable(int fd, void *buf, int len)
{
  for (int idle = 0; idle < 10; )
  {
    if (ui_storage_pause_req) return RECV_PAUSED;
    int n = net_recv(fd, buf, len);
    if (n > 0) return n;
    if (n == 0) return 0;   /* 对端正常关闭 */
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) { idle++; continue; }
    return n;               /* 硬错误：按原逻辑立即结束 */
  }
  return -1;
}

void send_all(int fd, const char *p, int len)
{
  int off = 0;
  while (off < len) { int n = net_send(fd, p + off, len - off); if (n <= 0) break; off += n; }
}

void send_resp(int fd, int code, const char *ctype, const char *body, int blen)
{
  const char *st = code == 200 ? "OK" : code == 400 ? "Bad Request" :
                   code == 404 ? "Not Found" : "Error";
  char h[256];
  int hn = rt_snprintf(h, sizeof(h),
    "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n"
    "Connection: close\r\nAccess-Control-Allow-Origin: *\r\n\r\n",
    code, st, ctype, blen);
  send_all(fd, h, hn);
  if (blen > 0) send_all(fd, body, blen);
}

int hexval(char c)
{
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

void url_decode(const char *src, char *dst, int cap)
{
  int o = 0;
  for (int i = 0; src[i] && o < cap - 1; i++)
  {
    if (src[i] == '%' && src[i + 1] && src[i + 2])
    {
      int a = hexval(src[i + 1]), b = hexval(src[i + 2]);
      if (a >= 0 && b >= 0) { dst[o++] = (char)(a * 16 + b); i += 2; continue; }
    }
    if (src[i] == '&') break;
    dst[o++] = src[i] == '+' ? ' ' : src[i];
  }
  dst[o] = 0;
}

/* 只保留文件名本体，去掉路径与危险字符，防目录穿越与 JSON 破坏。 */
void sanitize(char *name)
{
  char *base = name;
  for (char *p = name; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
  char tmp[120]; int o = 0;
  for (char *p = base; *p && o < 100; p++)
  {
    unsigned char c = (unsigned char)*p;
    if (c < 0x20 || c == '"' || c == '\\' || c == ':' || c == '*' ||
        c == '?' || c == '<' || c == '>' || c == '|') continue;
    tmp[o++] = (char)c;
  }
  tmp[o] = 0;
  if (strcmp(tmp, ".") == 0 || strcmp(tmp, "..") == 0) tmp[0] = 0;
  rt_strncpy(name, tmp, 119); name[119] = 0;
}

long header_content_length()
{
  const char *cl = strstr(s_hdr, "Content-Length:");
  if (!cl) cl = strstr(s_hdr, "content-length:");
  if (!cl) return 0;
  return strtol(cl + 15, RT_NULL, 10);
}

void handle_conn(int cfd)
{
  /* 存储暂停（U 盘模式卸载 /sdcard 与 / 前）：不处理新连接，避免与卸载并发写卡。 */
  if (ui_storage_pause_req) return;

  net_set_recv_timeout(cfd, 1);

  int got = 0, hdr_end = -1;
  while (got < (int)sizeof(s_hdr) - 1)
  {
    int n = recv_parkable(cfd, s_hdr + got, sizeof(s_hdr) - 1 - got);
    if (n <= 0) break;
    got += n; s_hdr[got] = 0;
    char *e = strstr(s_hdr, "\r\n\r\n");
    if (e) { hdr_end = (int)(e - s_hdr) + 4; break; }
  }
  if (hdr_end < 0) return;

  long clen = header_content_length();
  char method[8] = {0}, path[512] = {0};
  {
    const char *s = s_hdr; int i = 0;
    while (*s && *s != ' ' && i < 7) method[i++] = *s++;
    if (*s == ' ') s++;
    i = 0;
    while (*s && *s != ' ' && *s != '\r' && i < 511) path[i++] = *s++;
  }

  if (strcmp(method, "GET") == 0)
  {
    if (path[0] == '/' && (path[1] == 0 || path[1] == '?'))
      send_resp(cfd, 200, "text/html; charset=utf-8", PAGE, (int)strlen(PAGE));
    else if (strcmp(path, "/status") == 0)
    {
      char j[256];
      int jn = rt_snprintf(j, sizeof(j),
        "{\"running\":%d,\"state\":%d,\"count\":%d,\"rx\":%u,\"total\":%u}",
        s_running, s_state, s_count, (unsigned)s_rx, (unsigned)s_total);
      send_resp(cfd, 200, "application/json", j, jn);
    }
    else send_resp(cfd, 404, "text/plain", "not found", 9);
    return;
  }

  if (strcmp(method, "POST") == 0 && strncmp(path, "/upload", 7) == 0)
  {
    char name[120] = {0};
    char *q = strchr(path, '?');
    if (q) { char *np = strstr(q, "name="); if (np) url_decode(np + 5, name, sizeof(name)); }
    sanitize(name);
    if (!name[0]) { send_resp(cfd, 400, "application/json", "{\"ok\":false,\"err\":\"name\"}", 26); return; }
    if (clen <= 0 || (uint32_t)clen > MAX_BYTES)
    { send_resp(cfd, 400, "application/json", "{\"ok\":false,\"err\":\"size\"}", 26); return; }

    struct statfs st;
    if (statfs("/sdcard", &st) != 0 || st.f_blocks == 0)
    { send_resp(cfd, 500, "application/json", "{\"ok\":false,\"err\":\"sd\"}", 24); return; }
    mkdir(SAVE_DIR, 0777);

    char final_path[160], tmp_path[168];
    rt_snprintf(final_path, sizeof(final_path), "%s/%s", SAVE_DIR, name);
    rt_snprintf(tmp_path, sizeof(tmp_path), "%s/.part_%s", SAVE_DIR, name);
    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) { send_resp(cfd, 500, "application/json", "{\"ok\":false,\"err\":\"open\"}", 26); return; }

    s_state = 2; s_total = (uint32_t)clen; s_rx = 0;
    rt_strncpy(s_last_name, name, sizeof(s_last_name) - 1);
    set_status("正在接收");
    ui_request_redraw = 1;

    long remaining = clen;
    int in_buf = got - hdr_end;
    if (in_buf > 0)
    {
      int w = in_buf > remaining ? (int)remaining : in_buf;
      write(fd, s_hdr + hdr_end, w); remaining -= w; s_rx += w;
    }
    int paused = 0;
    while (remaining > 0)
    {
      int n = recv_parkable(cfd, s_buf, sizeof(s_buf));
      if (n == RECV_PAUSED) { paused = 1; break; }
      if (n <= 0) break;
      int w = n > remaining ? (int)remaining : n;
      write(fd, s_buf, w); remaining -= w; s_rx += w;
    }
    close(fd);

    if (remaining == 0)
    {
      unlink(final_path);
      rename(tmp_path, final_path);
      /* 书架重扫会读卡：存储暂停期间不触发，等主循环重挂载后由页面自己重扫。 */
      if (!ui_storage_pause_req) bt_file_received_refresh(final_path);
      bt_history_add_file("网页", name, (uint32_t)clen, 1);
      s_count++; s_state = 3;
      set_status("接收完成");
      char j[200];
      int jn = rt_snprintf(j, sizeof(j), "{\"ok\":true,\"size\":%ld}", clen);
      send_resp(cfd, 200, "application/json", j, jn);
      rt_kprintf("[webup] saved %s (%ld bytes)\n", final_path, clen);
    }
    else
    {
      unlink(tmp_path); s_state = 4;
      bt_history_add_file("网页", name, (uint32_t)(clen - remaining), 0);
      set_status(paused ? "存储已暂停，传输取消" : "接收中断");
      send_resp(cfd, 500, "application/json", "{\"ok\":false,\"err\":\"short\"}", 27);
    }
    ui_request_redraw = 1;
    return;
  }

  /* 无线 OTA 暂存：POST /ota 收固件二进制，写 /cache/ota.bin 并 CRC 校验。
   * 只暂存与校验，不切槽（切槽/回滚留待上机 bring-up，见 docs）。 */
  if (strcmp(method, "POST") == 0 && strncmp(path, "/ota", 4) == 0)
  {
    if (clen <= 0 || (uint32_t)clen > 6u * 1024u * 1024u)
    { send_resp(cfd, 400, "application/json", "{\"ok\":false,\"err\":\"size\"}", 26); return; }
    if (ota_stage_open((uint32_t)clen) != 0)
    { send_resp(cfd, 500, "application/json", "{\"ok\":false,\"err\":\"open\"}", 26); return; }
    long remaining = clen;
    int in_buf = got - hdr_end;
    if (in_buf > 0)
    {
      int w = in_buf > remaining ? (int)remaining : in_buf;
      ota_stage_write((const uint8_t *)(s_hdr + hdr_end), w); remaining -= w;
    }
    while (remaining > 0)
    {
      int n = recv_parkable(cfd, s_buf, sizeof(s_buf));
      if (n == RECV_PAUSED) break;
      if (n <= 0) break;
      int w = n > remaining ? (int)remaining : n;
      ota_stage_write((const uint8_t *)s_buf, w); remaining -= w;
    }
    int ok = 0;
    ota_stage_close(&ok);
    if (remaining == 0 && ok)
    {
      char j[160];
      int jn = rt_snprintf(j, sizeof(j), "{\"ok\":true,\"size\":%ld,\"crc\":\"%08x\"}",
                           clen, (unsigned)ota_stage_crc());
      send_resp(cfd, 200, "application/json", j, jn);
      rt_kprintf("[ota] staged %ld bytes crc=%08x\n", clen, (unsigned)ota_stage_crc());
    }
    else
    {
      send_resp(cfd, 500, "application/json", "{\"ok\":false,\"err\":\"short\"}", 27);
    }
    return;
  }

  send_resp(cfd, 404, "text/plain", "not found", 9);
}

void worker_entry(void *param)
{
  (void)param;
  int lfd = -1;
  for (;;)
  {
    /* 存储暂停：停在任务边界（本线程此时不持有卡句柄），等主循环卸载/重挂载完成。 */
    if (ui_storage_pause_req)
    {
      s_parked = 1;
      while (ui_storage_pause_req)
        rt_sem_take(&s_wake, rt_tick_from_millisecond(1000));
    }

    /* 未监听时阻塞等启停消息（100ms 超时兼顾暂停请求响应），不再轮询。 */
    rt_uint32_t msg = 0;
    if (rt_mb_recv(s_mb, &msg,
                   lfd < 0 ? rt_tick_from_millisecond(100) : 0) == RT_EOK)
      s_want = (msg == 1) ? 1 : 0;
    while (rt_mb_recv(s_mb, &msg, 0) == RT_EOK) s_want = (msg == 1) ? 1 : 0;

    if (s_want && lfd < 0)
    {
      lfd = net_listen(PORT);
      if (lfd >= 0)
      {
        s_running = 1; s_state = 1; s_count = 0;
        net_url(s_url, sizeof(s_url), PORT);
        set_status("等待上传");
        rt_kprintf("[webup] listening %s\n", s_url);
      }
      else set_status("启动失败");
      ui_request_redraw = 1;
    }
    if (!s_want && lfd >= 0)
    {
      net_close(lfd); lfd = -1;
      s_running = 0; s_state = 0; set_status("已停止");
      ui_request_redraw = 1;
    }

    if (lfd >= 0)
    {
      int cfd = net_accept(lfd);
      if (cfd >= 0)
      {
        /* 处理连接期间会读写卡：先置 0，主循环据此不会卸载。 */
        s_parked = 0;
        handle_conn(cfd);
        s_parked = 1;
        net_close(cfd);
      }
      else rt_thread_mdelay(20);   /* accept 非阻塞轮询：连接到达延迟上限 20ms */
    }
  }
}

}  // namespace

extern "C" {

void web_upload_init(void)
{
  if (!s_wake_ready)
  {
    rt_sem_init(&s_wake, "webwake", 0, RT_IPC_FLAG_FIFO);
    ui_worker_wake_register(&s_wake);
    s_wake_ready = 1;
  }
  if (s_thread) return;
  s_mb = rt_mb_create("webup", 4, RT_IPC_FLAG_FIFO);
  if (!s_mb) return;
  if (rt_thread_init(&s_thread_obj, "webup", worker_entry, RT_NULL,
                     s_thread_stack, sizeof(s_thread_stack), 23, 10) == RT_EOK)
  {
    s_thread = &s_thread_obj;
    rt_thread_startup(&s_thread_obj);
  }
}

void web_upload_start(void) { if (s_mb) rt_mb_send(s_mb, 1); }
void web_upload_stop(void) { if (s_mb) rt_mb_send(s_mb, 0); }
int web_upload_want(void) { return s_want; }
int web_upload_running(void) { return s_running; }
/* 存储暂停时本线程是否停在任务边界（线程未创建也返回 1）。 */
int web_upload_parked(void) { return (!s_thread || s_parked) ? 1 : 0; }
int web_upload_state(void) { return s_state; }
const char *web_upload_url(void) { return s_url; }
const char *web_upload_status(void) { return s_status; }
const char *web_upload_last_name(void) { return s_last_name; }
uint32_t web_upload_rx(void) { return s_rx; }
uint32_t web_upload_total(void) { return s_total; }
int web_upload_file_count(void) { return s_count; }

}  /* extern "C" */

