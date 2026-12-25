/* 无线传书的 lwIP 套接字封装（C 实现，隔离 lwIP 宏，避免与 C++ std::bind 冲突）。 */
#ifndef WEB_UPLOAD_NET_H
#define WEB_UPLOAD_NET_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
int  net_listen(uint16_t port);          /* 建监听套接字，accept 带 200ms 超时 */
int  net_accept(int lfd);                /* 取一个连接，超时返回 -1 */
void net_set_recv_timeout(int fd, int sec);
int  net_recv(int fd, void *buf, int len);
int  net_send(int fd, const void *buf, int len);
void net_close(int fd);
void net_url(char *buf, int cap, uint16_t port);  /* http://<netif IP>:port/ */
#ifdef __cplusplus
}
#endif
#endif

