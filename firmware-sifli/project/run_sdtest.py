# -*- coding: utf-8 -*-
"""找到 CH340 端口并运行 sdtest，打印输出"""
import serial, time, subprocess, re, sys

def find_port():
    try:
        out = subprocess.check_output(
            ['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
             r'D:\code\EPD_Reader\epdiy-epub\project\find_ch340.ps1'],
            text=True, timeout=15)
        m = re.search(r'COM\d+', out)
        if m:
            return m.group(0)
    except Exception:
        pass
    return None

port = find_port() or (sys.argv[1] if len(sys.argv) > 1 else 'COM8')
print('port', port, flush=True)
s = serial.Serial(port, 1000000, timeout=0.2)
s.reset_input_buffer(); time.sleep(0.3)
s.write(b'sdtest\r\n')
t = time.time(); d = b''
while time.time() - t < 35:
    d += s.read(4096)
    if b'sdtest: mount' in d:
        break
s.close()
for line in d.decode('utf-8', 'replace').splitlines():
    if 'voltage=' in line or 'battery main' in line:
        continue
    print(line)
