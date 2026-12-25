#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
gen_gray_cal.py — 由实测的 16 级面板亮度生成照片灰阶标定文件 gray.cal。

背景：YZC085 面板的 16 级灰阶响应不均匀（亮端挤、暗端松），直接抖动会出现
硬色带（色调分离）。设备端 graydiag 命令画出 16 个精确 nibble 色块并标 00..15，
拍照后逐级量出实际亮度（0..255），交给本脚本生成标定文件。设备端
  graycal load /gray.cal
载入后，照片抖动改在感知域里、用这 16 级实测亮度做误差反馈，把不均匀响应
补偿成柔和渐变（仿真平均偏差从约 38 降到约 1）。默认关闭、可逆。

文件格式（20 字节）：'GC16' + B[0..15]。每字节是第 k 级在设备端抖动感知域里的亮度
(0..255)：先把实测亮度归一化到 0..255，再按幂 1/0.8 换算，和 PhotoDither 里
s_gamma 的定义一致。加 --raw 可以退回“直接存实测值”的旧行为。

用法：
  python gen_gray_cal.py --meas 0,66,93,114,132,147,161,174,186,198,208,218,228,237,246,255
  python gen_gray_cal.py --meas-file meas.txt -o gray.cal --preview preview.png
  python gen_gray_cal.py --demo --preview preview.png      # 用示例曲线先看看效果
  python gen_gray_cal.py --meas-file meas.txt --scale 100  # 亮度按 0..100 百分比给出

