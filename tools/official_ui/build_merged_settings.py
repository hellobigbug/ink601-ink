# -*- coding: utf-8 -*-
"""Build a merged settings page: settings.epui + settings_page_2.epui -> one page.

Strategy:
  * keep page1 as the base (header, name, data styles, strings)
  * append page2's string table verbatim; delta = len(table1); remap every
    string offset inside the copied page2 subtrees by +delta
  * copy page2 root nodes [0..content_count) (drop spacer + pager footer)
    and insert them before page1's spacer node
  * drop page1's pager footer node
  * merge action defaults (page2 keys not already present in page1)
  * renumber copied node ids by +0x1000 to keep ids unique within the page
"""
import sys, os, json
sys.path.insert(0, r"D:\code")
import _epui_tlv as T

BASE = r"D:\code\刷机工具及固件\analysis\filesystem\dyn\dynamic_app\APP\MAIN\EXTERNAL\EPDUI\ZH_CN"
OUT = r"D:\code\_epui_build\out\settings.epui"

STR_FIELDS = ("str", "str1", "str2", "str3", "str4", "str20", "str28", "stridx")


def remap_node(n, delta):
    n["s1"] += delta
    n["s2"] += delta
    b = n.get("body") or {}
    for k in STR_FIELDS:
        v = b.get(k)
        if isinstance(v, int):
            b[k] = v + delta
    side = b.get("side")
    if side and side.get("present"):
        for s in side["sides"]:
            if s.get("present"):
                s["stridx"] += delta
        side["s1"] += delta
        side["s2"] += delta
    for c in n.get("children") or []:
        c["str_idx"] += delta
        c["pairs"] = [(a + delta, bb + delta) for a, bb in c["pairs"]]
    for k in ("node1", "node2"):
        if b.get(k):
            remap_node(b[k], delta)
    for nd in b.get("list_nodes") or []:
        remap_node(nd, delta)
    for nd in b.get("nodes") or []:
        remap_node(nd, delta)


def renumber(n, base):
    n["a"] += base
    b = n.get("body") or {}
    for k in ("node1", "node2"):
        if b.get(k):
            renumber(b[k], base)
    for nd in b.get("list_nodes") or []:
        renumber(nd, base)
    for nd in b.get("nodes") or []:
        renumber(nd, base)


def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    m1 = T.parse(open(os.path.join(BASE, "settings.epui"), "rb").read())
    m2 = T.parse(open(os.path.join(BASE, "settings_page_2.epui"), "rb").read())
    assert m1["structural"] and m2["structural"], "need structural pages"

    s1, s2 = m1["strings_raw"], m2["strings_raw"]
    assert s1.endswith(b"\0") and s2.endswith(b"\0"), "string tables must end with NUL"
    delta = len(s1)
    m1["strings_raw"] = s1 + s2

    root1 = m1["payload"]["root"]
    root2 = m2["payload"]["root"]
    rows1 = root1["body"]["nodes"]
    rows2 = root2["body"]["nodes"]
    assert len(rows1) == 8 and len(rows2) == 6

    content2 = rows2[:4]          # 4 content rows, drop spacer (index4) + pager (index5)
    for nd in content2:
        remap_node(nd, delta)
        renumber(nd, 0x1000)

    # page1: rows 0..5 content, 6 spacer, 7 pager footer -> drop footer, insert before spacer
    merged_rows = rows1[:6] + content2 + [rows1[6]]
    root1["body"]["nodes"] = merged_rows
    root1["body"]["node_count"] = len(merged_rows)

    # merge action defaults
    have = {T.string_at(m1, a["a"]) for a in m1["payload"]["actions"]}
    added = 0
    for a in m2["payload"]["actions"]:
        k = T.string_at(m2, a["a"])
        if k in have:
            continue
        m1["payload"]["actions"].append({"a": a["a"] + delta, "b": a["b"] + delta})
        have.add(k)
        added += 1

    out = T.serialize(m1)
    open(OUT, "wb").write(out)

    # -------- verify --------
    chk = T.parse(out)
    assert chk["structural"], "output must parse structurally"
    assert T.serialize(chk) == out, "round-trip mismatch"
    assert chk["file_len"] == len(out)

    def all_nodes(m):
        acc = []

        def rec(n):
            acc.append(n)
            b = n.get("body") or {}
            for k in ("node1", "node2"):
                if b.get(k):
                    rec(b[k])
            for nd in b.get("list_nodes") or []:
                rec(nd)
            for nd in b.get("nodes") or []:
                rec(nd)
        rec(m["payload"]["root"])
        for s in m["payload"]["sections"]:
            rec(s)
        return acc

    nodes = all_nodes(chk)
    ids = [n["a"] for n in nodes]
    assert len(set(ids)) == len(set(ids)), "node ids"
    t = chk["strings_raw"]
    bad = []

    def chk_node(n):
        for v in (n["s1"], n["s2"]):
            if v >= len(t):
                bad.append(v)
        b = n.get("body") or {}
        for k in STR_FIELDS:
            v = b.get(k)
            if isinstance(v, int) and v >= len(t):
                bad.append(v)
        for c in n.get("children") or []:
            if c["str_idx"] >= len(t):
                bad.append(c["str_idx"])
            for a, bb in c["pairs"]:
                if a >= len(t) or bb >= len(t):
                    bad.append((a, bb))
        for k in ("node1", "node2"):
            if b.get(k):
                chk_node(b[k])
        for nd in b.get("list_nodes") or []:
            chk_node(nd)
        for nd in b.get("nodes") or []:
            chk_node(nd)
    chk_node(chk["payload"]["root"])
    for s in chk["payload"]["sections"]:
        chk_node(s)
    assert not bad, "string offsets out of range: %r" % bad[:5]

    labels = []
    for c in root1["children"]:
        labels.append(T.string_at(chk, c["str_idx"]))
    print("OUT", OUT, len(out), "bytes")
    print("rows:", len(merged_rows), "node count:", len(nodes), "actions:", len(chk["payload"]["actions"]), "(added %d)" % added)
    print("verify: structural OK, round-trip OK, offsets OK, ids unique OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
