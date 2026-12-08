#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""ota_pack.py —— 打 INK601 的 INKP 升级包（ADR-15）

为什么需要它
------------
升级包是「包头 + 清单 + 分区块」三层结构，清单里还有一层 CRC、每个块头又有一层
CRC，最后整包再套一个签名。手写脚本拼错一个偏移，设备上表现是「升级卡在 90%」，
现场很难定位。把它做成一个带自检的工具，把固件 ink_ota_parse / ink_ota_verify
的每条约束都在打包时先跑一遍。

INKP 布局（与 include/ink601/svc/ink_svc_ota.h 逐字段对应，小端）：

    0   4   magic = 'I','N','K','P'
    4   2   format_version = 1
    6   2   part_count
    8   4   security_counter    防回滚，必须严格大于设备当前值
    12  4   manifest_len        = part_count × 28
    16  4   manifest_crc32      覆盖清单区
    20  4   total_len           整包长度
    24  64  signature           ECDSA-P256 r||s，覆盖 pkg[0..23] + 清单区
    88  ..  清单：part_count × 28 B
            u32 part_id | u32 addr | u32 raw_len | u32 comp_len |
            u32 crc_raw | u32 block_count | u16 flags | u16 reserved
    ..  分区块：block_count × (16 B 头 + comp_len 数据)
            u32 magic 'INKB' | u32 comp_len | u32 raw_len | u32 crc_comp

硬约束（P3）：清单里出现 user / nvm / reserved → 整包作废。本工具直接拒绝，
不做「跳过它继续」——那等于给攻击者一个清空用户书籍的开关。

压缩：固件解压走 EZIP 硬件 deflate（基址 0x50006000），编码器是厂商私有实现，
离线环境拿不到，所以本工具**只产出未压缩块**（flags 不带 INK_OTA_FLAG_COMPRESSED）。
固件未压缩路径要求 comp_len == raw_len，主机 HAL 的 ezip_inflate 也是恒等拷贝，
所以未压缩包在主机单测与真机上都能跑通。压缩包请用厂商工具打。

CRC 用固件同一套参数：MSB-first，多项式 0x04C11DB7，初值 0xFFFFFFFF，
**不做**终值取反 —— 注意这与 zlib / binascii.crc32 不同。

签名：固件先对「pkg[0..23] + 清单区」做 SHA-256，再验 ECDSA-P256 签名。
本工具有三种签名模式：
  --host-stub        sig[0..31] = sha256(msg)。对应主机 HAL 的签名桩，
                     只用于让主机单测走通「签名正确」分支，**不能上真机**。
  --signing-key PEM  调 openssl 做真 ECDSA-P256，DER 签名转成裸 r||s。
  --unsigned         签名全 0。真机会被 ink_ota_verify 拒绝（公钥未烧录或验签失败）。

用法
----
    python tools/ota_pack.py pack --out fw.inkp --counter 7 \
        --part app_a=build/app.bin --part sysres_a=build/sysres.bin
    python tools/ota_pack.py pack ... --signing-key keys/ota.pem --pubkey-out pub.bin
    python tools/ota_pack.py pack ... --host-stub
    python tools/ota_pack.py dump fw.inkp
    python tools/ota_pack.py verify fw.inkp
