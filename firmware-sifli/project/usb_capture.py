# -*- coding: utf-8 -*-
"""抓取 COM10 控制台日志 N 秒，用于捕捉 USB 枚举/ MSC 读写/崩溃"""
import sys, time, serial

PORT = sys.argv[1] if len(sys.argv) > 1 else 'COM10'
SECS = int(sys.argv[2]) if len(sys.argv) > 2 else 240
OUT = sys.argv[3] if len(sys.argv) > 3 else r'D:\code\EPD_Reader\epdiy-epub\project\usbtest_capture.log'

s = serial.Serial(PORT, 1000000, timeout=0.2)
s.reset_input_buffer()
t0 = time.time()
buf = []
print('capture start', PORT, SECS, 's ->', OUT, flush=True)
with open(OUT, 'wb') as f:
    while time.time() - t0 < SECS:
        try:
            data = s.read(4096)
        except Exception as e:
            print('read error', e, flush=True)
            break
        if data:
            f.write(data)
            f.flush()
            try:
                txt = data.decode('utf-8', 'replace')
                sys.stdout.write(txt)
                sys.stdout.flush()
            except Exception:
                pass
s.close()
print('\ncapture done', flush=True)
