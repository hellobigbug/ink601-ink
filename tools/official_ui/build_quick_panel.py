# -*- coding: utf-8 -*-
"""Build quick_panel.epui (v10) by cloning verified rows from settings_lcd_light.

Rows:
  1. 前光 : 冷 / 暖 mode buttons      (official clone, front_light_mode 0/1)
  2. 亮度 : - [{{cur_lcd_light_level}}] +   (official clone, lcdlight -2/+2)
  3. 蓝牙 : 开 / 关                   (clone of the mode row, bluetooth 1/0)
  4. 快捷 : 全刷 / 设置 / 重启 / 关机  (clone of the mode row with 4 buttons)

Every cloned action is an action the stock main app already dispatches
(cbc front_light_mode/lcdlight/bluetooth/app + cp pid).
"""
import sys, os, copy
sys.path.insert(0, r"D:\code")
import _epui_tlv as T

BASE = r"D:\code\刷机工具及固件\analysis\filesystem\dyn\dynamic_app\APP\MAIN\EXTERNAL\EPDUI\ZH_CN"
OUT = r"D:\code\_epui_build\out\quick_panel.epui"


def add_str(table, s):
    """Append a NUL-terminated string to the table, return its offset."""
    off = len(table)
    table += s.encode("utf-8") + b"\0"
    return off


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


def renumber(n, base):
    n["a"] = n["a"] + base
    b = n.get("body") or {}
    for k in ("node1", "node2"):
        if b.get(k):
            renumber(b[k], base)
    for nd in b.get("list_nodes") or []:
        renumber(nd, base)
    for nd in b.get("nodes") or []:
        renumber(nd, base)


def set_button(node, label_off, style_off, children):
    """Configure a type-33 button node from ready-made child entries."""
    b = node["body"]
    b["s1"] = label_off
    b["s3"] = style_off
    node["children"] = children
    node["child_count"] = len(children)


