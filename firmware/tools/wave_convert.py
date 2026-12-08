#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""wave_convert.py —— INK601 波形 bin ⇄ CSV 双向转换 / 校验

为什么需要它
------------
波形 bin 是原厂给的黑盒格式，量产后要改一条 LUT（灰度转移表）必须重新生成整个
bin。直接手改二进制几乎不可能review，CSV 一行一帧、256 个 2bit 码，肉眼可比对、
可进 git diff。所以把 bin 解成 CSV 改完再打回去，是唯一可维护的路径。

bin 布局（与 include/ink601/svc/ink_svc_waveform.h 逐字段对应，小端）：

    偏移  长度  字段
    0     4     magic = 0xE9D7AB1E
    4     1     version = 0x11
    5     1     zone_count = 14
    6     1     drv_full    = 2   (tableA，全刷)
    7     1     drv_partial = 3   (tableB，局刷)
    8     4     frame_bytes = 64
    12    4     frames_full      (tableA 每温区帧数上限)
    16    4     frames_partial   (tableB 每温区帧数上限)
    20    4     frame_data_off   (帧数据区相对文件头的偏移)
    --- 之后 14 条温区记录，每条 16 B ---
    0     2     temp_min_c   (i16)
    2     2     temp_max_c   (i16)   半开区间 [min, max)
    4     2     off_full     (以帧为单位，相对帧数据区)
    6     2     off_partial
    8     1     cnt_full
    9     1     cnt_partial
    10    1     drv_full
    11    1     drv_partial
    12    4     crc32        (覆盖该温区 off_full 起 cnt_full 帧)
    --- 帧数据区 ---
    每帧 64 B = 256 项 × 2 bit = 16(旧灰) × 16(新灰) 转移表，
    第 i 项取 (frame[i/4] >> (6 - 2*(i%4))) & 3，展开值 = 码 × 8。

CRC 用固件同一套参数：MSB-first，多项式 0x04C11DB7，初值 0xFFFFFFFF，
**不做**终值取反 —— 注意这与 zlib / binascii.crc32 不同，直接套 zlib 会全错。

用法
----
    python tools/wave_convert.py pack     demo.bin
    python tools/wave_convert.py verify   demo.bin
    python tools/wave_convert.py bin2csv  demo.bin  demo.csv
    python tools/wave_convert.py csv2bin  demo.csv  out.bin --template demo.bin

CSV 格式与固件 ink_wave_bin_to_csv 完全一致：每帧一行，256 个 0..3 的码，
逗号分隔，结尾换行。csv2bin 同时接受空格 / 制表符 / CRLF 分隔。

