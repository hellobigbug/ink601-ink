# -*- coding: utf-8 -*-
"""Patch toolbar.epui: make the right status group open the quick panel.

Adds a `cp pid=quick_panel` click binding to the toolbar's right status
container (node id 3), which holds msg / 4G / BT / battery / time.
"""
import sys, os
sys.path.insert(0, r"D:\code")
import _epui_tlv as T

BASE = r"D:\code\刷机工具及固件\analysis\filesystem\dyn\dynamic_app\APP\MAIN\EXTERNAL\EPDUI\ZH_CN"
OUT = r"D:\code\_epui_build\out\toolbar.epui"


def find_node(n, a):
    if n["a"] == a:
        return n
    b = n.get("body") or {}
    for k in ("node1", "node2"):
        if b.get(k):
            r = find_node(b[k], a)
            if r:
                return r
    for nd in b.get("list_nodes") or []:
        r = find_node(nd, a)
        if r:
            return r
    for nd in b.get("nodes") or []:
        r = find_node(nd, a)
        if r:
            return r
    return None


def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    m = T.parse(open(os.path.join(BASE, "toolbar.epui"), "rb").read())
    assert m["structural"] and m["version"] == 3
    table = bytearray(m["strings_raw"])

    def add(s):
        o = table.find(s.encode() + b"\0")
        if o >= 0:
            return o
        o = len(table)
        table.extend(s.encode() + b"\0")
        return o

    cp = add("cp")
    pid = add("pid")
    qp = add("quick_panel")

    grp = find_node(m["payload"]["root"], 3)
    assert grp is not None and grp["type"] == 41
    grp["children"].append({"str_idx": cp, "n": 1, "pairs": [(pid, qp)]})
    grp["child_count"] = len(grp["children"])
    m["strings_raw"] = bytes(table)

    out = T.serialize(m)
    open(OUT, "wb").write(out)

    chk = T.parse(out)
    assert chk["structural"] and T.serialize(chk) == out
    n = find_node(chk["payload"]["root"], 3)
    print("OUT", OUT, len(out), "bytes")
    print("status group children:", [
        (T.string_at(chk, c["str_idx"]),
         [(T.string_at(chk, a), T.string_at(chk, b)) for a, b in c["pairs"]])
        for c in n["children"]])
    return 0


if __name__ == "__main__":
    sys.exit(main())
