# -*- coding: utf-8 -*-
"""Apply the reader custom-font patch to the clean MAIN.SO.

Patches (target MD5 2ddf1cb206d17410afb9015c6352bbe9):
  1. 0x2a162  02 20 e8 e7            -> 28 f0 79 ff   (bl reader_font_path_main)
  2. 0x52fae  48 b3                  -> 29 e0         (force default-dir branch)
  3. 0x6a511  "/external_sd/font/\0" -> "/sd0/fonts/\0" + NULs
  4. 0x6cd46  u16 20,24,36,48,60,0   -> 24,28,37,45,54,0
  5. 0x52f28  explorer select-callback tail ->
        reader_font_apply_from_setting(path)
        reader_nvm_write(1, 0)
        reader_sync_epic_letter_pool()
        reader_apply_settings_refresh()
        (the stock dead-code callback only wrote nvm->font_path and went back)
"""
import sys, os, hashlib, struct

SRC = r"D:\code\刷机工具及固件\analysis\filesystem\dyn\dynamic_app\APP\installer\MAIN.SO"
OUT = r"D:\code\_epui_build\out\main.so"
MD5 = "2ddf1cb206d17410afb9015c6352bbe9"


def bl(addr, target):
    off = target - (addr + 4)
    S = (off >> 24) & 1
    I1 = (off >> 23) & 1
    I2 = (off >> 22) & 1
    imm10 = (off >> 12) & 0x3FF
    imm11 = (off >> 1) & 0x7FF
    J1 = (~(I1 ^ S)) & 1
    J2 = (~(I2 ^ S)) & 1
    return struct.pack("<HH", 0xF000 | (S << 10) | imm10,
                       0xD000 | (J1 << 13) | (J2 << 11) | imm11)


def select_cb_patch():
    """Build the 28-byte replacement for 0x52f28..0x52f44."""
    seq = bytearray()
    seq += bytes.fromhex("2046")                # mov r0, r4        (path)
    seq += bl(0x52f2a, 0x1b1fc)                 # bl reader_font_apply_from_setting@plt
    seq += bytes.fromhex("0120")                # movs r0, #1
    seq += bytes.fromhex("0021")                # movs r1, #0
    seq += bl(0x52f32, 0x1c03c)                 # bl reader_nvm_write@plt
    seq += bl(0x52f36, 0x1a5cc)                 # bl reader_sync_epic_letter_pool@plt
    seq += bl(0x52f3a, 0x26ed8)                 # bl reader_apply_settings_refresh
    seq += bytes.fromhex("00bf")                # nop
    seq += bytes.fromhex("00e0")                # b.n 0x52f44
    seq += bytes.fromhex("00bf")                # nop
    assert len(seq) == 0x52f44 - 0x52f28, len(seq)
    return bytes(seq)


def main():
    d = bytearray(open(SRC, "rb").read())
    assert len(d) == 543180, len(d)
    m = hashlib.md5(d).hexdigest()
    assert m == MD5, "source MD5 %s != %s" % (m, MD5)

    # 1
    assert bytes(d[0x2a162:0x2a166]) == bytes.fromhex("0220e8e7"), d[0x2a162:0x2a166].hex()
    d[0x2a162:0x2a166] = bytes.fromhex("28f079ff")

    # 2
    assert bytes(d[0x52fae:0x52fb0]) == bytes.fromhex("48b3"), d[0x52fae:0x52fb0].hex()
    d[0x52fae:0x52fb0] = bytes.fromhex("29e0")

    # 3
    old = b"/external_sd/font/\x00"
    assert bytes(d[0x6a511:0x6a511 + len(old)]) == old, d[0x6a511:0x6a511 + len(old)]
    new = b"/sd0/fonts/\x00"
    d[0x6a511:0x6a511 + len(old)] = new + b"\x00" * (len(old) - len(new))

    # 4
    assert bytes(d[0x6cd46:0x6cd52]) == bytes.fromhex(
        "1400 1800 2400 3000 3c00 0000".replace(" ", "")), d[0x6cd46:0x6cd52].hex()
    d[0x6cd46:0x6cd52] = bytes.fromhex("1800 1c00 2500 2d00 3600 0000".replace(" ", ""))

    # 5
    old5 = bytes.fromhex("006908b1c8f74ef82046c7f72bfc286120b9152205490648c6f7acfa")
    assert bytes(d[0x52f28:0x52f44]) == old5, d[0x52f28:0x52f44].hex()
    d[0x52f28:0x52f44] = select_cb_patch()

    # only these regions may differ
    src = open(SRC, "rb").read()
    diffs = [i for i in range(len(src)) if src[i] != d[i]]
    allowed = list(range(0x2a162, 0x2a166)) + list(range(0x52fae, 0x52fb0)) + \
        list(range(0x6a511, 0x6a511 + len(old))) + list(range(0x6cd46, 0x6cd52)) + \
        list(range(0x52f28, 0x52f44))
    assert all(i in allowed for i in diffs), [hex(i) for i in diffs if i not in allowed][:10]

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    open(OUT, "wb").write(bytes(d))
    print("OUT", OUT, len(d), "bytes  md5", hashlib.md5(bytes(d)).hexdigest())
    print("diff bytes:", len(diffs), "regions ok")


if __name__ == "__main__":
    sys.exit(main())
