# 蓝牙联网、时间同步与蓝牙传文件

适用固件：ink601 自研固件（BC-601）。本文说明四项功能的使用方法与实现要点。

## 1. 蓝牙网络共享（PAN）

设备通过蓝牙 PAN 协议共享手机的网络上网（手机侧开启「蓝牙网络共享/蓝牙 tethering」）。

使用步骤：

1. 设置 → 蓝牙与联网 → 打开「蓝牙」开关，设备进入可发现/可连接状态。
2. 在手机蓝牙设置里配对设备（名称 EPD_Reader）。
3. 手机开启蓝牙网络共享，再在设备「蓝牙联网」行点击连接。状态显示「已联网」即 PAN 连通。
4. 联网后天气自动更新（既有功能），并按设置自动校时。

实现：`src/pan.c`（PAN 服务）、SDK `CFG_PAN`。配对/加密事件只记录手机地址，用户点击
「蓝牙联网」后才调用 `bt_interface_conn_ext(BT_PROFILE_PAN)`；断线会清理连接状态。

## 2. 时间设置与时区

设置 → 蓝牙与联网 → 日期与时间：

- **自动同步时间**：开启后，PAN 联网即经 NTP 校时，之后每 24 小时补一次；
  从未成功过时每分钟重试。
- **时区**：内置 10 个常用时区（UTC-8 至 UTC+12，含 UTC+5:30 印度）。
  状态栏时钟与锁屏日期按所选时区显示。
- **手动设置**：年/月/日/时/分步进调整，立即写入 RTC。开启自动同步时，
  下次联网会再次校准。
- **立即同步**：手动触发一次 NTP 校时。

实现：`src/time_sync.cpp`。RTC 一律存 UTC，本地时间 = UTC + 时区偏移。
NTP 服务器依次为 ntp.aliyun.com、ntp.tencent.com、cn.pool.ntp.org、
time.windows.com（netutils ntp 组件，每台超时 5 秒）。校时在独立线程执行，
不阻塞 UI 与 PAN 线程。设置项 `tz_min` / `time_auto` 存于 `/ui.cfg`。

## 3. 蓝牙传文件（SPP）

设置 → 蓝牙与联网 → 蓝牙传文件：

- 「允许接收」开关（默认开）。关闭后拒绝新的 SPP 连接。服务 UUID 为标准 0x1101，服务名 INK601-File（只注册一个，电脑端只出现一个蓝牙串口）。
- 页面显示连接状态、文件名、进度与结果。
- 文件保存到存储卡 `/sdcard/Bluetooth/`；epub/txt 传完自动触发书架重扫。
- 单文件上限 128MB；文件名 UTF-8 不超过 120 字节，拒绝路径分隔符。
- 先写 `.part_` 临时文件，CRC32 校验通过后才改名落位；中断/校验失败即删除。

### 电脑端发送

```
pip install pybluez          # Windows 需 Python <= 3.10
python tools/bt_send_file.py <设备MAC> 三体.epub
```

Windows 也可不装依赖，用原生蓝牙套接字加通道号直连：

```
python tools/bt_send_file.py <设备MAC> 三体.epub --channel <RFCOMM通道>
```

手机侧可用任意支持 SPP 串口发送的工具按下面协议发送；标准「蓝牙分享」
（OPP 协议）当前协议栈未提供应用层支持，暂不支持。

### 传输协议（小端，停等流控）

发送端 → 设备：

| 偏移 | 字段 | 说明 |
| --- | --- | --- |
| 0 | magic | 'I','N','K','F' |
| 4 | version | 1 |
| 5 | name_len | u8，文件名 UTF-8 字节数（1..120） |
| 6 | reserved | u16，0 |
| 8 | file_size | u32，内容字节数（1..64MB） |
| 12 | crc32 | u32，内容的 CRC32（zlib 多项式） |
| 16 | name | name_len 字节 |
| 16+name_len | data | file_size 字节原始内容 |

设备 → 发送端（9 字节应答）：

| 偏移 | 字段 | 说明 |
| --- | --- | --- |
| 0 | magic | 'I','N','K','A' |
| 4 | status | 0=继续 1=完成 2=出错 |
| 5 | received | u32，已累计接收字节 |

流控：设备对每个 SPP 数据包启用流控（`is_flow_ctrl=1`），写卡完成后调用
`bt_interface_spp_srv_data_rsp_ext` 放行下一包，并回送应答。发送端每发一段
数据等待 `received` 达到已发送字节数的应答再继续；一个数据包可能对应多个
应答，按累计字节数匹配即可。

实现：`src/bt_file.cpp`（SPP 服务端，覆盖 SDK 弱符号 `bt_spp_srv_add_uuid_list`
注册标准 SPP UUID 0x1101，服务名 INK601-File），事件经 `src/pan.c` 转发。
编译开关 `CONFIG_CFG_SPP_SRV=y`（project/proj.conf）。
