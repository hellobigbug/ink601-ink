# -*- coding: utf-8 -*-
import serial, time, subprocess, re
out = subprocess.check_output(['powershell','-NoProfile','-ExecutionPolicy','Bypass','-File',
      r'D:\code\EPD_Reader\epdiy-epub\project\find_ch340.ps1'], text=True, timeout=15)
m = re.search(r'COM\d+', out); port = m.group(0) if m else 'COM8'
print('port', port, flush=True)
s = serial.Serial(port, 1000000, timeout=0.2)
s.reset_input_buffer()
# capture boot logs right after reset
t = time.time(); boot = b''
while time.time() - t < 6:
    boot += s.read(4096)
print('==== BOOT ====', flush=True)
for line in boot.decode('utf-8', 'replace').splitlines():
    if any(k in line for k in ['MSD', 'sd0', 'SPI', 'dbg', 'tf]', 'mount', 'CMD', 'card']):
        print(line)
s.write(b'sdtest\r\n')
t = time.time(); d = b''
while time.time() - t < 75:
    d += s.read(4096)
    if b'sdtest: mount' in d:
        break
print('==== SDTEST ====', flush=True)
for line in d.decode('utf-8', 'replace').splitlines():
    if 'voltage=' in line or 'battery main' in line:
        continue
    print(line)
s.close()
