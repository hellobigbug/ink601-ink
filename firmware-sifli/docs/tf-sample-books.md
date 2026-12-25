# 示例书改为 TF 卡读取（2026-12-05）

## 背景

原实现 `project/SConstruct:50` 把仓库里的 `../disk` 目录整个打包成 `fs_root.bin`，
随整包烧录写进**内部 4MB 文件系统分区**（ptab 的 `fs_region`）。
示例 EPUB 因此占用宝贵的内部分区空间，而且每次整包刷写都会把它们重新写回设备。

## 改动

1. `disk/` 目录下的示例书全部移出到仓库根目录 `tf_samples/`：
   - `oebps.epub`（Gutenberg《Jekyll & Hyde》）
   - `no_oebps.epub`（结构测试样书，非公版，仅本地测试）
   - `中文显示测试.epub`（自制中文渲染测试书）
2. `disk/` 目录保留但为空——`FileSystemBuild("../disk", env)` 仍会生成一个空 FAT 镜像，
   烧录后内部分区只含系统 cfg，不再含书。
3. 书架扫描路径不变：`EpubList::load("/")` + `load("/sdcard")`，TF 根目录的书自动上架。

## 使用方式

把 `tf_samples/` 里的书拷到 TF 卡根目录即可：

```bash
# Windows，TF 卡盘符假设为 E:
cp tf_samples/*.epub /e/
```

或用设备的 USB 存储模式（MSC）把 TF 卡暴露给电脑后拖入。

## 收益

- 内部分区释放约 400KB（4MB 中）
- 整包刷写不再清空/重写示例书
- 示例书可随 TF 卡容量扩展，不受 4MB 限制