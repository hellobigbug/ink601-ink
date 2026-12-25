/*
 * 无线传书（HTTP 上传服务）。
 *
 * 设备在蓝牙 PAN 网络上起一个轻量 HTTP 服务（端口 8080）。手机/电脑浏览器
 * 打开 http://<设备IP>:8080/ ，选择或拖入文件即可上传。浏览器把每个文件以原始
 * 二进制 POST 到 /upload?name=<文件名>，服务端流式写卡（先 .part 再改名），
 * 完成后复用 bt_file_received_refresh 触发书架重扫，EPUB/TXT 自动进入书架。
 *
 * 默认关闭，用户在 设置→蓝牙与联网→无线传书 手动开启。独立线程，不阻塞 UI。
 */
#ifndef WEB_UPLOAD_H
#define WEB_UPLOAD_H

#include <rtthread.h>

#ifdef __cplusplus
extern "C" {
#endif

void web_upload_init(void);          /* 开机创建线程（空闲） */
void web_upload_start(void);         /* 请求开启服务 */
void web_upload_stop(void);          /* 请求停止服务 */
int  web_upload_want(void);          /* 用户是否要求开启 */
int  web_upload_running(void);       /* 服务是否正在监听 */
int  web_upload_state(void);         /* 0 空闲 1 监听 2 接收中 3 完成 4 失败 */
const char *web_upload_url(void);    /* http://<ip>:8080/ */
const char *web_upload_status(void); /* 状态说明 */
const char *web_upload_last_name(void);
uint32_t web_upload_rx(void);        /* 当前文件已收字节 */
uint32_t web_upload_total(void);     /* 当前文件总字节 */
int web_upload_file_count(void);     /* 本次开启已收文件数 */

#ifdef __cplusplus
}
#endif

#endif

