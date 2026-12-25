# -*- coding: utf-8 -*-
"""真机截图：通过串口让设备执行 fbdump，把界面帧缓冲还原成图片。
用法: python shot.py out.png ["uitap 190 934" "uitap 115 250" ...]
每个动作执行后等 3.5 秒再截屏。"""
import re
import sys
import time

import serial
from PIL import Image

import os
PORT = os.environ.get('BC601_PORT', 'COM3')
EPD_W, EPD_H = 1024, 758   # 帧缓冲：每行 1024 像素（屏幕竖向），共 758 行（屏幕横向）


def capture(out, actions=()):
    s = serial.Serial(PORT, 1000000, timeout=0.5)
    for a in actions:
        s.reset_input_buffer()
        s.write((a + '\r\n').encode())
        time.sleep(3.5)
    s.reset_input_buffer()
    s.write(b'uishot\r\n')
    buf = b''
    t0 = time.time()
    while time.time() - t0 < 90:
        buf += s.read(65536)
        if b'FBDUMP END' in buf:
            break
    s.close()
    fb = bytearray([255]) * (EPD_W * EPD_H // 2)   # 缺失的数据按白色处理
    got = 0
    for m in re.finditer(rb'\r?\nFB([0-9A-F]{6}):((?:[0-9A-F]{2}){1,64})', buf):
        off = int(m.group(1), 16)
        data = bytes.fromhex(m.group(2).decode())
        fb[off:off + len(data)] = data
        got += len(data)
    print('captured %d / %d bytes' % (got, len(fb)))
    raw = bytearray()
    stride = EPD_W // 2
    for ux in range(EPD_H):
        base = (EPD_H - 1 - ux) * stride
        for b in fb[base:base + stride]:
            raw.append((b & 15) * 17)
            raw.append((b >> 4) * 17)
    img = Image.frombytes('L', (EPD_W, EPD_H), bytes(raw))
    img.transpose(Image.Transpose.TRANSPOSE).save(out)
    print('saved', out)


if __name__ == '__main__':
    capture(sys.argv[1], sys.argv[2:])
