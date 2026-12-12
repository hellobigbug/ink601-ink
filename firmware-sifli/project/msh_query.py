# -*- coding: utf-8 -*-
import sys, time, serial
PORT = 'COM10'
s = serial.Serial(PORT, 1000000, timeout=0.3)
s.reset_input_buffer()
time.sleep(0.3)
for cmd in ['', 'usbstat', 'list_device', 'free']:
    s.write((cmd + '\r\n').encode())
    time.sleep(0.8)
    data = b''
    t0 = time.time()
    while time.time() - t0 < 1.2:
        data += s.read(4096)
    try:
        print('>>> %s\n%s' % (cmd or '(enter)', data.decode('utf-8', 'replace')))
    except Exception:
        print(data)
s.close()
