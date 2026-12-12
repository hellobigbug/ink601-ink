# -*- coding: utf-8 -*-
"""只更新 main 的烧录清单：ftab + bootloader + main，不含 fs_root（保留用户数据）"""
import os
B = r'D:\code\EPD_Reader\epdiy-epub\project\build_sf32-oed-epd_bc601_hcpu'
OUT = os.path.join(B, 'list_bc601_mainonly.txt')
files = [
    (B + r'\ftab.bin',                         0x62000000),
    (B + r'\bootloader\output\bootloader.bin', 0x62080000),
    (B + r'\output\main.bin',                  0x620A0000),
]
lines = ['[FILEINFO]']
for i, (f, a) in enumerate(files):
    lines.append('FILE%d=%s' % (i, f))
    lines.append('ADDR%d=0x%08X' % (i, a))
lines.append('NUM=%d' % len(files))
lines.append('')
lines.append('[UART_PRESET]')
lines.append('RAM_PATCH=D:\\code\\刷机工具及固件\\工具\\sifi_download\\file\\ram_patch_52X_NAND.bin')
lines.append('SIG_PUB=D:\\code\\刷机工具及固件\\工具\\sifi_download\\file\\sig_pub.der')
open(OUT, 'wb').write(('\r\n'.join(lines) + '\r\n').encode('gbk'))
print('清单:', OUT)
for f, a in files:
    print('  %s  %d bytes  %s' % (hex(a), os.path.getsize(f) if os.path.exists(f) else -1,
                                  'OK' if os.path.exists(f) else 'MISSING'))
