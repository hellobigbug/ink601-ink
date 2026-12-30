# 官方固件 UI 改造 — 最终部署与回滚手册（2026-12-12）

适用：BC-601 官方固件 v2.4.1（ZH_CN），CH340 COM8 @1,000,000。

## 一、最终部署状态（已验证）

| 内部路径 | 大小 | 说明 |
|---|---|---|
| `/dyn/dynamic_app/app/main/external/epdui/zh_cn/settings.epui` | 9,749 | 设置单页 10 行 + 顶部“快捷面板”行 |
| `/dyn/dynamic_app/app/main/external/epdui/zh_cn/quick_panel.epui` | 4,337 | 快捷面板 |
| `/dyn/dynamic_app/app/main/external/epdui/zh_cn/toolbar.epui` | 1,884 | 原厂（状态栏入口不可用，已回退） |
| `/dyn/dynamic_app/app/installer/main.so` | 543,180 | 字体补丁版，MD5 `7cf264e22cf1d93533afbb0966fafb57` |
| `/fonts/_tiny55_full.ttf` | 8,479,864 | 已从 `/sd0/tiny55_orig.ttf` 恢复 |

备份（TF 卡）：`/sd0/bak_ui/` — 原 settings 7,590、原 toolbar 1,884、原 main.so 543,180、原前光页 2,974。

## 二、部署前置

PC→设备没有二进制通道（`cat` 遇 NUL 停、`echo` 只写文本、无 md5/rz/sz、无 USB MSD）。
需人把文件拷到 TF 卡 `/sd0/ui_build/`（设备 USB 数据口以 MSD 暴露 TF 卡，或读卡器），然后：

```
python deploy_msh.py backup
python deploy_msh.py install     # 从 /sd0/ui_build 拷入内部，.new 中转 + 大小校验 + 重启
python deploy_msh.py verify
```

回滚：

```
python deploy_msh.py rollback    # 从 /sd0/bak_ui 恢复 settings/toolbar/main.so，删除 quick_panel，重启
```

手工兜底（msh）：

```
cd /dyn/dynamic_app/app/main/external/epdui/zh_cn
cp /sd0/bak_ui/settings.epui settings.epui
cp /sd0/bak_ui/toolbar.epui toolbar.epui
rm quick_panel.epui
cd /dyn/dynamic_app/app/installer
cp /sd0/bak_ui/main.so main.so
reboot
```

## 三、上机验证清单

1. **设置单页**：设置页应显示 10 行（无 1/2、2/2 翻页箭头），首行为“快捷面板”。
2. **快捷面板**：设置 → 快捷面板 → 前光冷/暖、亮度 −/+、蓝牙开/关、全刷/设置/重启/关机/返回。
3. **存储管理**：设置 → 存储管理 → 原存储页。
4. **自定义字体**：阅读设置 → 字体 → 第三项 → 文件浏览器默认 `/sd0/fonts/` → 选小字体（如 `PingFang.ttf`）→ 返回正文立即变化；重启后仍生效。
5. **默认字体**：确认 `/fonts/_tiny55_full.ttf` 非 0 字节（否则切字体会空指针崩溃）。

## 四、已知限制

1. **状态栏点击呼出不可用**：本固件工具栏点击路径把 `cp pid` 当“启动动态应用”（报“应用未安装”）或切页不构建（白屏）。可靠入口是 EPUI 页面行点击；状态栏手势需改工具栏点击分发。
2. **冷暖不能混合**：官方 `bl_apply` 单通道点亮。硬件（LM3630A 0x03/0x04）支持独立，需改 ER_IROM1 前光驱动 + 动作，属固件级补丁（刷机需人工按键配合）。
3. **大字体**：运行时主堆仅剩 130–160 KB，约 1.5 MB 内可用；更大字体请用 fonttools 子集化。
4. **EPUI 无 slider**：面板用模式按钮 + ±2 步进 + 进度条，与官方前光页一致。
