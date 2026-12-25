#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
bt_send_file.py — 通过蓝牙串口（SPP/RFCOMM）向 INK601 阅读器发送文件。

设备端：设置 → 蓝牙与联网 → 打开蓝牙并配对手机/电脑，
       「蓝牙传文件」保持允许接收。服务名 INK601-File（标准 SPP UUID 0x1101）。
文件保存到设备存储卡 /sdcard/Bluetooth/，书籍会自动进入书架。

依赖（二选一）：
  1) PyBluez（推荐，Windows 需 Python <= 3.10，Linux 需 bluez 开发库）
       pip install pybluez
     脚本自动做 SDP 服务搜索，无需知道通道号。
  2) Windows 原生蓝牙套接字（无需第三方库）：
       需要 RFCOMM 通道号，用 --channel 指定。

用法：
  python bt_send_file.py AA:BB:CC:DD:EE:FF 三体.epub
  python bt_send_file.py AA:BB:CC:DD:EE:FF 三体.epub --channel 2
  python bt_send_file.py --scan          # 搜索附近蓝牙设备（需 PyBluez）

协议（小端，停等流控）：
  头 16 字节: 'INKF' ver=1 name_len(u8) 保留(u16) size(u32) crc32(u32)
  随后 name_len 字节 UTF-8 文件名，再后是文件内容。
  设备应答 9 字节: 'INKA' status(u8) received(u32)，
  status 0=继续 1=完成 2=出错。
"""
import argparse
import os
import socket
import struct
import sys
import zlib

CHUNK = 1024
ACK_LEN = 9


def build_header(name: bytes, data_len: int, crc: int) -> bytes:
    return struct.pack("<4sBBHII", b"INKF", 1, len(name), 0, data_len, crc)


def recv_exact(sock, n, timeout=15.0):
    sock.settimeout(timeout)
    buf = b""
    while len(buf) < n:
        part = sock.recv(n - len(buf))
        if not part:
            raise ConnectionError("连接被设备关闭")
        buf += part
    return buf


def wait_ack(sock, expected_received, total):
    """读应答直到累计接收字节达到 expected；status=1 表示全部完成。"""
    while True:
        ack = recv_exact(sock, ACK_LEN)
        if ack[:4] != b"INKA":
            raise ConnectionError("应答格式错误: %r" % ack)
        status = ack[4]
        received = struct.unpack("<I", ack[5:9])[0]
        if status == 2:
            raise RuntimeError("设备报告错误（received=%d），请查看设备屏幕提示" % received)
        if status == 1:
            if received != total:
                raise RuntimeError("设备完成但字节数不符: %d != %d" % (received, total))
            return True
        if received >= expected_received:
            return False


def connect_pybluez(addr):
    import bluetooth  # PyBluez
    print("搜索 SPP 服务…")
    services = bluetooth.find_service(address=addr, uuid="1101")
    if not services:
        services = bluetooth.find_service(address=addr, name="INK601-File")
    if not services:
        raise RuntimeError("未找到 INK601-File 服务，请确认设备已开启蓝牙传文件")
    svc = services[0]
    print("连接 %s 通道 %s…" % (addr, svc["port"]))
    sock = bluetooth.BluetoothSocket(bluetooth.RFCOMM)
    sock.connect((addr, svc["port"]))
    return sock


def connect_windows(addr, channel):
    if not hasattr(socket, "AF_BTH"):
        raise RuntimeError("当前平台不支持原生蓝牙套接字，请安装 PyBluez")
    sock = socket.socket(socket.AF_BTH, socket.SOCK_STREAM, socket.BTHPROTO_RFCOMM)
    sock.connect((addr, channel))
    return sock


def send_file(sock, path):
    data = open(path, "rb").read()
    name = os.path.basename(path).encode("utf-8")
    if len(name) > 120:
        raise ValueError("文件名过长（UTF-8 超过 120 字节）")
    if not data:
        raise ValueError("文件为空")
    if len(data) > 64 * 1024 * 1024:
        raise ValueError("文件超过 64MB 上限")
    crc = zlib.crc32(data) & 0xFFFFFFFF

    sock.sendall(build_header(name, len(data), crc) + name)
    wait_ack(sock, 0, len(data))

    sent = 0
    last_pct = -1
    while sent < len(data):
        chunk = data[sent:sent + CHUNK]
        sock.sendall(chunk)
        sent += len(chunk)
        done = wait_ack(sock, sent, len(data))
        pct = sent * 100 // len(data)
        if pct != last_pct:
            sys.stdout.write("\r传输 %d%%  (%d / %d KB)" % (pct, sent // 1024, len(data) // 1024))
            sys.stdout.flush()
            last_pct = pct
        if done:
            break
    print()
    if sent != len(data):
        raise RuntimeError("传输未完成")
    print("完成：%s 已保存到设备存储卡 Bluetooth 目录" % os.path.basename(path))


def main():
    ap = argparse.ArgumentParser(description="通过蓝牙 SPP 向 INK601 发送文件")
    ap.add_argument("addr", nargs="?", help="设备蓝牙 MAC，如 AA:BB:CC:DD:EE:FF")
    ap.add_argument("file", nargs="?", help="要发送的文件")
    ap.add_argument("--channel", type=int, default=0, help="RFCOMM 通道号（Windows 原生套接字需要）")
    ap.add_argument("--scan", action="store_true", help="搜索附近蓝牙设备（需 PyBluez）")
    args = ap.parse_args()

    if args.scan:
        import bluetooth
        for a in bluetooth.discover_devices(lookup_names=True):
            print(a)
        return

    if not args.addr or not args.file:
        ap.print_help()
        sys.exit(1)
    if not os.path.isfile(args.file):
        print("文件不存在: %s" % args.file)
        sys.exit(1)

    if args.channel:
        sock = connect_windows(args.addr, args.channel)
    else:
        try:
            sock = connect_pybluez(args.addr)
        except ImportError:
            print("未安装 PyBluez。Windows 可用 --channel 指定通道号直连，"
                  "或 pip install pybluez 后重试。")
            sys.exit(1)
    try:
        send_file(sock, args.file)
    finally:
        sock.close()


if __name__ == "__main__":
    main()
