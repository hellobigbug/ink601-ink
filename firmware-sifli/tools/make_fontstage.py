# -*- coding: utf-8 -*-
"""生成字体暂存镜像 fontstage.bin：'FST1' + uint32 小端长度 + 黑体 TTF 字节。
生产时刷到 NAND fontstage 区（0x66000000），固件首次启动拷成 /assets/sans.ttf。
用法: python make_fontstage.py [输出路径]"""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
FONT = os.path.join(HERE, '..', 'font', 'SourceHanSansCN-Regular.ttf')
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, '..', '..', 'release', 'fontstage.bin')


def main():
    data = open(FONT, 'rb').read()
    if len(data) > 3 * 1024 * 1024:
        print('font too large for 4MB stage: %d' % len(data))
        return 2
    blob = b'FST1' + struct.pack('<I', len(data)) + data
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    open(OUT, 'wb').write(blob)
    print('fontstage.bin %d bytes (font %d) -> %s' % (len(blob), len(data), OUT))
    return 0


if __name__ == '__main__':
    sys.exit(main())