def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    src = os.path.join(BASE, "settings_lcd_light.epui")
    m = T.parse(open(src, "rb").read())
    assert m["structural"] and m["version"] == 10
    p = m["payload"]
    root = p["root"]
    table = bytearray(m["strings_raw"])

    # string helpers: reuse existing common strings where possible
    S = {}
    for k in ("cp", "pid", "cbc", "cpd", "t", "v", "p"):
        off = table.find(k.encode() + b"\0")
        S[k] = off if off >= 0 else add_str(table, k)
    S["app"] = add_str(table, "app")
    S["bluetooth"] = add_str(table, "bluetooth")
    S["front_light_mode"] = add_str(table, "front_light_mode")
    S["lcdlight"] = add_str(table, "lcdlight")
    S["full_fresh"] = add_str(table, "full_fresh")
    S["reboot"] = add_str(table, "reboot")
    S["shutdown"] = add_str(table, "shutdown")
    S["settings"] = add_str(table, "settings")
    S["go_back"] = add_str(table, "go_back")
    S["heavy"] = add_str(table, "heavy")
    S["no_border"] = add_str(table, "no_border")
    S["nvm_bt_enabled"] = add_str(table, "nvm_bt_enabled")
    S["nvm_bt_on"] = add_str(table, "nvm_bt_enabled_on_button_style_code")
    S["nvm_bt_off"] = add_str(table, "nvm_bt_enabled_off_button_style_code")
    S["label_bt"] = add_str(table, "蓝牙")
    S["label_on"] = add_str(table, "开")
    S["label_off"] = add_str(table, "关")
    S["label_quick"] = add_str(table, "快捷")
    S["label_full"] = add_str(table, "全刷")
    S["label_set"] = add_str(table, "设置")
    S["label_reboot"] = add_str(table, "重启")
    S["label_shutdown"] = add_str(table, "关机")
    S["label_back"] = add_str(table, "返回")

    rows = root["body"]["nodes"]
    assert len(rows) == 2, len(rows)
    row_mode, row_bright = rows

    def cbc_pairs(t_off, v_off):
        return [{"str_idx": S["cbc"], "n": 2,
                 "pairs": [(S["t"], t_off), (S["v"], v_off)]}]

    def cpd_pairs(key_off, val_off):
        return [{"str_idx": S["cpd"], "n": 2,
                 "pairs": [(S["p"], key_off), (S["v"], val_off)]}]

    def cbc_node(kind, t_off, v_off):
        return {"str_idx": S["cbc"], "n": 2,
                "pairs": [(S["t"], t_off), (S["v"], v_off)]}

    def cp_node(pid_off):
        return {"str_idx": S["cp"], "n": 1, "pairs": [(S["pid"], pid_off)]}

    # ---- row 3: bluetooth (clone the mode row; mode buttons 0/1 -> bt on/off)
    row_bt = copy.deepcopy(row_mode)
    renumber(row_bt, 0x1000)
    nodes_bt = row_bt["body"]["nodes"]
    assert len(nodes_bt) == 3
    nodes_bt[0]["body"]["str"] = S["label_bt"]
    b_on, b_off = nodes_bt[1], nodes_bt[2]
    set_button(b_on, S["label_on"], S["nvm_bt_on"], [
        {"str_idx": S["cpd"], "n": 2, "pairs": [(S["p"], S["nvm_bt_on"]), (S["v"], S["heavy"])]},
        {"str_idx": S["cpd"], "n": 2, "pairs": [(S["p"], S["nvm_bt_off"]), (S["v"], S["no_border"])]},
        {"str_idx": S["cpd"], "n": 2, "pairs": [(S["p"], S["nvm_bt_enabled"]), (S["v"], add_str(table, "1"))]},
        cbc_node("bluetooth", S["bluetooth"], add_str(table, "1")),
    ])
    set_button(b_off, S["label_off"], S["nvm_bt_off"], [
        {"str_idx": S["cpd"], "n": 2, "pairs": [(S["p"], S["nvm_bt_on"]), (S["v"], S["no_border"])]},
        {"str_idx": S["cpd"], "n": 2, "pairs": [(S["p"], S["nvm_bt_off"]), (S["v"], S["heavy"])]},
        {"str_idx": S["cpd"], "n": 2, "pairs": [(S["p"], S["nvm_bt_enabled"]), (S["v"], add_str(table, "0"))]},
        cbc_node("bluetooth", S["bluetooth"], add_str(table, "0")),
    ])

    # ---- row 4: shortcuts (clone the mode row; 4 buttons)
    row_q = copy.deepcopy(row_mode)
    renumber(row_q, 0x2000)
    nodes_q = row_q["body"]["nodes"]
    nodes_q[0]["body"]["str"] = S["label_quick"]
    # two extra buttons cloned from the first
    b3 = copy.deepcopy(nodes_q[1]); renumber(b3, 0x2000)
    b4 = copy.deepcopy(nodes_q[2]); renumber(b4, 0x2000)
    b5 = copy.deepcopy(nodes_q[1]); renumber(b5, 0x3000)
    nodes_q = [nodes_q[0], nodes_q[1], nodes_q[2], b3, b4, b5]
    row_q["body"]["nodes"] = nodes_q
    row_q["body"]["node_count"] = len(nodes_q)
    heavy = S["heavy"]
    set_button(nodes_q[1], S["label_full"], heavy, [
        cbc_node("app", S["app"], S["full_fresh"])])
    set_button(nodes_q[2], S["label_set"], heavy, [cp_node(S["settings"])])
    set_button(b3, S["label_reboot"], heavy, [
        cbc_node("app", S["app"], S["reboot"])])
    set_button(b4, S["label_shutdown"], heavy, [
        cbc_node("app", S["app"], S["shutdown"])])
    set_button(b5, S["label_back"], heavy, [cp_node(S["go_back"])])

    # ---- page name must live in string slot 0 (official convention)
    slot = table.find(bytes([0])) + 1
    name = b"quick_panel" + bytes([0])
    assert len(name) <= slot, (name, slot)
    table[0:slot] = name + bytes([0]) * (slot - len(name))
    p["name_idx"] = 0

    # ---- assemble
    order = [row_mode, row_bright]
    if os.environ.get("SKIP_BT") != "1":
        order.append(row_bt)
    if os.environ.get("SKIP_Q") != "1":
        order.append(row_q)
    root["body"]["nodes"] = order
    root["body"]["node_count"] = len(order)
    # name_idx set above (slot 0)
    m["strings_raw"] = bytes(table)

    # action defaults for the new keys
    for skey, val in ((S["nvm_bt_enabled"], "1"),
                      (S["nvm_bt_on"], "heavy"),
                      (S["nvm_bt_off"], "no_border")):
        p["actions"].append({"a": skey, "b": add_str(table, val)})
    m["strings_raw"] = bytes(table)

    out = T.serialize(m)
    open(OUT, "wb").write(out)

    chk = T.parse(out)
    assert chk["structural"], "output must parse"
    assert T.serialize(chk) == out
    assert T.string_at(chk, chk["payload"]["name_idx"]) == "quick_panel"
    rows_out = chk["payload"]["root"]["body"]["nodes"]
    print("OUT", OUT, len(out), "bytes; rows:", len(rows_out))
    for r in rows_out:
        labels = []
        for n in r["body"]["nodes"]:
            b = n.get("body") or {}
            if isinstance(b.get("str"), int):
                labels.append(T.string_at(chk, b["str"]))
            if isinstance(b.get("s1"), int) and n["type"] == 33:
                labels.append(T.string_at(chk, b["s1"]))
        print("  row:", labels)
    return 0


if __name__ == "__main__":
    sys.exit(main())
