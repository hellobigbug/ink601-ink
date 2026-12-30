# BC-601 `.epui` 页面二进制格式（逆向结果）

> 逆向对象：`D:\code\_engine\epdui_engine.so`
> md5 `9c73f0d52d8feac23e6a7364c0740be4`，119824 字节，32-bit little-endian ARM (Thumb)。
> 样本：`D:\code\_epui_pages\*.epui` 共 90 页（v3/v6/v7/v8/v9/v10）。
> 解析/序列化器：`D:\code\_epui_tlv.py`（`--verify-all`、`--dump`）。
> 本文所有偏移均为文件内偏移；`.text` 从 `0x9ddc` 到 `0x19558`，`VMA == 文件偏移`。

---

## 1. 容器头（32 字节，小端）

| 偏移 | 宽度 | 字段 | 校验/说明 |
|---:|---:|---|---|
| 0 | 4 | magic `"EPUI"` | `memcmp` @`0xe530` |
| 4 | u16 | version | 1..10（`subs #1; cmp #9` @`0xe542`） |
| 6 | u16 | reserved | 样本恒为 0 |
| 8 | u32 | payload_len | 二进制负载长度 |
| 12 | u32 | str_off | **必须等于 `32 + payload_len`**（@`0xe58a..0xe594`） |
| 16 | u32 | str_len | 字符串表长度 |
| 20 | u8 | ext_a | 非 0 时引擎置全局 flag_a（@`0x1f400`） |
| 21 | u8 | ext_b | 非 0 时引擎置全局 flag_b（@`0x1f3fc`） |
| 22 | 10 | reserved | 逐字节保留 |

校验链（`epdui_init_page_from_packed` @`0xe508`）：
`version∈[1,10]`、`str_off>31`、`str_len+payload_len <= file_len`、`payload_len+32==str_off`。

负载 = `file[32 : 32+payload_len]`，字符串表 = `file[str_off : str_off+str_len]`。

**字符串引用**：所有 `*_str` 字段都是字符串表内的**字节偏移**，不是索引。越界时引擎 `sub_0000d150` 返回空串（@`0xd150`），不报错。

---

## 2. 负载顶层结构

按顺序解析（`epdui_init_page_from_packed` @`0xe5aa..0xea20`）：

```
u8   kind
u8   flag
u32  name_str_idx            ; 不按 4 字节对齐，位于 payload+2
d34e top                     ; “四边”记录（可缺省）
u32  data_count
data_count × {
    u32 name_str_idx
    u8  hasA ; hasA  ? d268 : -
    u8  hasB ; hasB  ? d34e : -
}
u32  list2_count
list2_count × {
    u32 s1 ; u32 s2 ; u8 f1 ; u8 f2 ; u16 n
    n × { u32 a ; u32 b }
}
node root                    ; 见 §4
u32  section_count (<=255)
section_count × node
u32  action_count
action_count × { u32 a ; u32 b }
; 光标必须恰好 == payload_end
```

`d120` 是解析回调（@`0xd120`），不消耗字节；section/action 各调用一次。

例：`main_v3`（payload 68 字节）
```
kind=2 flag=0 name_idx=0
d34e: present=0
data_count=0
list2_count=0
root @+15: type=41, A=1, B=1, s1=5, s2=6, has_extra=0, has_sub=0x29
          children=0; t11 无；body cnt=0
section_count=0
action_count=0
```

---

## 3. 读取原语（字节布局）

所有读取都做“剩余长度”检查；下表“可选”表示首字节为 0 时仅消耗 1 字节。

| 原语 | 地址 | 字节布局 |
|---|---|---|
| `read_u32` | `0xd134` | u32，剩余 ≥4 |
| `d168` | `0xd168` | `u8 tag` + **3 字节原样** + `u32 value` = 8B |
| `d196` | `0xd196` | `u8 tag` + 3B + `u32 v1` + `u32 v2` = 12B |
| `d1d0` | `0xd1d0` | `u8 present`；present? `d168` + `u8 tag` + `u32 str` = 14B |
| `d268` | `0xd268` | `u8 present`；present? `d168` + `u32 str` + `u32 str` + 4×u8 = 21B |
| `d412` | `0xd412` | `u8 present`；present? 4 × (`u8 has` + has?`d168`:0) |
| `d34e` | `0xd34e` | `u8 present`；present? 4×`d1d0` + `u32 value` + `u32 s1` + `u32 s2`（present 时 69B） |

