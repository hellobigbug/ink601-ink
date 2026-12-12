# -*- coding: utf-8 -*-
import time, serial, sys
s = serial.Serial('COM10', 1000000, timeout=0.2)
s.reset_input_buffer()
end = time.time() + int(sys.argv[1]) if len(sys.argv) > 1 else time.time() + 120
last = None
print('usb state watch start', flush=True)
while time.time() < end:
    s.write(b'usbstat\r\n')
    t0 = time.time()
    buf = b''
    while time.time() - t0 < 1.0:
        buf += s.read(4096)
    txt = buf.decode('utf-8', 'replace')
    for line in txt.splitlines():
        if 'usb:' in line:
            line = line.strip()
            print(time.strftime('%H:%M:%S'), line, flush=True)
            if line != last:
                last = line
    time.sleep(1.0)
s.close()
print('watch done', flush=True)
