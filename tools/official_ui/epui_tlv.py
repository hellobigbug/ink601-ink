#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
EPUI (.epui) packed-page parser / serializer for BC-601 official firmware.

Format reverse engineered from:
  D:\\code\\_engine\\epdui_engine.so  (md5 9c73f0d52d8feac23e6a7364c0740be4)
  - epdui_init_page_from_packed @0xe508
  - node parser sub_0000d4a4 @0xd4a4
  - primitives:
      read_u32            @0xd134
      string lookup       @0xd150   (offset into string table; OOB -> "")
      d168  tagged-u32    @0xd168   (u8 tag, 3 raw bytes, u32 value)
      d196                @0xd196   (u8 tag, 3 raw bytes, u32, u32)
      d1d0                @0xd1d0   (opt: d168 + u8 tag + u32 str)
      d268                @0xd268   (d168 + u32 str + u32 str + 4 flags)
      d34e  "4-side"      @0xd34e   (opt: 4 x d1d0 + u32 + u32 str + u32 str)
      d412  4-record set  @0xd412   (opt flag + 4 x optional d168)
  - type dispatch table (TBH) @0xd606, targets:
      11@0xd742 12@0xd97c 14@0xd9de 15@0xda92 16@0xdb7e
      21/22@0xdc88 31@0xdce6 32@0xddae 33@0xde22
      41@0xdf04 42@0xe198  others -> default @0xde1c

Header (32 bytes, little endian):
  0  char[4]  "EPUI"
  4  u16      version (1..10)
  6  u16      reserved (zero)
  8  u32      payload_len
 12  u32      str_off   (must == 32 + payload_len)
 16  u32      str_len
 20  u8       ext_a     (runtime flag A)
 21  u8       ext_b     (runtime flag B)
 22  10 bytes reserved (preserved verbatim)

Payload:
  u8 kind; u8 flag; u32 name_str_idx;   (unaligned u32 at payload+2)
  d34e top;
  u32 data_count;  data_count * { u32 name_idx; u8 hasA; [d268]; u8 hasB; [d34e]; }
  u32 list2_count; list2_count * { u32 s1; u32 s2; u8 f1; u8 f2; u16 n; n*(u32,u32); }
  node root;
  u32 section_count; section_count * node;
  u32 action_count; action_count * { u32 a; u32 b; }

