# -*- coding: utf-8 -*-
"""只更新主固件：拆分 output/main.bin -> 4 段，逐段烧录，最后写 ftab+bootloader 并重启。
用法: python flash_main.py [COM口]   每段都检查 FINAL_PASS，任何一段失败立即停止。"""
import os, subprocess, sys, time

B = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'build_sf32-oed-epd_bc601_hcpu')
TOOL = r'D:\code\刷机工具及固件\工具\sifi_download'
PORT = sys.argv[1] if len(sys.argv) > 1 else 'COM10'
PART = 0x180000


def flash(list_name, postact, log_name):
    lst = os.path.join(B, list_name)
    log = os.path.join(os.path.dirname(B), log_name)
    if os.path.exists(log):
        os.remove(log)
    subprocess.run([os.path.join(TOOL, 'ImgDownUart.exe'), '--func', '0', '--port', PORT,
                    '--baund', '1000000', '--loadram', '1', '--postact', str(postact),
                    '--device', 'SF32LB52X_NAND', '--file', lst, '--verify', '--log', log],
                   cwd=TOOL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    data = open(log, 'rb').read().decode('gbk', 'replace') if os.path.exists(log) else ''
    ok = 'FINAL_PASS' in data
    print('%s: %s' % (list_name, 'FINAL_PASS' if ok else 'FAILED'))
    return ok


def main():
    data = open(os.path.join(B, 'output', 'main.bin'), 'rb').read()
    if len(data) > 4 * PART:
        print('main.bin too large: %d' % len(data))
        return 2
    for i in range(4):
        open(os.path.join(B, 'main_part%d.bin' % i), 'wb').write(data[i * PART:(i + 1) * PART])
    print('main.bin %d bytes -> 4 parts' % len(data))
    for i in range(4):
        if not flash('list_part%d.txt' % i, 0, 'flash_p%d.log' % i):
            return 1
        time.sleep(1)
    if not flash('list_ftabbt.txt', 1, 'flash_ft.log'):
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
