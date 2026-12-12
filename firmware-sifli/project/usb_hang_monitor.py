# -*- coding: utf-8 -*-
import serial, time, sys
s = serial.Serial('COM10', 1000000, timeout=0.2)
s.reset_input_buffer()
end = time.time() + 75
n = 0
print('monitor start', flush=True)
while time.time() < end:
    n += 1
    cmds = ['usbstat'] if (n % 1 == 0) else []
    if n % 5 == 0:
        cmds.append('ps')
    if n % 10 == 0:
        cmds.append('list_device')
    out = ''
    for c in cmds:
        s.write((c + '\r\n').encode())
        t0 = time.time(); d = b''
        while time.time() - t0 < 0.9:
            d += s.read(4096)
        txt = d.decode('utf-8', 'replace')
        for line in txt.splitlines():
            ls = line.strip()
            if ls.startswith('usb:') or ('usbd' in ls and 'suspend' in ls) or ('usbd' in ls and 'ready' in ls) or ls.startswith('sd0') or ls.startswith('usbdisk'):
                out += ls + '\n'
    if out:
        print(time.strftime('%H:%M:%S'), '\n' + out, flush=True)
    time.sleep(0.6)
s.close()
print('monitor done', flush=True)
