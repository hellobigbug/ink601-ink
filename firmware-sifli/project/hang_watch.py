# -*- coding: utf-8 -*-
"""稳健监视：COM10 掉线自动重连，持续抓 usbstat/ps/list_mutex 到文件"""
import time, serial, traceback
PORT = 'COM10'
LOG = r'D:\code\EPD_Reader\epdiy-epub\project\hang_watch.log'
end = time.time() + 150
s = None
def openp():
    global s
    try:
        s = serial.Serial(PORT, 1000000, timeout=0.15)
        s.reset_input_buffer()
        return True
    except Exception:
        s = None
        return False
tick = 0
with open(LOG, 'w', encoding='utf-8') as f:
    f.write('watch start\n')
    while time.time() < end:
        if s is None and not openp():
            time.sleep(1); continue
        tick += 1
        cmds = ['usbstat']
        if tick % 4 == 0: cmds.append('ps')
        if tick % 8 == 0: cmds.append('list_mutex')
        for c in cmds:
            try:
                s.write((c + '\r\n').encode())
                t0 = time.time(); d = b''
                while time.time() - t0 < 0.8:
                    d += s.read(4096)
                txt = d.decode('utf-8', 'replace')
                keep = []
                for line in txt.splitlines():
                    ls = line.strip()
                    if ls.startswith('usb:') or (ls.startswith('usbd') and ('suspend' in ls or 'ready' in ls)) \
                       or ls.startswith('spi1') or ls.startswith('sd0') or ls.startswith('usbdisk') \
                       or 'msd' in ls.lower():
                        keep.append(ls)
                if keep:
                    f.write(time.strftime('%H:%M:%S ') + ' | '.join(keep) + '\n'); f.flush()
            except Exception:
                try: s.close()
                except Exception: pass
                s = None
                break
        time.sleep(0.5)
    f.write('watch done\n')
print('done', flush=True)