注意：`d268` **自身带 present 字节**；调用方通常还有一个“是否调用”的 flag 字节，两者是不同字节。

---

## 4. 节点（`sub_0000d4a4` @`0xd4a4`）

### 4.1 固定头（16 字节）

| 相对偏移 | 宽度 | 字段 |
|---:|---:|---|
| 0 | u8 | type |
| 1 | u32 | A（**非对齐**，+1 处） |
| 5 | u8 | B |
| 6 | u32 | s1（字符串偏移） |
| 10 | u32 | s2（字符串偏移） |
| 14 | u8 | has_extra |
| 15 | u8 | has_sub |

随后：`has_extra ? d196 : -`；`has_sub ? (d168, d168) : -`。

### 4.2 通用子表（所有 type 都有）

```
u32 child_count
child_count × {
    u32 str_idx
    u16 n
    n × { u32 a ; u32 b }
}
```

### 4.3 页级 gate

若页头 `ext_b != 0`：读 `u8 g`；`g != 0` 时再跳过 2 字节（@`0xd5da..0xd5fa`）。

### 4.4 类型分派

TBH 表 @`0xd606`（条目基址 `0xd60a`，`target = 0xd60a + 2*entry`，`type-11` 为下标）：

| type | 处理地址 | 追加字段 |
|---:|---|---|
| 11 | `0xd742` | 见 §4.5 |
| 12 | `0xd97c` | `u32 str`；v>5: `u8 f` + (f?`u32 str2`) |
| 13/17-20/23-30/34-40 | `0xde1c` | 无 |
| 14 | `0xd9de` | `u32 v` + `u32 str` + `u8 b0` + `u8 b1` + (b1?`d168`)；v>5: `u8 f`+(f?`u32`) |
| 15 | `0xda92` | `d196,d196` + `u8,u8` + `u32 str` + `u8,u8` + (第2个?`d168`)；v>5: `u8 f`+(f?`u32`) |
| 16 | `0xdb7e` | `d196,d168` + `u8 has`+(has?`d168`) + `u8` + `u32` + `u32` + `u32` + `u8`；v>5: `u8 f`+(f?`u32`) |
| 21/22 | `0xdc88` | `u32 str`；v>5: `u8 f`+(f?`u32`) |
| 31 | `0xdce6` | `u32,u32,u32` + `u8` + `u16`；v>5: `u8 f`+(f?`u32`) |
| 32 | `0xddae` | 仅 v>9：`u8 has`+(has?`d34e`)；v>5: `u8 f`+(f?`u32`) |
| 33 | `0xde22` | `u32,u32,u32` + `u8` + (ext_a?`u8`)；v>8: `u8 f`+(f?`d34e`) |
| 41 | `0xdf04` | 见 §4.6 |
| 42 | `0xe198` | 见 §4.7 |

v 为页头 `version`。

### 4.5 type 11（文本/字体节点）

```
u8 b0 ; u8 b1
u32 str
u8 b2 ; u8 b3
if v<=2: 可选 4 字节 float（启发式，0.25..200，见 @0xd810）
else:    u32 v4
if b3:   d268
```

之后（**v3 样本与固件引擎存在差异，已按 90 页数据校准**）：

* v>5：固定读 `u8 has20` +(has20?`d412`) + `u8 f24` + `u8 has_str` +(has_str?`u32`)；v>7 再 `u8 f32` +(f32?`d34e`)。
* v==3：`has20(+d412)`、`f24`、`has_str(+u32)` 三段**逐段可选**。解析器对每种组合做非破坏性试解析，取“恰好落在下一个合法节点类型/结尾”的组合；歧义处由页级有界回溯选择（见 `_T11_OPTIONS`/`_choose_t11_shape`）。
* v<=2：读完 float 后到 `d268` 即结束（@`0xd868 -> 0xd8f0`）。
* v4/v5 样本未出现，按 v3 规则处理。

