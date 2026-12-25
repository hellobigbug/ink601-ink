# -*- coding: utf-8 -*-
"""等 CH340 串口出现后抓启动日志（用于设备卡死/崩溃后重启取证）"""
import sys, time
import serial

PORT = sys.argv[1] if len(sys.argv) > 1 else __import__('os').environ.get('BC601_PORT', 'COM3')
WAIT_S = int(sys.argv[2]) if len(sys.argv) > 2 else 120
CAP_S = int(sys.argv[3]) if len(sys.argv) > 3 else 45
import os
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'boot_capture.log')

s = None
t0 = time.time()
while time.time() - t0 < WAIT_S:
    try:
        s = serial.Serial(PORT, 1000000, timeout=0.2)
        break
    except Exception:
        time.sleep(0.4)
if not s:
    print('NO PORT')
    sys.exit(2)
print('opened', PORT)
buf = b''
t0 = time.time()
while time.time() - t0 < CAP_S:
    try:
        d = s.read(16384)
    except Exception as e:
        print('read err', e)
        break
    if d:
        buf += d
s.close()
open(OUT, 'wb').write(buf)
txt = buf.decode('utf-8', 'replace')
lines = [l for l in txt.splitlines() if 'battery main' not in l and 'ch[7]' not in l]
print('captured', len(buf), 'bytes ->', OUT)
print('\n'.join(lines[:80]))
print('.....')
print('\n'.join(lines[-40:]))
