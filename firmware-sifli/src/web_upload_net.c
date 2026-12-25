/* lwIP 套接字封装。本工程未启用 SAL，直接用 lwIP 原生 API。 */
#include "web_upload_net.h"
#include <string.h>
#include <rtthread.h>
#include <lwip/sockets.h>
#include <lwip/inet.h>
#include <lwip/netif.h>
#include <lwip/ip_addr.h>

int net_listen(uint16_t port)
{
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return -1;
  int opt = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
  struct timeval tv; tv.tv_sec = 0; tv.tv_usec = 200000;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  struct sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = INADDR_ANY;
  if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(fd, 2) < 0)
  { closesocket(fd); return -1; }
  return fd;
}

int net_accept(int lfd)
{
  struct sockaddr_in c; socklen_t l = sizeof(c);
  return accept(lfd, (struct sockaddr *)&c, &l);
}

void net_set_recv_timeout(int fd, int sec)
{
  struct timeval tv; tv.tv_sec = sec; tv.tv_usec = 0;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
}

int net_recv(int fd, void *buf, int len) { return recv(fd, buf, len, 0); }
int net_send(int fd, const void *buf, int len) { return send(fd, buf, len, 0); }
void net_close(int fd) { closesocket(fd); }

void net_url(char *buf, int cap, uint16_t port)
{
  const char *ip = "0.0.0.0";
  if (netif_default) ip = ipaddr_ntoa(&netif_default->ip_addr);
  rt_snprintf(buf, cap, "http://%s:%u/", ip, (unsigned)port);
}