"""

import argparse
import hashlib
import os
import struct
import subprocess
import sys
import tempfile

MAGIC = 0x504B4E49  # 'INKP' 小端
BLOCK_MAGIC = 0x424B4E49  # 'INKB' 小端
FMT_VERSION = 1
HEADER_BYTES = 88
PART_ENTRY_BYTES = 28
BLOCK_HEADER_BYTES = 16
SIG_BYTES = 64
PUBKEY_BYTES = 64
MAX_PARTS = 8
BLOCK_BYTES = 0x10000  # 单块解压后上限，固件 apply_part 按这个尺寸开缓冲

FLAG_COMPRESSED = 1 << 0
FLAG_SIGNED = 1 << 1

# 分区表：id → (name, addr, size, ota_writable)。必须与
# include/ink601/linker/ink_partitions.h 及 svc_ota.c 的 g_ink_part_table 一致。
PART_TABLE = {
    1: ("ftable", 0x62000000, 0x00004000, True),
    2: ("ftable_b", 0x62020000, 0x00020000, True),
    3: ("bootloader", 0x62060000, 0x00010000, True),
    4: ("sys", 0x62080000, 0x00080000, True),
    5: ("app_a", 0x62100000, 0x00600000, True),
    6: ("app_b", 0x62700000, 0x00600000, True),
    7: ("sysres_a", 0x62D00000, 0x00C00000, True),
    8: ("sysres_b", 0x63900000, 0x00C00000, True),
    9: ("user", 0x64500000, 0x04000000, False),
    10: ("nvm", 0x68500000, 0x00200000, False),
    11: ("reserved", 0x68700000, 0x01900000, False),
}
PART_BY_NAME = {info[0]: pid for pid, info in PART_TABLE.items()}

HEADER_FMT = "<IHHIIII"  # magic, fmt, part_count, counter, mlen, mcrc, total
PART_FMT = "<IIIIIIHH"  # id, addr, raw_len, comp_len, crc_raw, blk_cnt, flags, rsv
BLOCK_FMT = "<IIII"  # magic, comp_len, raw_len, crc_comp


class OtaError(Exception):
    """与固件错误码对应的打包期错误。"""


def crc32_ink(data, crc=0xFFFFFFFF):
    """固件同款 CRC-32（MSB-first / 0x04C11DB7 / 初值 0xFFFFFFFF / 不取反）。

    逐位实现而不是查表：打包只跑一次，可读性比速度重要；查表 256 项放在这里
    反而掩盖了「和 zlib 不一样」这个最容易踩的坑。
    """
    for byte in data:
        crc ^= byte << 24
        for _ in range(8):
            if crc & 0x80000000:
                crc = ((crc << 1) ^ 0x04C11DB7) & 0xFFFFFFFF
            else:
                crc = (crc << 1) & 0xFFFFFFFF
    return crc


def resolve_part(name):
    pid = PART_BY_NAME.get(name)
    if pid is None:
        raise OtaError("未知分区 %r，可选：%s" % (name, ", ".join(sorted(PART_BY_NAME))))
    return pid


def build_part(pid, image):
    """把一个分区镜像切成块，返回 (清单条目, 块字节)。"""
    pname, paddr, psize, writable = PART_TABLE[pid]
    if not writable:
        # P3：user / nvm / reserved 永不进升级包。固件 ink_ota_parse 会整包拒绝，
        # 这里提前失败比让设备在升级中途拒绝要好。
        raise OtaError("DENIED: 分区 %s 不允许进升级包（P3 策略）" % pname)
    if not image:
        raise OtaError("分区 %s 的镜像为空" % pname)
    if len(image) > psize:
        raise OtaError("RANGE: 分区 %s 镜像 %d B 超过分区容量 %d B"
                       % (pname, len(image), psize))

    blocks = bytearray()
    block_count = 0
    crc_raw = 0xFFFFFFFF
    for off in range(0, len(image), BLOCK_BYTES):
        chunk = image[off:off + BLOCK_BYTES]
        # 未压缩路径：固件要求 comp_len == raw_len，crc_comp 就是数据本身的 CRC。
        blocks += struct.pack(BLOCK_FMT, BLOCK_MAGIC, len(chunk), len(chunk),
                              crc32_ink(chunk))
        blocks += chunk
        crc_raw = crc32_ink(chunk, crc_raw)
        block_count += 1

    entry = struct.pack(PART_FMT, pid, paddr, len(image), len(blocks),
                        crc_raw, block_count, FLAG_SIGNED, 0)
    return entry, bytes(blocks)


def der_to_raw_sig(der):
    """openssl 输出的 DER ECDSA 签名 → 裸 r||s（各 32 B，大端，高位补 0）。

    DER 形如 SEQUENCE { INTEGER r, INTEGER s }，INTEGER 带符号且会去掉前导零，
    所以必须重新左填充到 32 B —— 少了这一步，r 或 s 短于 32 B 时签名会被固件
    读成错位的 64 B，验签失败且原因难查。
    """
    if len(der) < 8 or der[0] != 0x30:
        raise OtaError("签名不是 DER SEQUENCE")
    seq_len = der[1]
    body = der[2:2 + seq_len]
    if len(body) != seq_len:
        raise OtaError("DER 长度字段与实际不符")
    out = b""
    pos = 0
    for label in ("r", "s"):
        if body[pos] != 0x02:
            raise OtaError("DER 里第 %d 个元素不是 INTEGER（%s）" % (pos, label))
        n = body[pos + 1]
        val = body[pos + 2:pos + 2 + n]
        if len(val) != n:
            raise OtaError("DER INTEGER %s 长度字段与实际不符" % label)
        if len(val) > 32:
            # 只有 r/s 前导 0x00（为保持正号）时才会超过 32 B。
            val = val.lstrip(b"\x00")
        if len(val) > 32:
            raise OtaError("签名分量 %s 超过 32 B，不是 P-256" % label)
        out += val.rjust(32, b"\x00")
        pos += 2 + n
    if pos != len(body):
        raise OtaError("DER 尾部有多余字节")
    return out


def extract_pubkey(der_spki):
    """从 openssl 输出的 DER SPKI 里取未压缩点 X||Y（64 B）。

    P-256 的 SPKI 长度固定，末 65 字节就是 0x04 || X || Y，直接取尾部最稳，
    不用写一整套 ASN.1 解析器。
    """
    if len(der_spki) < 65 or der_spki[-65] != 0x04:
        raise OtaError("SPKI 末尾不是未压缩点（不是 P-256 公钥？）")
    return der_spki[-64:]


def sign_with_openssl(msg, key_path, openssl):
    with tempfile.TemporaryDirectory() as td:
        msg_path = os.path.join(td, "msg.bin")
        sig_path = os.path.join(td, "sig.der")
        with open(msg_path, "wb") as fh:
            fh.write(msg)
        cmd = [openssl, "dgst", "-sha256", "-sign", key_path, "-out", sig_path, msg_path]
        res = subprocess.run(cmd, capture_output=True, text=True)
        if res.returncode != 0:
            raise OtaError("openssl 签名失败: %s" % (res.stderr.strip() or res.returncode))
        with open(sig_path, "rb") as fh:
            sig = der_to_raw_sig(fh.read())
    return sig


def pubkey_from_openssl(key_path, openssl):
    cmd = [openssl, "ec", "-in", key_path, "-pubout", "-outform", "DER"]
    res = subprocess.run(cmd, capture_output=True)
    if res.returncode != 0:
        raise OtaError("openssl 导公钥失败: %s" % (res.stderr.decode(errors="replace").strip()))
    return extract_pubkey(res.stdout)


def cmd_pack(args):
    if args.counter < 0:
        raise OtaError("security_counter 不能为负")
    if not args.part:
        raise OtaError("至少要有一个 --part")
    if len(args.part) > MAX_PARTS:
        raise OtaError("RANGE: %d 个分区超过 INK_OTA_MAX_PARTS=%d" % (len(args.part), MAX_PARTS))

    modes = [bool(args.signing_key), bool(args.host_stub), bool(args.unsigned)]
    if sum(modes) != 1:
        raise OtaError("签名模式必须且只能选一个：--signing-key / --host-stub / --unsigned")

    manifest = bytearray()
    blocks = bytearray()
    seen = set()
    for spec in args.part:
        if "=" not in spec:
            raise OtaError("--part 格式应为 分区名=镜像路径，收到 %r" % spec)
        name, path = spec.split("=", 1)
        pid = resolve_part(name)
        if pid in seen:
            raise OtaError("分区 %s 重复出现" % name)
        seen.add(pid)
        with open(path, "rb") as fh:
            image = fh.read()
        entry, blk = build_part(pid, image)
        manifest += entry
        blocks += blk

    part_count = len(args.part)
    manifest_len = len(manifest)
    manifest_crc = crc32_ink(bytes(manifest))
    total_len = HEADER_BYTES + manifest_len + len(blocks)

    header = struct.pack(HEADER_FMT, MAGIC, FMT_VERSION, part_count, args.counter,
                         manifest_len, manifest_crc, total_len)

    # 签名覆盖「包头前 24 字节 + 清单区」，与固件 ink_ota_verify 完全一致。
    # 注意是 24 而不是 88：signature 字段本身在 24..87，必须被排除。
    msg = header[:24] + bytes(manifest)
    if args.host_stub:
        sig = hashlib.sha256(msg).digest() + bytes(32)
        sys.stderr.write("WARN: --host-stub 签名只对主机 HAL 的签名桩有效，"
                         "上真机会被 ink_ota_verify 拒绝\n")
    elif args.signing_key:
        sig = sign_with_openssl(msg, args.signing_key, args.openssl)
        if args.pubkey_out:
            pub = pubkey_from_openssl(args.signing_key, args.openssl)
            with open(args.pubkey_out, "wb") as fh:
                fh.write(pub)
            sys.stderr.write("公钥 X||Y (%d B) → %s\n" % (len(pub), args.pubkey_out))
    else:
        sig = bytes(SIG_BYTES)
        sys.stderr.write("WARN: --unsigned 签名全 0，真机必然验签失败；"
                         "仅用于本地结构校验\n")

    blob = header + sig + bytes(manifest) + bytes(blocks)
    if len(blob) != total_len:
        raise OtaError("内部错误：total_len=%d 实际 %d" % (total_len, len(blob)))

    # 自检：打出来的包必须能过自己的解析器 + 清单 CRC，否则等于交付一个
    # 固件一上来就 INK_ERR_FORMAT 的包。
    hdr, parts, blk_off = parse_pkg(blob)
    if hdr["manifest_crc32"] != manifest_crc:
        raise OtaError("内部错误：清单 CRC 自检失败")

    if args.dump_signing_message:
        with open(args.dump_signing_message, "wb") as fh:
            fh.write(msg)
        sys.stderr.write("待签名字节（%d B）→ %s\n" % (len(msg), args.dump_signing_message))

    with open(args.out, "wb") as fh:
        fh.write(blob)
    sys.stderr.write("pack: %d 分区 / %d B → %s\n" % (part_count, len(blob), args.out))
    return 0


def parse_pkg(blob):
    """与固件 ink_ota_parse 同规则的解析，返回 (header, parts, blocks_off)。"""
    if len(blob) < HEADER_BYTES:
        raise OtaError("FORMAT: 包短于 %d B 包头" % HEADER_BYTES)
    (magic, fmt, part_count, counter,
     mlen, mcrc, total) = struct.unpack_from(HEADER_FMT, blob, 0)
    if magic != MAGIC:
        raise OtaError("FORMAT: magic=0x%08X，期望 0x%08X" % (magic, MAGIC))
    if fmt != FMT_VERSION:
        raise OtaError("VERSION: format_version=%d，期望 %d" % (fmt, FMT_VERSION))
    if part_count == 0 or part_count > MAX_PARTS:
        raise OtaError("RANGE: part_count=%d 越界" % part_count)
    if mlen != part_count * PART_ENTRY_BYTES:
        raise OtaError("RANGE: manifest_len=%d，期望 %d" % (mlen, part_count * PART_ENTRY_BYTES))
    if total > len(blob):
        raise OtaError("RANGE: total_len=%d 超出实际长度 %d" % (total, len(blob)))
    if HEADER_BYTES + mlen > len(blob):
        raise OtaError("RANGE: 清单区越界")
    if crc32_ink(blob[HEADER_BYTES:HEADER_BYTES + mlen]) != mcrc:
        raise OtaError("CRC: 清单 CRC 不匹配")

    parts = []
    for i in range(part_count):
        off = HEADER_BYTES + i * PART_ENTRY_BYTES
        (pid, addr, raw_len, comp_len, crc_raw,
         blk_cnt, flags, _rsv) = struct.unpack_from(PART_FMT, blob, off)
        if pid not in PART_TABLE:
            raise OtaError("DENIED: 清单里出现未知分区 id=%d" % pid)
        if not PART_TABLE[pid][3]:
            raise OtaError("DENIED: 清单里出现禁止升级的分区 %s" % PART_TABLE[pid][0])
        parts.append({"id": pid, "addr": addr, "raw_len": raw_len,
                      "comp_len": comp_len, "crc_raw": crc_raw,
                      "block_count": blk_cnt, "flags": flags})

    header = {"magic": magic, "format_version": fmt, "part_count": part_count,
              "security_counter": counter, "manifest_len": mlen,
              "manifest_crc32": mcrc, "total_len": total,
              "signature": blob[24:24 + SIG_BYTES]}
    return header, parts, HEADER_BYTES + mlen


def cmd_dump(args):
    with open(args.src, "rb") as fh:
        blob = fh.read()
    header, parts, blocks_off = parse_pkg(blob)
    print("magic=0x%08X fmt=%d counter=%d total=%d B (实际 %d B)"
          % (header["magic"], header["format_version"], header["security_counter"],
             header["total_len"], len(blob)))
    print("manifest_len=%d manifest_crc32=0x%08X signature=%s"
          % (header["manifest_len"], header["manifest_crc32"],
             "全 0" if header["signature"] == bytes(SIG_BYTES) else "已填"))
    for i, p in enumerate(parts):
        pname = PART_TABLE[p["id"]][0]
        print("  part %d  %-10s id=%-2d addr=0x%08X raw=%-8d comp=%-8d "
              "blk=%-3d crc_raw=0x%08X flags=0x%04X%s"
              % (i, pname, p["id"], p["addr"], p["raw_len"], p["comp_len"],
                 p["block_count"], p["crc_raw"], p["flags"],
                 " COMPRESSED" if p["flags"] & FLAG_COMPRESSED else ""))
    print("blocks_off=%d" % blocks_off)
    return 0


def cmd_verify(args):
    with open(args.src, "rb") as fh:
        blob = fh.read()
    header, parts, blocks_off = parse_pkg(blob)

    # 逐块重算 CRC：固件 ink_ota_block_get 只在校验失败时报 INK_ERR_CRC，
    # 打包期先把这一层跑掉。
    pos = blocks_off
    total_raw = 0
    for p in parts:
        crc_raw = 0xFFFFFFFF
        raw_sum = 0
        for _ in range(p["block_count"]):
            if pos + BLOCK_HEADER_BYTES > len(blob):
                raise OtaError("RANGE: 块头越界")
            magic, comp, raw, crc = struct.unpack_from(BLOCK_FMT, blob, pos)
            if magic != BLOCK_MAGIC:
                raise OtaError("FORMAT: 块 magic=0x%08X，期望 0x%08X" % (magic, BLOCK_MAGIC))
            data_off = pos + BLOCK_HEADER_BYTES
            if data_off + comp > len(blob):
                raise OtaError("RANGE: 块数据越界")
            data = blob[data_off:data_off + comp]
            if crc32_ink(data) != crc:
                raise OtaError("CRC: 块 CRC 不匹配（part id=%d）" % p["id"])
            if (p["flags"] & FLAG_COMPRESSED) == 0 and comp != raw:
                raise OtaError("FORMAT: 未压缩块 comp_len=%d != raw_len=%d" % (comp, raw))
            if raw > BLOCK_BYTES:
                raise OtaError("RANGE: 块 raw_len=%d 超过 INK_OTA_BLOCK_BYTES" % raw)
            crc_raw = crc32_ink(data, crc_raw)
            raw_sum += raw
            pos = data_off + comp
        if raw_sum != p["raw_len"]:
            raise OtaError("FORMAT: part id=%d 块合计 %d B != raw_len %d B"
                           % (p["id"], raw_sum, p["raw_len"]))
        if crc_raw != p["crc_raw"]:
            raise OtaError("CRC: part id=%d crc_raw 不匹配" % p["id"])
        total_raw += raw_sum

    print("结构 OK：%d 分区 / %d 块 / %d B 原始数据" % (len(parts), sum(p["block_count"] for p in parts), total_raw))
    print("注意：本命令只校验结构与 CRC，不验签。签名需真机公钥 + "
          "ink_ota_verify 才能确认。")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description="INK601 INKP 升级包打包 / 校验")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("pack", help="打升级包")
    p.add_argument("--out", required=True)
    p.add_argument("--counter", type=int, required=True, help="防回滚计数，必须严格大于设备当前值")
    p.add_argument("--part", action="append", default=[], metavar="NAME=FILE",
                   help="可重复；user / nvm / reserved 会被拒绝")
    p.add_argument("--signing-key", help="ECDSA-P256 私钥 PEM")
    p.add_argument("--openssl", default="openssl", help="openssl 可执行文件路径")
    p.add_argument("--pubkey-out", help="同时导出裸公钥 X||Y（64 B），烧录用")
    p.add_argument("--host-stub", action="store_true", help="主机签名桩，不可上真机")
    p.add_argument("--unsigned", action="store_true", help="签名全 0，仅本地结构校验")
    p.add_argument("--dump-signing-message", help="把待签名字节另存一份，供离线 HSM 签名")
    p.set_defaults(fn=cmd_pack)

    p = sub.add_parser("dump", help="打印包结构")
    p.add_argument("src")
    p.set_defaults(fn=cmd_dump)

    p = sub.add_parser("verify", help="校验结构与全部 CRC（不验签）")
    p.add_argument("src")
    p.set_defaults(fn=cmd_verify)

    args = ap.parse_args(argv)
    try:
        return args.fn(args)
    except OtaError as exc:
        sys.stderr.write("ERROR %s\n" % exc)
        return 2
    except OSError as exc:
        sys.stderr.write("ERROR %s\n" % exc)
        return 3


if __name__ == "__main__":
    sys.exit(main())
