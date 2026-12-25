"""串口日志抓取: python serlog.py out.log 秒数 ["@秒:命令" ...]"""
import sys, time, serial

import os
PORT = os.environ.get('BC601_PORT', 'COM3')
out, secs = sys.argv[1], float(sys.argv[2])
actions = []
for a in sys.argv[3:]:
    t, cmd = a.split(':', 1)
    actions.append((float(t[1:]), cmd))
s = serial.Serial(PORT, 1000000, timeout=1)

buf = b''
t0 = time.time()
while time.time() - t0 < secs:
    buf += s.read(8192)
    for t, cmd in list(actions):
        if time.time() - t0 >= t:
            s.write((cmd + '\r\n').encode()); actions.remove((t, cmd))
open(out, 'wb').write(buf)
print('bytes', len(buf))
