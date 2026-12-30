# -*- coding: utf-8 -*-
"""Add a top '快捷面板' row (cp pid=quick_panel) to the merged settings page."""
import sys, copy
sys.path.insert(0, r"D:\code")
import _epui_tlv as T

SRC = r"D:\code\_epui_build\out\settings.epui"       # merged, 9476
OUT = r"D:\code\_epui_build\out\settings_final.epui"


def add_str(t, s):
    o = t.find(s.encode() + b"\0")
    if o >= 0:
        return o
    o = len(t)
    t.extend(s.encode() + b"\0")
    return o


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
    m = T.parse(open(SRC, "rb").read())
    assert m["structural"]
    p = m["payload"]
    table = bytearray(m["strings_raw"])
    qp = add_str(table, "quick_panel")
    label = add_str(table, "快捷面板")

    rows = p["root"]["body"]["nodes"]
    # row 5 is the storage row: container(type41) -> [label(type11), type33(cp pid=storage)]
    row = copy.deepcopy(rows[5])
    renumber(row, 0x2000)

    # label text
    nodes = row["body"]["nodes"]
    lab = nodes[0]
    assert lab["type"] == 11
    lab["body"]["str"] = label

    # action cp pid=quick_panel (find the cp child entry)
    hit = 0
    for c in row["children"] if row.get("children") else []:
        pass
    def fix(n):
        nonlocal hit
        for c in n.get("children") or []:
            if T.string_at(m, c["str_idx"]) == "cp":
                newp = []
                for a, b in c["pairs"]:
                    if T.string_at(m, a) == "pid" and T.string_at(m, b) == "settings_storage_mng":
                        newp.append((a, qp)); hit += 1
                    else:
                        newp.append((a, b))
                c["pairs"] = newp
        b = n.get("body") or {}
        for k in ("node1", "node2"):
            if b.get(k):
                fix(b[k])
        for nd in b.get("list_nodes") or []:
            fix(nd)
        for nd in b.get("nodes") or []:
            fix(nd)
    fix(row)
    assert hit == 1, hit

    rows.insert(0, row)
    p["root"]["body"]["nodes"] = rows
    p["root"]["body"]["node_count"] = len(rows)
    m["strings_raw"] = bytes(table)

    out = T.serialize(m)
    open(OUT, "wb").write(out)
    chk = T.parse(out)
    assert chk["structural"] and T.serialize(chk) == out
    print("OUT", OUT, len(out), "rows", len(chk["payload"]["root"]["body"]["nodes"]))
    # print top labels
    for i, r in enumerate(chk["payload"]["root"]["body"]["nodes"][:3]):
        labs = []
        for n in r["body"]["nodes"]:
            b = n.get("body") or {}
            if isinstance(b.get("str"), int):
                labs.append(T.string_at(chk, b["str"]))
        print(" row", i, labs)


if __name__ == "__main__":
    main()