注意 CSV 是「一串连续帧」，表达不了 full/partial 两张表各自的偏移，所以
csv2bin 必须带 --template：只替换帧数据、沿用原包头与温区表，并重算各温区 CRC。
自己猜偏移会把 partial 表错指到 full 表的帧上 —— 那种 bin 固件能解析、CRC 也自洽，
但刷出来的波形是错的，比直接报错更难查。
"""

import argparse
import struct
import sys

MAGIC = 0xE9D7AB1E
VERSION = 0x11
ZONE_COUNT = 14
HEADER_BYTES = 24
ZONE_ENTRY_BYTES = 16
FRAME_BYTES = 64
LUT_ENTRIES = 256
DRV_FULL = 2
DRV_PARTIAL = 3
MAX_FILE_BYTES = 128 * 1024

# 14 温区边界（半开区间）。必须与 svc_waveform.c 的 g_ink_wave_zone_min/max 一致，
# 固件解析时会逐条比对，不一致直接 INK_ERR_RANGE —— 改这里等于改固件。
ZONE_MIN = [0, 3, 6, 9, 12, 15, 18, 21, 24, 27, 30, 33, 38, 43]
ZONE_MAX = [3, 6, 9, 12, 15, 18, 21, 24, 27, 30, 33, 38, 43, 60]

ZONE_FMT = "<hhHHBBBB"  # temp_min, temp_max, off_full, off_partial,
#                          cnt_full, cnt_partial, drv_full, drv_partial
ZONE_CRC_FMT = "<I"
HEADER_FMT = "<IBBBBIIII"


class WaveError(Exception):
    """与固件错误码对应的转换期错误。"""


def crc32_ink(data):
    """固件同款 CRC-32（MSB-first / 0x04C11DB7 / 初值 0xFFFFFFFF / 不取反）。

    逐位实现而不是查表：转换工具只跑一次，可读性比速度重要；查表 256 项放在
    这里反而掩盖了「和 zlib 不一样」这个最容易踩的坑。
    """
    crc = 0xFFFFFFFF
    for byte in data:
        crc ^= byte << 24
        for _ in range(8):
            if crc & 0x80000000:
                crc = ((crc << 1) ^ 0x04C11DB7) & 0xFFFFFFFF
            else:
                crc = (crc << 1) & 0xFFFFFFFF
    return crc


def frame_unpack(frame):
    """64 B 帧 → 256 个 2bit 码（0..3）。"""
    if len(frame) != FRAME_BYTES:
        raise WaveError("frame must be %d bytes, got %d" % (FRAME_BYTES, len(frame)))
    out = []
    for byte in frame:
        out.append((byte >> 6) & 3)
        out.append((byte >> 4) & 3)
        out.append((byte >> 2) & 3)
        out.append(byte & 3)
    return out


def frame_pack(codes):
    """256 个 2bit 码 → 64 B 帧。"""
    if len(codes) != LUT_ENTRIES:
        raise WaveError("frame needs %d codes, got %d" % (LUT_ENTRIES, len(codes)))
    out = bytearray(FRAME_BYTES)
    for i, code in enumerate(codes):
        if not 0 <= code <= 3:
            raise WaveError("code #%d = %r out of range 0..3" % (i, code))
        out[i // 4] |= code << (6 - 2 * (i % 4))
    return bytes(out)


def parse(blob):
    """解析 bin，返回 (header_dict, zones_list, frames_bytes)。"""
    if len(blob) < HEADER_BYTES:
        raise WaveError("FORMAT: 文件短于 %d B 包头" % HEADER_BYTES)
    if len(blob) > MAX_FILE_BYTES:
        raise WaveError("RANGE: 文件超过 %d B 上限" % MAX_FILE_BYTES)

    (magic, version, zone_count, drv_full, drv_partial,
     frame_bytes, frames_full, frames_partial, frame_data_off) = struct.unpack_from(HEADER_FMT, blob, 0)

    if magic != MAGIC:
        raise WaveError("FORMAT: magic=0x%08X，期望 0x%08X" % (magic, MAGIC))
    if version != VERSION:
        raise WaveError("VERSION: version=0x%02X，期望 0x%02X" % (version, VERSION))
    if zone_count != ZONE_COUNT:
        raise WaveError("RANGE: zone_count=%d，期望 %d" % (zone_count, ZONE_COUNT))
    if frame_bytes != FRAME_BYTES:
        raise WaveError("RANGE: frame_bytes=%d，期望 %d" % (frame_bytes, FRAME_BYTES))
    if drv_full != DRV_FULL or drv_partial != DRV_PARTIAL:
        raise WaveError("FORMAT: drv=(%d,%d)，期望 (%d,%d)"
                        % (drv_full, drv_partial, DRV_FULL, DRV_PARTIAL))

    zone_table_end = HEADER_BYTES + ZONE_COUNT * ZONE_ENTRY_BYTES
    if len(blob) < zone_table_end:
        raise WaveError("FORMAT: 文件短于温区表")
    if frame_data_off < zone_table_end:
        raise WaveError("RANGE: frame_data_off=%d 落在温区表内" % frame_data_off)
    if frame_data_off > len(blob):
        raise WaveError("RANGE: frame_data_off=%d 超出文件长度 %d" % (frame_data_off, len(blob)))

    zones = []
    need_frames = 0
    for i in range(ZONE_COUNT):
        off = HEADER_BYTES + i * ZONE_ENTRY_BYTES
        (tmin, tmax, off_full, off_partial,
         cnt_full, cnt_partial, zdrv_full, zdrv_partial) = struct.unpack_from(ZONE_FMT, blob, off)
        (crc,) = struct.unpack_from(ZONE_CRC_FMT, blob, off + 12)

        if tmin != ZONE_MIN[i] or tmax != ZONE_MAX[i]:
            raise WaveError("RANGE: 温区 %d 边界 [%d,%d)，契约要求 [%d,%d)"
                            % (i, tmin, tmax, ZONE_MIN[i], ZONE_MAX[i]))
        if zdrv_full != DRV_FULL or zdrv_partial != DRV_PARTIAL:
            raise WaveError("FORMAT: 温区 %d drv=(%d,%d) 不符" % (i, zdrv_full, zdrv_partial))
        if cnt_full == 0 or cnt_partial == 0:
            raise WaveError("RANGE: 温区 %d 帧数为 0" % i)

        need_frames = max(need_frames, off_full + cnt_full, off_partial + cnt_partial)
        zones.append({
            "temp_min": tmin, "temp_max": tmax,
            "off_full": off_full, "off_partial": off_partial,
            "cnt_full": cnt_full, "cnt_partial": cnt_partial,
            "drv_full": zdrv_full, "drv_partial": zdrv_partial,
            "crc": crc,
        })

    frames = blob[frame_data_off:]
    if len(frames) < need_frames * FRAME_BYTES:
        raise WaveError("RANGE: 帧数据区只有 %d B，温区表要求 %d B"
                        % (len(frames), need_frames * FRAME_BYTES))

    header = {
        "magic": magic, "version": version, "zone_count": zone_count,
        "drv_full": drv_full, "drv_partial": drv_partial,
        "frame_bytes": frame_bytes, "frames_full": frames_full,
        "frames_partial": frames_partial, "frame_data_off": frame_data_off,
    }
    return header, zones, frames


def verify(header, zones, frames):
    """逐温区校验 CRC，返回 (ok_count, 错误列表)。"""
    errors = []
    ok = 0
    for i, z in enumerate(zones):
        start = z["off_full"] * FRAME_BYTES
        length = z["cnt_full"] * FRAME_BYTES
        if start + length > len(frames):
            errors.append("温区 %d: 帧区越界 (off=%d cnt=%d)" % (i, z["off_full"], z["cnt_full"]))
            continue
        got = crc32_ink(frames[start:start + length])
        if got != z["crc"]:
            errors.append("温区 %d: CRC 不符 bin=0x%08X 计算=0x%08X" % (i, z["crc"], got))
        else:
            ok += 1
    return ok, errors


def read_codes(text):
    """复用固件 ink_wave_csv_to_bin 的宽容度：数字 0..3，其余空白/逗号都是分隔符。"""
    codes = []
    for ch in text:
        if ch in "0123456789":
            if ch > "3":
                raise WaveError("RANGE: 出现 2bit 码之外的数字 %r" % ch)
            codes.append(int(ch))
        elif ch in ", \t\r\n":
            continue
        else:
            raise WaveError("FORMAT: 非法字符 %r" % ch)
    if not codes:
        raise WaveError("FORMAT: CSV 为空")
    if len(codes) % LUT_ENTRIES != 0:
        raise WaveError("FORMAT: 码数 %d 不是 %d 的整数倍（最后一帧不完整）"
                        % (len(codes), LUT_ENTRIES))
    return codes


def cmd_bin2csv(args):
    """把帧数据区按文件顺序铺平导出。

    CSV 本身是「一串连续帧」，表达不了 full/partial 两张表各自的偏移，所以帧归属
    由 --template 那一侧的温区表决定；导出时只保证帧顺序与文件一致。
    """
    with open(args.src, "rb") as fh:
        blob = fh.read()
    header, zones, frames = parse(blob)
    ok, errors = verify(header, zones, frames)
    for msg in errors:
        sys.stderr.write("WARN %s\n" % msg)

    frame_count = len(frames) // FRAME_BYTES
    lines = []
    for idx in range(frame_count):
        chunk = frames[idx * FRAME_BYTES:(idx + 1) * FRAME_BYTES]
        lines.append(",".join(str(c) for c in frame_unpack(chunk)))

    with open(args.dst, "w", encoding="ascii", newline="\n") as fh:
        fh.write("\n".join(lines))
        if lines:
            fh.write("\n")

    sys.stderr.write("bin2csv: %d 帧 → %s  (温区 CRC 通过 %d/%d)\n"
                     % (frame_count, args.dst, ok, len(zones)))
    return 0


def cmd_csv2bin(args):
    """用 template 的温区表，只替换帧数据并重算各温区 CRC。

    之所以必须给 template：flat CSV 丢掉了两张表的偏移信息，自己猜偏移会把
    partial 表错指到 full 表的帧上 —— 生成的 bin 固件能解析、CRC 也自洽，
    但刷出来的波形是错的，比直接报错更难查。
    """
    with open(args.template, "rb") as fh:
        tpl = fh.read()
    header, zones, tpl_frames = parse(tpl)

    with open(args.src, "r", encoding="ascii") as fh:
        codes = read_codes(fh.read())

    frame_count = len(codes) // LUT_ENTRIES
    frames = bytearray()
    for f in range(frame_count):
        frames += frame_pack(codes[f * LUT_ENTRIES:(f + 1) * LUT_ENTRIES])
    frames = bytes(frames)

    tpl_count = len(tpl_frames) // FRAME_BYTES
    if frame_count != tpl_count:
        raise WaveError("RANGE: CSV 有 %d 帧，template 帧区有 %d 帧，"
                        "改帧数必须同时改温区表（请改 template 后重新 bin2csv）"
                        % (frame_count, tpl_count))

    # 逐温区重算 CRC：帧数据被改过，温区表里的 CRC 必须跟着变，否则固件
    # ink_wave_verify_crc 会拒绝刷新。
    zone_table = bytearray(tpl[HEADER_BYTES:HEADER_BYTES + ZONE_COUNT * ZONE_ENTRY_BYTES])
    for i, z in enumerate(zones):
        start = z["off_full"] * FRAME_BYTES
        length = z["cnt_full"] * FRAME_BYTES
        if start + length > len(frames):
            raise WaveError("RANGE: 温区 %d 的 full 表越出新帧区" % i)
        struct.pack_into(ZONE_CRC_FMT, zone_table, i * ZONE_ENTRY_BYTES + 12,
                         crc32_ink(frames[start:start + length]))

    # 帧区是「替换」不是「追加」：包头 + 温区表 + 原有填充 + 新帧数据。
    # 填充区（frame_data_off 与温区表末尾之间的字节）必须原样保留，
    # 固件要求 frame_data_off >= 温区表末尾，原厂文件常在这里留对齐填充。
    zone_table_end = HEADER_BYTES + ZONE_COUNT * ZONE_ENTRY_BYTES
    blob = (tpl[:HEADER_BYTES] + bytes(zone_table)
            + tpl[zone_table_end:header["frame_data_off"]]
            + frames)
    if len(blob) > MAX_FILE_BYTES:
        raise WaveError("RANGE: 生成的包 %d B 超过 %d B 上限" % (len(blob), MAX_FILE_BYTES))

    # 自检：打出来的包必须能被自己的解析器吃下去并通过全部 CRC，
    # 否则等于交付一个固件拒绝的文件。
    h2, z2, f2 = parse(blob)
    ok, errors = verify(h2, z2, f2)
    if errors:
        raise WaveError("自检失败: " + "; ".join(errors))

    with open(args.dst, "wb") as fh:
        fh.write(blob)
    sys.stderr.write("csv2bin: %d 帧 → %s (%d B, 温区 CRC %d/%d)\n"
                     % (frame_count, args.dst, len(blob), ok, len(z2)))
    return 0


def cmd_verify(args):
    with open(args.src, "rb") as fh:
        blob = fh.read()
    header, zones, frames = parse(blob)
    ok, errors = verify(header, zones, frames)

    print("magic=0x%08X version=0x%02X zones=%d frame_bytes=%d"
          % (header["magic"], header["version"], header["zone_count"], header["frame_bytes"]))
    print("frames_full=%d frames_partial=%d frame_data_off=%d file=%d B"
          % (header["frames_full"], header["frames_partial"], header["frame_data_off"], len(blob)))
    for i, z in enumerate(zones):
        print("  zone %2d  [%2d,%2d)  full off=%3d cnt=%d  partial off=%3d cnt=%d  crc=0x%08X"
              % (i, z["temp_min"], z["temp_max"], z["off_full"], z["cnt_full"],
                 z["off_partial"], z["cnt_partial"], z["crc"]))
    print("CRC: %d/%d 通过" % (ok, len(zones)))
    for msg in errors:
        print("  ERR %s" % msg)
    return 0 if not errors else 1


def cmd_pack(args):
    """用合成帧造一个结构合法的包（给主机单测 / 冒烟用，不是量产波形）。"""
    frames_full = args.frames_full
    frames_partial = args.frames_partial
    frame_count = ZONE_COUNT * max(frames_full, frames_partial)
    frames = bytearray()
    for i in range(frame_count):
        frames += bytes((i * 37 + j) & 0xFF for j in range(FRAME_BYTES))

    frame_data_off = HEADER_BYTES + ZONE_COUNT * ZONE_ENTRY_BYTES
    zones_bin = bytearray()
    for i in range(ZONE_COUNT):
        off_full = i * frames_full
        start = off_full * FRAME_BYTES
        crc = crc32_ink(bytes(frames[start:start + frames_full * FRAME_BYTES]))
        zones_bin += struct.pack(ZONE_FMT, ZONE_MIN[i], ZONE_MAX[i],
                                 off_full, i * frames_partial,
                                 frames_full, frames_partial, DRV_FULL, DRV_PARTIAL)
        zones_bin += struct.pack(ZONE_CRC_FMT, crc)

    blob = (struct.pack(HEADER_FMT, MAGIC, VERSION, ZONE_COUNT, DRV_FULL, DRV_PARTIAL,
                        FRAME_BYTES, frames_full, frames_partial, frame_data_off)
            + bytes(zones_bin) + bytes(frames))
    parse(blob)
    with open(args.dst, "wb") as fh:
        fh.write(blob)
    sys.stderr.write("pack: %d 帧 → %s (%d B)\n" % (frame_count, args.dst, len(blob)))
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description="INK601 波形 bin ⇄ CSV")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("bin2csv", help="bin → CSV")
    p.add_argument("src")
    p.add_argument("dst")
    p.set_defaults(fn=cmd_bin2csv)

    p = sub.add_parser("csv2bin", help="CSV → bin（沿用 template 的温区表）")
    p.add_argument("src", help="CSV")
    p.add_argument("dst", help="输出 bin")
    p.add_argument("--template", required=True, help="原始 bin，只取它的包头与温区表")
    p.set_defaults(fn=cmd_csv2bin)

    p = sub.add_parser("verify", help="解析并逐温区校验 CRC")
    p.add_argument("src")
    p.set_defaults(fn=cmd_verify)

    p = sub.add_parser("pack", help="用合成帧造一个结构合法的包")
    p.add_argument("dst")
    p.add_argument("--frames-full", type=int, default=2)
    p.add_argument("--frames-partial", type=int, default=1)
    p.set_defaults(fn=cmd_pack)

    args = ap.parse_args(argv)
    try:
        return args.fn(args)
    except WaveError as exc:
        sys.stderr.write("ERROR %s\n" % exc)
        return 2
    except OSError as exc:
        sys.stderr.write("ERROR %s\n" % exc)
        return 3


if __name__ == "__main__":
    sys.exit(main())