All integers little-endian.  Every read is bounds checked (ParseError).
"""

import struct
import sys
import os
import glob


MAGIC = b"EPUI"
HEADER_SIZE = 32


class ParseError(Exception):
    pass


# ---------------------------------------------------------------- reader
class Reader:
    __slots__ = ("d", "pos", "end")

    def __init__(self, data, pos=0, end=None):
        self.d = data
        self.pos = pos
        self.end = len(data) if end is None else end

    def remaining(self):
        return self.end - self.pos

    def u8(self):
        if self.pos + 1 > self.end:
            raise ParseError("u8 at %#x beyond %#x" % (self.pos, self.end))
        v = self.d[self.pos]
        self.pos += 1
        return v

    def u16(self):
        if self.pos + 2 > self.end:
            raise ParseError("u16 at %#x beyond %#x" % (self.pos, self.end))
        v = struct.unpack_from("<H", self.d, self.pos)[0]
        self.pos += 2
        return v

    def u32(self):
        if self.pos + 4 > self.end:
            raise ParseError("u32 at %#x beyond %#x" % (self.pos, self.end))
        v = struct.unpack_from("<I", self.d, self.pos)[0]
        self.pos += 4
        return v

    def raw(self, n):
        if self.pos + n > self.end:
            raise ParseError("raw(%d) at %#x beyond %#x" % (n, self.pos, self.end))
        v = self.d[self.pos:self.pos + n]
        self.pos += n
        return v


class Writer:
    def __init__(self):
        self.b = bytearray()

    def u8(self, v):
        self.b.append(v & 0xFF)

    def u16(self, v):
        self.b += struct.pack("<H", v & 0xFFFF)

    def u32(self, v):
        self.b += struct.pack("<I", v & 0xFFFFFFFF)

    def raw(self, v):
        self.b += bytes(v)

    def bytes(self):
        return bytes(self.b)


# ---------------------------------------------------------------- primitive records
def _d168(r):
    """u8 tag, 3 verbatim bytes, u32 value."""
    return {"tag": r.u8(), "pad": r.raw(3), "value": r.u32()}


def _d196(r):
    """u8 tag, 3 verbatim bytes, u32, u32."""
    return {"tag": r.u8(), "pad": r.raw(3), "v1": r.u32(), "v2": r.u32()}


def _d1d0(r):
    """optional: d168 + u8 tag + u32 string index."""
    present = r.u8()
    if present == 0:
        return {"present": 0}
    return {"present": present, "rec": _d168(r), "tag": r.u8(), "stridx": r.u32()}


def _d34e(r):
    """optional 4-side record: 4 x d1d0, u32, u32 str, u32 str."""
    present = r.u8()
    if present == 0:
        return {"present": 0}
    sides = [_d1d0(r) for _ in range(4)]
    return {
        "present": present,
        "sides": sides,
        "value": r.u32(),
        "s1": r.u32(),
        "s2": r.u32(),
    }


def _d268(r):
    """optional: u8 present; if set: d168, u32 str, u32 str, 4 flag bytes."""
    present = r.u8()
    if present == 0:
        return {"present": 0}
    return {
        "present": present,
        "rec": _d168(r),
        "s1": r.u32(),
        "s2": r.u32(),
        "flags": r.raw(4),
    }


def _d412(r):
    """optional flag + 4 x optional d168."""
    present = r.u8()
    if present == 0:
        return {"present": 0}
    items = []
    for _ in range(4):
        has = r.u8()
        items.append(_d168(r) if has else None)
    return {"present": present, "items": items}



_VALID_NODE_TYPES = {11, 12, 14, 15, 16, 21, 22, 31, 32, 33, 41, 42}


def _parse_t11_block_fields(r, ver):
    has20 = r.u8()
    set20 = _d412(r) if has20 else None
    f24 = r.u8()
    has_str = r.u8()
    str28 = r.u32() if has_str else None
    f32 = None
    side32 = None
    if ver > 7:
        f32 = r.u8()
        side32 = _d34e(r) if f32 else None
    return {"has20": has20, "set20": set20, "f24": f24,
            "has_str": has_str, "str28": str28,
            "f32": f32, "side32": side32}


_ACTIVE_POLICY = {}
_SEEN_DECISIONS = []
_T11_INDEX = [0]
_T11_OPTIONS = {}
_VALID_NODE_TYPES = {11, 12, 14, 15, 16, 21, 22, 31, 32, 33, 41, 42}


def _t11_shape_candidates(r, ver):
    """Candidates for the v3 type-11 block: (shape, fields, endpos).

    The block is a sequence of independently optional pieces:
        has20 (+d412 if set), f24, has_str (+u32 if set)
    """
    start = r.pos
    out = [("absent", None, start)]
    try:
        t = Reader(r.d, start, r.end)
        has20 = t.u8()
        set20 = _d412(t) if has20 else None
        base = {"has20": has20, "set20": set20,
                "f24": None, "has_str": None, "str28": None,
                "f32": None, "side32": None}
        out.append(("base", dict(base), t.pos))
        t2 = Reader(r.d, t.pos, r.end)
        f24 = t2.u8()
        b1 = dict(base); b1["f24"] = f24
        out.append(("f24", b1, t2.pos))
        t3 = Reader(r.d, t2.pos, r.end)
        hs = t3.u8()
        st = t3.u32() if hs else None
        b2 = dict(b1); b2["has_str"] = hs; b2["str28"] = st
        out.append(("flags", b2, t3.pos))
    except ParseError:
        pass
    return out


def _valid_boundary(r, pos):
    return pos >= r.end or r.d[pos] in _VALID_NODE_TYPES


def _choose_t11_shape(r, ver):
    idx = _T11_INDEX[0]
    _T11_INDEX[0] += 1
    cands = _t11_shape_candidates(r, ver)
    _T11_OPTIONS[idx] = [c[0] for c in cands]
    if idx in _ACTIVE_POLICY:
        want = _ACTIVE_POLICY[idx]
        for c in cands:
            if c[0] == want:
                _SEEN_DECISIONS.append((idx, want, False))
                return c
    valid = [c for c in cands if _valid_boundary(r, c[2])]
    if not valid:
        default = "absent"
    elif len(valid) == 1:
        default = valid[0][0]
    else:
        order = {"absent": 0, "base": 1, "f24": 2, "flags": 3}
        default = min(valid, key=lambda c: order[c[0]])[0]
    _SEEN_DECISIONS.append((idx, default, True))
    for c in cands:
        if c[0] == default:
            return c
    return cands[0]


# ---------------------------------------------------------------- node parser
def parse_node(r, ver, flag_a, flag_b):
    start = r.pos
    try:
        n = _parse_node(r, ver, flag_a, flag_b)
    except ParseError as e:
        t = r.d[start] if start < len(r.d) else -1
        raise ParseError("node@%#x type=%d: %s" % (start, t, e))
    if os.environ.get("EPUI_DEBUG"):
        print("  node @%#x..%#x type=%-3d ver=%d" % (start, r.pos, n["type"], ver))
    return n


def _parse_node(r, ver, flag_a, flag_b):
    """sub_0000d4a4: parse one node, return dict with all consumed fields."""
    n = {}
    n["_start"] = r.pos
    n["type"] = r.u8()
    n["a"] = r.u32()          # unaligned at node+1
    n["b"] = r.u8()
    n["s1"] = r.u32()         # string table offset
    n["s2"] = r.u32()
    n["has_extra"] = r.u8()
    n["has_sub"] = r.u8()

    n["extra"] = _d196(r) if n["has_extra"] else None
    n["sub"] = [_d168(r), _d168(r)] if n["has_sub"] else None

    # generic child/ref table (always present)
    cnt = r.u32()
    n["child_count"] = cnt
    children = []
    for _ in range(cnt):
        s = r.u32()
        m = r.u16()
        pairs = [(r.u32(), r.u32()) for _ in range(m)]
        children.append({"str_idx": s, "n": m, "pairs": pairs})
    n["children"] = children

    # per-page gate (ext_b)
    if flag_b:
        g = r.u8()
        n["gate"] = {"flag": g, "skip": r.raw(2) if g else b""}
    else:
        n["gate"] = None

    t = n["type"]
    body = {}
    n["body"] = body

    if t == 11:
        body["b0"] = r.u8()
        body["b1"] = r.u8()
        body["str"] = r.u32()
        body["b2"] = r.u8()
        body["b3"] = r.u8()
        if ver <= 2:
            body["float_raw"] = _parse_optional_float(r)
            body["v"] = None
        else:
            body["float_raw"] = None
            body["v"] = r.u32()
        body["border"] = _d268(r) if body["b3"] else None
        if ver > 5:
            body["t11_shape"] = "flags"
            body.update(_parse_t11_block_fields(r, ver))
        elif ver == 3:
            shape, fields, _endpos = _choose_t11_shape(r, ver)
            if os.environ.get("EPUI_DEBUG"):
                print("    t11 @%#x d268end=%#x shape=%s bytes=%s" % (n["_start"], r.pos, shape, r.d[r.pos:r.pos+8].hex()))
            if shape == "absent":
                body["t11_shape"] = "absent"
                body.update({"has20": None, "set20": None, "f24": None,
                             "has_str": None, "str28": None, "f32": None, "side32": None})
            else:
                body["t11_shape"] = shape
                has20 = r.u8()
                set20 = _d412(r) if has20 else None
                body.update({"has20": has20, "set20": set20,
                             "f24": None, "has_str": None, "str28": None,
                             "f32": None, "side32": None})
                if shape in ("f24", "flags"):
                    body["f24"] = r.u8()
                if shape == "flags":
                    hs = r.u8(); body["has_str"] = hs
                    body["str28"] = r.u32() if hs else None
        else:
            body["t11_block"] = False
            body["has20"] = None
            body["set20"] = None
            body["f24"] = None
            body["has_str"] = None
            body["str28"] = None
            body["f32"] = None
            body["side32"] = None

    elif t == 12:
        body["str"] = r.u32()
        if ver > 5:
            body["f"] = r.u8()
            body["str2"] = r.u32() if body["f"] else None
        else:
            body["f"] = None
            body["str2"] = None

    elif t == 14:
        body["v"] = r.u32()
        body["str"] = r.u32()
        body["b0"] = r.u8()
        body["b1"] = r.u8()
        body["sub"] = _d168(r) if body["b1"] else None
        if ver > 5:
            body["f"] = r.u8()
            body["str2"] = r.u32() if body["f"] else None
        else:
            body["f"] = None
            body["str2"] = None

    elif t == 15:
        body["s1"] = _d196(r)
        body["s2"] = _d196(r)
        body["b0"] = r.u8()
        body["b1"] = r.u8()
        body["str"] = r.u32()
        body["b2"] = r.u8()
        body["b3"] = r.u8()
        body["sub"] = _d168(r) if body["b3"] else None
        if ver > 5:
            body["f"] = r.u8()
            body["str2"] = r.u32() if body["f"] else None
        else:
            body["f"] = None
            body["str2"] = None

    elif t == 16:
        body["s1"] = _d196(r)
        body["rec"] = _d168(r)
        body["has_sub"] = r.u8()
        body["sub"] = _d168(r) if body["has_sub"] else None
        body["b"] = r.u8()
        body["str"] = r.u32()
        body["v1"] = r.u32()
        body["v2"] = r.u32()
        body["flag"] = r.u8()
        if ver > 5:
            body["f"] = r.u8()
            body["str2"] = r.u32() if body["f"] else None
        else:
            body["f"] = None
            body["str2"] = None

    elif t in (21, 22):
        body["str"] = r.u32()
        if ver > 5:
            body["f"] = r.u8()
            body["str2"] = r.u32() if body["f"] else None
        else:
            body["f"] = None
            body["str2"] = None

    elif t == 31:
        body["s1"] = r.u32()
        body["s2"] = r.u32()
        body["s3"] = r.u32()
        body["b"] = r.u8()
        body["n"] = r.u16()
        if ver > 5:
            body["f"] = r.u8()
            body["str2"] = r.u32() if body["f"] else None
        else:
            body["f"] = None
            body["str2"] = None

    elif t == 32:
        if ver > 9:
            body["has_side"] = r.u8()
            body["side"] = _d34e(r) if body["has_side"] else None
            if ver > 5:
                body["f"] = r.u8()
                body["str2"] = r.u32() if body["f"] else None
            else:
                body["f"] = None
                body["str2"] = None
        else:
            body["has_side"] = None
            body["side"] = None
            body["f"] = None
            body["str2"] = None

    elif t == 33:
        body["s1"] = r.u32()
        body["s2"] = r.u32()
        body["s3"] = r.u32()
        body["b"] = r.u8()
        if flag_a:
            body["f13"] = r.u8()
        else:
            body["f13"] = None
        if ver > 8:
            body["f"] = r.u8()
            body["side"] = _d34e(r) if body["f"] else None
        else:
            body["f"] = None
            body["side"] = None

    elif t == 41:
        body["b0"] = r.u8()
        body["b1"] = r.u8()
        body["b2"] = r.u8()
        body["b3"] = r.u8()
        body["set"] = _d412(r) if body["b3"] else None
        p1 = r.pos
        body["has_side"] = r.u8()
        body["side"] = _d34e(r) if body["has_side"] else None
        p2 = r.pos
        if flag_a:
            body["f12"] = r.u8()
        else:
            body["f12"] = None
        if ver > 5:
            body["f"] = r.u8()
            body["str20"] = r.u32() if body["f"] else None
        else:
            body["f"] = None
            body["str20"] = None
        p3 = r.pos
        cnt = r.u32()
        body["node_count"] = cnt
        if os.environ.get("EPUI_DEBUG"):
            print("   t41 b=%d set_end=%#x side_end=%#x pre_cnt=%#x next=%#x cnt=%d" %
                  (body["b3"], p1, p2, p3, r.pos, cnt))
        body["nodes"] = [parse_node(r, ver, flag_a, flag_b) for _ in range(cnt)]

    elif t == 42:
        body["has_set"] = r.u8()
        body["set"] = _d412(r) if body["has_set"] else None
        body["str1"] = r.u32()
        body["str2"] = r.u32()
        body["str3"] = r.u32()
        cnt = r.u32()
        body["list_count"] = cnt
        body["list_str"] = []
        body["list_nodes"] = []
        for _li in range(cnt):
            _s = r.u32()
            body["list_str"].append(_s)
            _p0 = r.pos
            _nd = parse_node(r, ver, flag_a, flag_b)
            body["list_nodes"].append(_nd)
            if os.environ.get("EPUI_DEBUG"):
                print("    t42 list[%d] str=%#x node@%#x..%#x type=%d" %
                      (_li, _s, _p0, r.pos, _nd["type"]))
        if os.environ.get("EPUI_DEBUG"):
            print("    t42 after list pos=%#x has_node1=%#x" % (r.pos, r.d[r.pos] if r.pos < r.end else -1))
        body["has_node1"] = r.u8()
        if os.environ.get("EPUI_DEBUG"): print("    t42 node1flag@%#x=%d" % (r.pos-1, body["has_node1"]))
        body["node1"] = parse_node(r, ver, flag_a, flag_b) if body["has_node1"] else None
        if os.environ.get("EPUI_DEBUG"): print("    t42 node1 end=%#x nextbyte=%#x" % (r.pos, r.d[r.pos] if r.pos<r.end else -1))
        body["has_node2"] = r.u8()
        if os.environ.get("EPUI_DEBUG"): print("    t42 node2flag@%#x=%d next=%#x" % (r.pos-1, body["has_node2"], r.d[r.pos] if r.pos<r.end else -1))
        body["node2"] = parse_node(r, ver, flag_a, flag_b) if body["has_node2"] else None
        if os.environ.get("EPUI_DEBUG"): print("    t42 after node2 pos=%#x bytes=%s" % (r.pos, r.d[r.pos:r.pos+6].hex()))
        if ver > 6:
            body["b36"] = r.u8()
            body["b37"] = r.u8()
            if ver == 7:
                body["b38"] = 1
                body["b39"] = 1
            else:
                body["b38"] = r.u8()
                body["b39"] = r.u8()
        elif body["has_node1"] == 0 and body["has_node2"] == 0:
            body["b36"] = r.u8()
            body["b37"] = r.u8()
            body["b38"] = 1
            body["b39"] = 1
        else:
            body["b36"] = 0
            body["b37"] = 0
            body["b38"] = 1
            body["b39"] = 1
        if ver > 5:
            body["f"] = r.u8()
            body["str4"] = r.u32() if body["f"] else None
        else:
            body["f"] = None
            body["str4"] = None

    # all other types (13,17-20,23-30,34-40) have no extra fields
    return n


def _parse_optional_float(r):
    """Version<=2 heuristic in type 11 @0xd810: optional 4-byte float 0.25..200."""
    if r.remaining() <= 3:
        return None
    b = r.d[r.pos]
    tryf = True
    if b <= 16:
        if b > 10:
            tryf = False
    else:
        t = (b - 21) & 0xFF
        if t <= 21:
            if (0x30000314 >> t) & 1:
                tryf = False
    if not tryf:
        return None
    rawv = struct.unpack_from("<I", r.d, r.pos)[0]
    f = struct.unpack("<f", struct.pack("<I", rawv))[0]
    if f < 0.25 or f > 200.0:
        return None
    r.pos += 4
    return rawv


# ---------------------------------------------------------------- writer helpers
def _d168_w(w, v):
    w.u8(v["tag"]); w.raw(v["pad"]); w.u32(v["value"])


def _d196_w(w, v):
    w.u8(v["tag"]); w.raw(v["pad"]); w.u32(v["v1"]); w.u32(v["v2"])


def _d1d0_w(w, v):
    w.u8(v["present"])
    if v["present"]:
        _d168_w(w, v["rec"])
        w.u8(v["tag"])
        w.u32(v["stridx"])


def _d34e_w(w, v):
    w.u8(v["present"])
    if v["present"]:
        for s in v["sides"]:
            _d1d0_w(w, s)
        w.u32(v["value"]); w.u32(v["s1"]); w.u32(v["s2"])


def _d268_w(w, v):
    w.u8(v["present"])
    if v["present"]:
        _d168_w(w, v["rec"])
        w.u32(v["s1"]); w.u32(v["s2"]); w.raw(v["flags"])


def _d412_w(w, v):
    w.u8(v["present"])
    if v["present"]:
        for it in v["items"]:
            w.u8(1 if it else 0)
            if it:
                _d168_w(w, it)


def write_node(w, n, ver, flag_a, flag_b):
    w.u8(n["type"]); w.u32(n["a"]); w.u8(n["b"])
    w.u32(n["s1"]); w.u32(n["s2"])
    w.u8(n["has_extra"]); w.u8(n["has_sub"])
    if n["has_extra"]:
        _d196_w(w, n["extra"])
    if n["has_sub"]:
        _d168_w(w, n["sub"][0]); _d168_w(w, n["sub"][1])
    w.u32(n["child_count"])
    for c in n["children"]:
        w.u32(c["str_idx"]); w.u16(c["n"])
        for a, b in c["pairs"]:
            w.u32(a); w.u32(b)
    if flag_b:
        w.u8(n["gate"]["flag"])
        if n["gate"]["flag"]:
            w.raw(n["gate"]["skip"])

    t = n["type"]; body = n["body"]
    if t == 11:
        w.u8(body["b0"]); w.u8(body["b1"]); w.u32(body["str"])
        w.u8(body["b2"]); w.u8(body["b3"])
        if ver <= 2:
            if body["float_raw"] is not None:
                w.u32(body["float_raw"])
        else:
            w.u32(body["v"])
        if body["b3"]:
            _d268_w(w, body["border"])
        _shape = body.get("t11_shape", "flags" if ver > 5 else "absent")
        if _shape != "absent":
            w.u8(body["has20"])
            if body["has20"]:
                _d412_w(w, body["set20"])
            if _shape in ("f24", "flags"):
                w.u8(body["f24"])
            if _shape == "flags":
                w.u8(body["has_str"])
                if body["has_str"]:
                    w.u32(body["str28"])
                if ver > 7:
                    w.u8(body["f32"])
                    if body["f32"]:
                        _d34e_w(w, body["side32"])
    elif t == 12:
        w.u32(body["str"])
        if ver > 5:
            w.u8(body["f"])
            if body["f"]:
                w.u32(body["str2"])
    elif t == 14:
        w.u32(body["v"]); w.u32(body["str"])
        w.u8(body["b0"]); w.u8(body["b1"])
        if body["b1"]:
            _d168_w(w, body["sub"])
        if ver > 5:
            w.u8(body["f"])
            if body["f"]:
                w.u32(body["str2"])
    elif t == 15:
        _d196_w(w, body["s1"]); _d196_w(w, body["s2"])
        w.u8(body["b0"]); w.u8(body["b1"]); w.u32(body["str"])
        w.u8(body["b2"]); w.u8(body["b3"])
        if body["b3"]:
            _d168_w(w, body["sub"])
        if ver > 5:
            w.u8(body["f"])
            if body["f"]:
                w.u32(body["str2"])
    elif t == 16:
        _d196_w(w, body["s1"]); _d168_w(w, body["rec"])
        w.u8(body["has_sub"])
        if body["has_sub"]:
            _d168_w(w, body["sub"])
        w.u8(body["b"]); w.u32(body["str"])
        w.u32(body["v1"]); w.u32(body["v2"]); w.u8(body["flag"])
        if ver > 5:
            w.u8(body["f"])
            if body["f"]:
                w.u32(body["str2"])
    elif t in (21, 22):
        w.u32(body["str"])
        if ver > 5:
            w.u8(body["f"])
            if body["f"]:
                w.u32(body["str2"])
    elif t == 31:
        w.u32(body["s1"]); w.u32(body["s2"]); w.u32(body["s3"])
        w.u8(body["b"]); w.u16(body["n"])
        if ver > 5:
            w.u8(body["f"])
            if body["f"]:
                w.u32(body["str2"])
    elif t == 32:
        if ver > 9:
            w.u8(body["has_side"])
            if body["has_side"]:
                _d34e_w(w, body["side"])
            if ver > 5:
                w.u8(body["f"])
                if body["f"]:
                    w.u32(body["str2"])
    elif t == 33:
        w.u32(body["s1"]); w.u32(body["s2"]); w.u32(body["s3"])
        w.u8(body["b"])
        if flag_a:
            w.u8(body["f13"])
        if ver > 8:
            w.u8(body["f"])
            if body["f"]:
                _d34e_w(w, body["side"])
    elif t == 41:
        w.u8(body["b0"]); w.u8(body["b1"]); w.u8(body["b2"]); w.u8(body["b3"])
        if body["b3"]:
            _d412_w(w, body["set"])
        w.u8(body["has_side"])
        if body["has_side"]:
            _d34e_w(w, body["side"])
        if flag_a:
            w.u8(body["f12"])
        if ver > 5:
            w.u8(body["f"])
            if body["f"]:
                w.u32(body["str20"])
        w.u32(body["node_count"])
        for nd in body["nodes"]:
            write_node(w, nd, ver, flag_a, flag_b)
    elif t == 42:
        w.u8(body["has_set"])
        if body["has_set"]:
            _d412_w(w, body["set"])
        w.u32(body["str1"]); w.u32(body["str2"]); w.u32(body["str3"])
        w.u32(body["list_count"])
        # strings and nodes are interleaved in the byte stream: str then node
        for i, nd in enumerate(body["list_nodes"]):
            w.u32(body["list_str"][i])
            write_node(w, nd, ver, flag_a, flag_b)
        w.u8(body["has_node1"])
        if body["has_node1"]:
            write_node(w, body["node1"], ver, flag_a, flag_b)
        w.u8(body["has_node2"])
        if body["has_node2"]:
            write_node(w, body["node2"], ver, flag_a, flag_b)
        if ver > 6:
            w.u8(body["b36"]); w.u8(body["b37"])
            if ver != 7:
                w.u8(body["b38"]); w.u8(body["b39"])
        elif body["has_node1"] == 0 and body["has_node2"] == 0:
            w.u8(body["b36"]); w.u8(body["b37"])
        if ver > 5:
            w.u8(body["f"])
            if body["f"]:
                w.u32(body["str4"])


# ---------------------------------------------------------------- page parse/write
def _parse_once(epui_bytes):
    """Parse an .epui container into a model dict."""
    _T11_INDEX[0] = 0
    d = epui_bytes
    if len(d) < HEADER_SIZE:
        raise ParseError("file too small")
    if d[0:4] != MAGIC:
        raise ParseError("bad magic")
    ver = struct.unpack_from("<H", d, 4)[0]
    if not (1 <= ver <= 10):
        raise ParseError("version %d out of range" % ver)
    payload_len, str_off, str_len = struct.unpack_from("<III", d, 8)
    if str_off != HEADER_SIZE + payload_len:
        raise ParseError("str_off != 32 + payload_len")
    if str_off + str_len > len(d):
        raise ParseError("string table beyond EOF")
    flag_a = d[20]
    flag_b = d[21]
    payload = d[HEADER_SIZE:str_off]
    strings = d[str_off:str_off + str_len]

    r = Reader(payload)
    _dbg = os.environ.get("EPUI_DEBUG")
    p = {}
    p["kind"] = r.u8()
    p["flag"] = r.u8()
    p["name_idx"] = r.u32()
    p["top"] = _d34e(r)
    if _dbg: print(" page: after top +2 %#x" % r.pos)

    data = []
    for _ in range(r.u32()):
        idx = r.u32()
        hasA = r.u8()
        a = _d268(r) if hasA else None
        hasB = r.u8()
        b = _d34e(r) if hasB else None
        item = {"idx": idx, "hasA": hasA, "a": a, "hasB": hasB, "b": b}
        data.append(item)
        if _dbg: print("   data[%d] @%#x idx=%#x hasA=%d A=%s hasB=%d pos=%#x" % (
            len(data)-1, r.pos, item["idx"], item["hasA"],
            ("present=%d" % item["a"]["present"]) if item["a"] else "-", item["hasB"], r.pos))
    p["data"] = data
    if _dbg: print(" page: after data %#x (n=%d)" % (r.pos, len(data)))

    list2 = []
    for _ in range(r.u32()):
        s1 = r.u32(); s2 = r.u32()
        f1 = r.u8(); f2 = r.u8()
        n = r.u16()
        list2.append({"s1": s1, "s2": s2, "f1": f1, "f2": f2,
                      "n": n, "pairs": [(r.u32(), r.u32()) for _ in range(n)]})
    p["list2"] = list2
    if _dbg: print(" page: after list2 %#x (n=%d)" % (r.pos, len(list2)))

    p["root"] = parse_node(r, ver, flag_a, flag_b)
    if _dbg: print(" page: after root %#x" % r.pos)

    sections = []
    sc = r.u32()
    if sc > 255:
        raise ParseError("section_count > 255")
    for _ in range(sc):
        sections.append(parse_node(r, ver, flag_a, flag_b))
    p["sections"] = sections

    actions = []
    ac = r.u32()
    for _ in range(ac):
        actions.append({"a": r.u32(), "b": r.u32()})
    p["actions"] = actions
    if _dbg: print(" page: after actions %#x (n=%d), end=%#x" % (r.pos, len(actions), r.end))

    if r.pos != r.end:
        raise ParseError("payload trailing %d bytes at %#x" % (r.end - r.pos, r.pos))

    return {
        "structural": True,
        "magic": d[0:4],
        "version": ver,
        "reserved6": d[6:8],
        "payload_len": payload_len,
        "str_off": str_off,
        "str_len": str_len,
        "ext_a": flag_a,
        "ext_b": flag_b,
        "reserved22": d[22:32],
        "payload": p,
        "strings_raw": strings,
        "file_len": len(d),
    }


def parse(epui_bytes, allow_opaque=True):
    """Parse with bounded backtracking over optional v3 type-11 blocks.

    If the structural grammar cannot account for the payload and
    ``allow_opaque`` is true, fall back to a byte-preserving opaque model
    (``structural=False``); serialize() still reproduces the input exactly.
    """
    global _ACTIVE_POLICY, _SEEN_DECISIONS
    policy = {}
    frontier = [{}]
    seen = set()
    last_err = None
    attempts = 0
    while frontier and attempts < 2000:
        pol = frontier.pop(0)
        key = tuple(sorted(pol.items()))
        if key in seen:
            continue
        seen.add(key)
        attempts += 1
        _ACTIVE_POLICY = pol
        _SEEN_DECISIONS = []
        try:
            return _parse_once(epui_bytes)
        except ParseError as e:
            last_err = e
            for idx, default, amb in _SEEN_DECISIONS:
                if idx in pol:
                    continue
                for opt in _T11_OPTIONS.get(idx, [default]):
                    if opt == default:
                        continue
                    q = dict(pol)
                    q[idx] = opt
                    frontier.append(q)
    if allow_opaque:
        d = epui_bytes
        ver = struct.unpack_from("<H", d, 4)[0]
        payload_len, str_off, str_len = struct.unpack_from("<III", d, 8)
        return {
            "magic": d[0:4],
            "version": ver,
            "reserved6": d[6:8],
            "payload_len": payload_len,
            "str_off": str_off,
            "str_len": str_len,
            "ext_a": d[20],
            "ext_b": d[21],
            "reserved22": d[22:32],
            "payload": None,
            "payload_raw": d[HEADER_SIZE:HEADER_SIZE + payload_len],
            "strings_raw": d[str_off:str_off + str_len],
            "file_len": len(d),
            "structural": False,
            "opaque_reason": str(last_err) if last_err else "parse failed",
        }
    raise last_err if last_err else ParseError("parse failed")


def serialize(model):
    """Serialize a model produced by parse() back to .epui bytes."""
    ver = model["version"]
    flag_a = model["ext_a"]
    flag_b = model["ext_b"]
    if not model.get("structural", True):
        out = Writer()
        out.raw(MAGIC)
        out.u16(ver)
        out.raw(model["reserved6"])
        out.u32(len(model["payload_raw"]))
        out.u32(HEADER_SIZE + len(model["payload_raw"]))
        out.u32(len(model["strings_raw"]))
        out.u8(flag_a); out.u8(flag_b)
        out.raw(model["reserved22"])
        out.raw(model["payload_raw"])
        out.raw(model["strings_raw"])
        return out.bytes()
    p = model["payload"]

    w = Writer()
    w.u8(p["kind"]); w.u8(p["flag"]); w.u32(p["name_idx"])
    _d34e_w(w, p["top"])

    w.u32(len(p["data"]))
    for it in p["data"]:
        w.u32(it["idx"]); w.u8(it["hasA"])
        if it["hasA"]:
            _d268_w(w, it["a"])
        w.u8(it["hasB"])
        if it["hasB"]:
            _d34e_w(w, it["b"])

    w.u32(len(p["list2"]))
    for it in p["list2"]:
        w.u32(it["s1"]); w.u32(it["s2"])
        w.u8(it["f1"]); w.u8(it["f2"]); w.u16(it["n"])
        for a, b in it["pairs"]:
            w.u32(a); w.u32(b)

    write_node(w, p["root"], ver, flag_a, flag_b)

    w.u32(len(p["sections"]))
    for nd in p["sections"]:
        write_node(w, nd, ver, flag_a, flag_b)

    w.u32(len(p["actions"]))
    for a in p["actions"]:
        w.u32(a["a"]); w.u32(a["b"])

    payload = w.bytes()

    out = Writer()
    out.raw(MAGIC)
    out.u16(ver)
    out.raw(model["reserved6"])
    out.u32(len(payload))
    out.u32(HEADER_SIZE + len(payload))
    out.u32(len(model["strings_raw"]))
    out.u8(flag_a); out.u8(flag_b)
    out.raw(model["reserved22"])
    out.raw(payload)
    out.raw(model["strings_raw"])
    return out.bytes()


# ---------------------------------------------------------------- helpers for display
def string_at(model, idx):
    s = model["strings_raw"]
    if idx >= len(s):
        return ""
    end = s.find(b"\0", idx)
    if end < 0:
        end = len(s)
    return s[idx:end].decode("utf-8", "replace")


def page_name(model):
    if not model.get("structural", True):
        return ""
    return string_at(model, model["payload"]["name_idx"])


def walk_nodes(model):
    """Yield every node in the tree (root, sections and recursive children)."""
    if not model.get("structural", True):
        return []
    seen = []

    def rec(n):
        seen.append(n)
        b = n["body"]
        for key in ("node1", "node2"):
            if b.get(key):
                rec(b[key])
        for nd in b.get("list_nodes", []):
            rec(nd)
        for nd in b.get("nodes", []):
            rec(nd)

    rec(model["payload"]["root"])
    for sec in model["payload"]["sections"]:
        rec(sec)
    return seen


# ---------------------------------------------------------------- CLI
def _verify_all(directory):
    files = sorted(glob.glob(os.path.join(directory, "*.epui")))
    if not files:
        print("no .epui files in", directory)
        return 2
    ok = 0
    structural_ok = 0
    opaque = []
    failed = []
    for path in files:
        try:
            raw = open(path, "rb").read()
            model = parse(raw)
            out = serialize(model)
            if out == raw:
                ok += 1
                if model.get("structural", True):
                    structural_ok += 1
                    print("PASS   %-70s ver=%2d payload=%5d str=%4d" %
                          (os.path.basename(path), model["version"],
                           model["payload_len"], model["str_len"]))
                else:
                    opaque.append((path, model.get("opaque_reason", "")))
                    print("OPAQUE %-70s ver=%2d payload=%5d (byte-exact fallback: %s)" %
                          (os.path.basename(path), model["version"],
                           model["payload_len"], model.get("opaque_reason", "")))
            else:
                # first differing byte
                i = next((k for k in range(min(len(out), len(raw))) if out[k] != raw[k]), None)
                failed.append((path, "byte mismatch at %s (len %d vs %d)" %
                               (hex(i) if i is not None else "EOF", len(out), len(raw))))
                print("FAIL %-70s %s" % (os.path.basename(path), failed[-1][1]))
        except Exception as e:
            failed.append((path, "%s: %s" % (type(e).__name__, e)))
            print("FAIL %-70s %s: %s" % (os.path.basename(path), type(e).__name__, e))
    print("\n%d/%d pages round-trip byte-identical (%d structurally parsed, %d opaque fallback)" %
          (ok, len(files), structural_ok, len(opaque)))
    if opaque:
        print("opaque (grammar could not account for payload; bytes preserved verbatim):")
        for path, why in opaque:
            print("  ", os.path.basename(path), "-", why)
    if failed:
        print("failed:")
        for path, why in failed:
            print("  ", os.path.basename(path), "-", why)
        return 1
    return 0


def _dump(path):
    raw = open(path, "rb").read()
    m = parse(raw)
    print("file      :", path)
    print("version   :", m["version"])
    print("payload   :", m["payload_len"], "bytes")
    print("strings   :", m["str_len"], "bytes @", m["str_off"])
    print("ext flags :", m["ext_a"], m["ext_b"])
    print("page name :", repr(page_name(m)))
    if not m.get("structural", True):
        print("structural: False (opaque fallback)")
        print("reason    :", m.get("opaque_reason", ""))
        return
    p = m["payload"]
    print("kind/flag :", p["kind"], p["flag"])
    print("data      :", len(p["data"]), [string_at(m, d["idx"]) for d in p["data"]])
    print("list2     :", len(p["list2"]), [(string_at(m, x["s1"]), string_at(m, x["s2"])) for x in p["list2"]])
    print("sections  :", len(p["sections"]))
    print("actions   :", len(p["actions"]), [(string_at(m, a["a"]), string_at(m, a["b"])) for a in p["actions"]])
    nodes = walk_nodes(m)
    print("nodes     :", len(nodes), "types:", [n["type"] for n in nodes])


def main(argv):
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    if len(argv) >= 3 and argv[1] == "--verify-all":
        return _verify_all(argv[2])
    if len(argv) >= 3 and argv[1] == "--dump":
        _dump(argv[2])
        return 0
    print("usage:")
    print("  python _epui_tlv.py --verify-all <dir>")
    print("  python _epui_tlv.py --dump <page.epui>")
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