亮度单调递增（0=黑 .. 15=白）。脚本会自动夹紧并保证单调，打印每一级间距，
并可选生成“默认抖动 / 标定后”对比预览图与量化指标。仅依赖标准库。
"""
import argparse
import math
import struct
import sys
import zlib

GAMMA = 1.0 / 0.8


def screen_gamma():
    return [min(255, int(round(255 * (v / 255.0) ** GAMMA))) for v in range(256)]


def nibble_centers(g):
    dark = [255] * 17
    for v in range(255, -1, -1):
        dark[g[v] >> 4] = v
    dark[16] = 256
    for L in range(15, 0, -1):
        if dark[L] == 255:
            dark[L] = dark[L - 1]
    return [(dark[L] + dark[L + 1]) // 2 for L in range(16)]


def normalize(meas):
    b = [max(0, min(255, int(round(x)))) for x in meas]
    for k in range(1, 16):
        if b[k] < b[k - 1]:
            b[k] = b[k - 1]
    return b


def to_dither_domain(b):
    """把面板各级亮度换算成设备端抖动所用的感知域（幂 1/0.8）。

    设备端 PhotoDither 的目标是 s_gamma[源像素] = 255*(c/255)^(1/0.8)，
    并拿 s_calB[k] 当作“第 k 级在这个域里有多亮”。所以标定文件里必须存
    换算过的值，直接存相机读数会让抖动按错误的间距选级。

    先归一化到 0..255：面板的最暗级对应源图黑、最亮级对应源图白，否则源图
    最暗的那一截会整体落到第 0 级上，暗部细节全丢。
    """
    lo, hi = b[0], b[15]
    span = hi - lo
    out = []
    for v in b:
        n = 0.0 if span <= 0 else (v - lo) * 255.0 / span
        out.append(min(255, int(round(255 * (n / 255.0) ** GAMMA))))
    for k in range(1, 16):
        if out[k] < out[k - 1]:
            out[k] = out[k - 1]
    return out


def build_cal_sel(b):
    sel = []
    for v in range(256):
        best, bd = 0, 1 << 30
        for k in range(16):
            d = abs(b[k] - v)
            if d < bd:
                bd, best = d, k
        sel.append(best)
    return sel


def fs_dither(color_row, b, g, inv, calibrated, height):
    """对一幅水平渐变做 FS 抖动，返回每列平均显示亮度。color_row 长度 W。"""
    W = len(color_row)
    sel = build_cal_sel(b) if calibrated else None
    cur = [0] * (W + 2)
    nxt = [0] * (W + 2)
    colsum = [0.0] * W
    for _ in range(height):
        for x in range(W):
            c = color_row[x]
            if calibrated:
                v = g[c] + cur[x + 1] // 16
                v = max(0, min(255, v))
                k = sel[v]
                err = v - b[k]
            else:
                v = c + cur[x + 1] // 16
                v = max(0, min(255, v))
                k = g[v] >> 4
                err = v - inv[k]
            cur[x + 2] += err * 7
            nxt[x] += err * 3
            nxt[x + 1] += err * 5
            nxt[x + 2] += err * 1
            colsum[x] += b[k]
        cur, nxt = nxt, [0] * (W + 2)
    return [s / height for s in colsum]


def metrics(disp, g, W):
    mx, tot = 0.0, 0.0
    for x in range(W):
        c = int(round(x * 255 / (W - 1)))
        d = abs(disp[x] - g[c])
        mx = max(mx, d)
        tot += d
    return tot / W, mx


def write_png_gray(path, rows):
    """rows: 列表，每行是 bytes-like 灰度像素。手写 8-bit 灰度 PNG。"""
    h = len(rows)
    w = len(rows[0])
    raw = b"".join(b"\x00" + bytes(r) for r in rows)

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)
    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr)
           + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(png)


def make_preview(path, b, g, inv):
    W, H = 758, 120
    color_row = [int(round(x * 255 / (W - 1))) for x in range(W)]
    default = fs_dither(color_row, b, g, inv, False, H)
    calib = fs_dither(color_row, b, g, inv, True, H)
    dm, dx = metrics(default, g, W)
    cm, cx = metrics(calib, g, W)
    rows = []
    rows.append([255] * W)
    for _ in range(H):
        rows.append([int(round(v)) for v in default])
    rows.append([0] * W)
    rows.append([255] * W)
    for _ in range(H):
        rows.append([int(round(v)) for v in calib])
    rows.append([255] * W)
    write_png_gray(path, rows)
    return (dm, dx), (cm, cx)


def parse_meas(args):
    if args.demo:
        return [255 * (k / 15.0) ** 0.5 for k in range(16)]
    if args.meas:
        vals = [float(x) for x in args.meas.replace(";", ",").split(",") if x.strip()]
    elif args.meas_file:
        with open(args.meas_file, "r", encoding="utf-8") as f:
            text = f.read().replace(";", ",").replace("\n", ",")
        vals = [float(x) for x in text.split(",") if x.strip()]
    else:
        raise SystemExit("need --meas / --meas-file / --demo")
    if len(vals) != 16:
        raise SystemExit("need exactly 16 brightness values, got %d" % len(vals))
    if args.scale != 255:
        vals = [v * 255.0 / args.scale for v in vals]
    return vals


def main():
    ap = argparse.ArgumentParser(description="Generate INK601 photo gray calibration (gray.cal).")
    ap.add_argument("--meas", help="16 comma-separated brightnesses (0..255 by default)")
    ap.add_argument("--meas-file", help="file with 16 brightnesses (comma/newline separated)")
    ap.add_argument("--demo", action="store_true", help="use a sample non-uniform curve")
    ap.add_argument("--scale", type=float, default=255, help="max of input brightness scale (e.g. 100)")
    ap.add_argument("--raw", action="store_true",
                    help="write measured brightness as-is (old behaviour); default normalises "
                         "0..255 and converts into the dither's perceptual domain")
    ap.add_argument("-o", "--out", default="gray.cal", help="output calibration file")
    ap.add_argument("--preview", help="also write a before/after PNG preview")
    args = ap.parse_args()

    measured = normalize(parse_meas(args))
    b = measured if args.raw else to_dither_domain(measured)
    g = screen_gamma()
    inv = nibble_centers(g)

    with open(args.out, "wb") as f:
        f.write(b"GC16" + bytes(b))

    print("wrote %s (20 bytes: 'GC16' + 16 levels)" % args.out)
    print("measured      = " + ", ".join(str(x) for x in measured))
    print("levels B[0..15] = " + ", ".join(str(x) for x in b))
    gaps = [b[k] - b[k - 1] for k in range(1, 16)]
    print("gaps          = " + ", ".join(str(x) for x in gaps))
    print("min gap=%d max gap=%d (uniform would be ~17)" % (min(gaps), max(gaps)))
    if args.preview:
        (dm, dx), (cm, cx) = make_preview(args.preview, b, g, inv)
        print("preview %s (top=default, bottom=calibrated)" % args.preview)
        print("default    meanDev=%.2f maxDev=%.1f" % (dm, dx))
        print("calibrated meanDev=%.2f maxDev=%.1f" % (cm, cx))
    print("on device: copy to /gray.cal then run  graycal load  (reset with graycal reset)")


if __name__ == "__main__":
    main()

