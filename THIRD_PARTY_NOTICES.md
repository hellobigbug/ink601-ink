# 第三方组件与许可声明

本项目（除另有声明的目录/文件外）采用根目录 `LICENSE` 中的 MIT License。
以下组件随仓库分发或由构建过程使用，其版权与许可归各自作者所有：

| 组件 | 位置 | 许可 | 说明 |
|---|---|---|---|
| epdiy-epub（EPD_Reader） | `firmware-sifli/` | MIT | Copyright (c) 2021 Chris Greening；见 `firmware-sifli/LICENSE`。本项目在其基础上做了 BC-601 板级适配与大量改造 |
| epdiy | `firmware-sifli/lib/epdiy/` | MIT | 见 `firmware-sifli/lib/epdiy/LICENSE` |
| miniz 2.2.0 | `firmware-sifli/lib/miniz-2.2.0/` | MIT | 见该目录 `LICENSE` |
| PNGdec | `firmware-sifli/lib/png/PNGdec/` | MIT | 见该目录 `LICENSE` |
| LZ4 | `firmware-sifli/lib/lz4/` | BSD 2-Clause | Copyright (C) 2011-present Yann Collet |
| TJpgDec (tjpgd3) | `firmware-sifli/lib/tjpgd3/` | 见目录内说明 | 作者 ChaN（FatFs 相关） |
| RubbishHtmlParser | `firmware-sifli/lib/Epub/` | 见源码头部 | 上游 epdiy-epub 自带 |
| stb_truetype | `firmware-sifli/src/book2/stb_truetype.h` | Public Domain / MIT | 单头文件库 |
| 思源宋体 Source Han Serif（子集） | `firmware-sifli/font/SourceHanSerifCN-*` | SIL OFL 1.1 | Copyright 2017-2022 Adobe；见 `SourceHanSerifCN-LICENSE.txt` |
| 思源黑体 Source Han Sans | `firmware-sifli/font/SourceHanSansCN-Regular.ttf` | SIL OFL 1.1 | Copyright 2017-2022 Adobe；见 `SourceHanSansCN-LICENSE.txt` |
| DroidSansFallback | `firmware-sifli/font/DroidSansFallback.ttf` | Apache 2.0 | 见 `DroidSansFallback_NOTICE` |
| Source Sans Pro | `firmware-sifli/scripts/SourceSansPro-*.ttf` | SIL OFL 1.1 | 构建/调试脚本用字体 |
| SiFli SDK 补丁 | `firmware-sifli/sdk-patches/` | 以 SiFli SDK 许可为准 | 需自行准备 SiFli SDK 并打补丁 |

## 厂商运行时素材（不在本项目 MIT 许可范围内）

以下文件属于 SiFli / 屏幕厂商提供的运行时素材，随固件运行所必需，但**不适用本项目的 MIT 许可**；
对外再分发前请确认你拥有对应授权：

- `firmware-sifli/waveform/epd_waveform.bin`
- `firmware-sifli/waveform/libepd_waveform_bin_reader_gcc.a`、`epd_waveform_bin_reader_rvds.lib`
- `firmware-sifli/src/lcpu_img_official.c`（官方 LCPU 镜像，用于恢复经典蓝牙功能）

官方固件整包、厂商烧录工具（`official-firmware/`）版权归原厂所有，随仓库提供仅用于恢复用户自有设备，不适用本项目的 MIT 许可，**请勿再分发或用于其他用途**。厂商波形 xlsx/CSV 以及官方固件的逆向工具（`tools/official_ui/`）**不随仓库分发**。