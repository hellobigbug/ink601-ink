# -*- coding: utf-8 -*-
"""生成 bc601 自研固件的 ImgDownUart 烧录清单(源自 sftool_param.json)"""
B = r'D:\code\EPD_Reader\epdiy-epub\project\build_sf32-oed-epd_bc601_hcpu'
OUT = r'D:\code\EPD_Reader\epdiy-epub\project\build_sf32-oed-epd_bc601_hcpu\list_bc601_selfbuild.txt'
# 顺序: ftab先(分区表), 再 bootloader, 再 main, 再 fs_root
# 地址取自 sftool_param.json
files = [
    (B + r'\ftab.bin',                        0x62000000),
    (B + r'\bootloader\output\bootloader.bin', 0x62080000),
    (B + r'\output\main.bin',                  0x620A0000),
    (B + r'\fs_root.bin',                      0x62AA0000),
]
lines = ['[FILEINFO]']
for i,(f,a) in enumerate(files):
    lines.append('FILE%d=%s' % (i,f))
    lines.append('ADDR%d=0x%08X' % (i,a))
lines.append('NUM=%d' % len(files))
lines.append('')
lines.append('[UART_PRESET]')
lines.append('RAM_PATCH=D:\\code\\刷机工具及固件\\工具\\sifi_download\\file\\ram_patch_52X_NAND.bin')
lines.append('SIG_PUB=D:\\code\\刷机工具及固件\\工具\\sifi_download\\file\\sig_pub.der')
txt = '\r\n'.join(lines) + '\r\n'
open(OUT,'wb').write(txt.encode('gbk'))
print('清单:', OUT)
print(txt)
import os
for f,a in files:
    print('  %s  %d bytes  %s' % (hex(a), os.path.getsize(f), 'OK' if os.path.exists(f) else 'MISSING'))