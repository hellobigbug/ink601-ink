# 官方固件 UI（EPUI）逆向与改造工具

本目录工具用于 BC-601 官方固件 v2.4.1：

- `epui_tlv.py` — EPUI 容器/TLV 解析与序列化；`python epui_tlv.py --verify-all <目录>`，对官方 95 个页面逐字节往返一致。
- `epui_format.md` — 格式字段表、原语、type 分派、反汇编地址。
- `build_merged_settings.py` — `settings.epui` + `settings_page_2.epui` 合并为一页。
- `build_settings_panel_row.py` — 在合并页顶部加“快捷面板”行（`cp pid=quick_panel`）。
- `build_quick_panel.py` — 以官方前光页为模板生成快捷面板页。
- `build_toolbar.py` — 工具栏状态组加入口（**该路径在本固件不可用**，保留作研究）。
- `deploy_msh.py` — 经 msh（CH340 COM8 @1M）备份/安装/回滚/校验。
- `fat16_extract.py` — 无依赖 FAT16 只读提取器（`--find` 校验大小）。
- `RUNBOOK.md` — 上机验证与回滚清单。

## 前置路径

脚本顶部常量是本机分析目录（例如 `D:\code\刷机工具及固件\analysis\filesystem\...`、
`D:\code\_epui_build\out`）。使用前按实际目录修改：

- `SRC`：官方清洁文件系统 dump 中的源文件（MAIN.SO / 官方页面）；
- `OUT`：输出目录；
- 设备端路径：`/dyn/dynamic_app/app/main/external/epdui/<locale>/`、`/dyn/dynamic_app/app/installer/`、
  TF 卡暂存 `/sd0/ui_build/`、备份 `/sd0/bak_ui/`。

## 关键事实

- 页面 id = 文件名；页面名必须放在字符串表第 0 项（`name_idx=0`）。
- 页面切换：**页面行点击**路径可靠；工具栏/状态栏点击路径在本固件会把 `cp pid` 当“启动动态应用”（报“应用未安装”或白屏），勿用。
- 官方 EPUI 无 slider/bar/switch；圆角来自样式 `rd`。
- 官方固件二进制（MAIN.SO/ER_IROM1.bin/页面资源）不入库。