### 4.6 type 41（容器/布局节点）

```
u8 b0 ; u8 b1 ; u8 b2 ; u8 b3
if b3: d412
u8 has_side ; has_side ? d34e : -
if ext_a: u8 f12
if v>5: u8 f ; f ? u32 str20 : -
u32 node_count (<=255)
node_count × node        ; 递归 d4a4
```

### 4.7 type 42

```
u8 has_set ; has_set ? d412 : -
u32 str1 ; u32 str2 ; u32 str3
u32 list_count (<=255)
list_count × { u32 str ; node }      ; 字符串与节点交错
u8 has_node1 ; has_node1 ? node : -
u8 has_node2 ; has_node2 ? node : -
if v>6: u8 b36 ; u8 b37 ; (v==7 ? b38=b39=1 : (u8 b38,u8 b39))
else if has_node1==0 and has_node2==0: u8 b36 ; u8 b37   ; 数据校准
if v>5: u8 f ; f ? u32 str4 : -
```

> 注：`b36/b37` 的 v<=6 条件来自样本数据（appcenter/settings_lang_pick v3 两个 node 均缺省时存在），
> 与固件引擎 `e2ec..e3ac` 的 version>6 分支不完全一致。

---

## 5. 反汇编关键地址

| 符号/函数 | 地址 |
|---|---|
| `epdui_init_page_from_packed` | `0xe508` |
| 页面头校验/字段读取 | `0xe530..0xe5c0` |
| 顶层 data/list2/root 循环 | `0xe5e4..0xe980` |
| 节点解析 `sub_0000d4a4` | `0xd4a4` |
| `read_u32` | `0xd134` |
| 字符串解析（偏移→strdup） | `0xd150` |
| `d168` / `d196` / `d1d0` / `d268` / `d34e` / `d412` | `0xd168` / `0xd196` / `0xd1d0` / `0xd268` / `0xd34e` / `0xd412` |
| 节点固定头读取 | `0xd4e6..0xd556` |
| 通用子表 | `0xd59c..0xd736` |
| gate | `0xd5da..0xd5fa` |
| 类型分派 TBH | `0xd606` |
| type11 / 12 / 14 / 15 / 16 | `0xd742` / `0xd97c` / `0xd9de` / `0xda92` / `0xdb7e` |
| type21/22 / 31 / 32 / 33 | `0xdc88` / `0xdce6` / `0xddae` / `0xde22` |
| type41 / 42 | `0xdf04` / `0xe198` |
| section 列表 / action 列表 | `0xe904` / `0xe978` |
| 页级全局：version/flag_a/flag_b | `0x1f404` / `0x1f400` / `0x1f3fc` |

---

## 6. 引擎提取说明

`dyn.bin`（dhara 镜像）中引擎位于 `0x230800`，文件数据之间夹有 3 个 0x800 字节的 dhara 元数据块
（`0x237800`、`0x23f800`、`0x247800`，均以 `"Dha:"` 开头）。按“读取 0x800 后跳过 0x800”重建得到
119824 字节，md5 `9c73f0d52d8feac23e6a7364c0740be4`，与 `analysis/filesystem/.../epdui_engine.so` 完全一致。

---

## 7. 验证结果

`python -I D:\code\_epui_tlv.py --verify-all D:\code\_epui_pages`

* 90/90 页面 `parse -> serialize` **逐字节一致**。
* 87 页完整结构化解析。
* 3 页走“显式不透明回退”（`structural=False`，payload 原样保存后重放，仍逐字节一致）：
  1. `reader_settings_v3_e10455cd.epui` — 页级 section_count 落在 >255 的位置；
  2. 文件名为 0xFF 的 v10 页（`reader_settings_v10` 系列之一）— payload 尾部为 0xFF 垃圾，type33 字段越界；
  3. 文件名为 0xFF 的 v6 页 — payload 含 225 个 0xFF，type11 末字段缺 1 字节。

后两者的字符串表整体为 0xFF，判断为提取/素材损坏，而非正常固件页面。前者的 payload 无大面积损坏，
但仍符合不了当前引擎的顶层 section 约定，属于未完全破解的格式变体。
