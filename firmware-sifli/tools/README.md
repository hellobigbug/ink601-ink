# 波形 XLSX 转 C 数组工具

本目录提供把墨水屏波形表（xlsx）转换为 C 数组的工具脚本：

- `waveform_xlsx_to_c.py`：xlsx → C 数组（通用转换）
- `gen_wave_tables.py`：从官方 CSV 波形生成 14 温区 × 32 帧表（生成 `src/boards/display_dbi/epd_wave_tables_32.h`）

> 输入用的厂商波形表格/CSV 属于厂商资料，不随本仓库分发。请使用你自有设备配套的波形文件；
> 把目录通过环境变量 `EPD_WAVE_CSV_DIR` 传给 `gen_wave_tables.py`（默认读脚本同级的 `waveform_csv/`）。

## 1. 依赖环境

- Python 3
- `openpyxl`（仅 `waveform_xlsx_to_c.py` 需要）

```powershell
py -3 -m pip install openpyxl
```

## 2. waveform_xlsx_to_c.py 用法

```powershell
py -3 waveform_xlsx_to_c.py <波形.xlsx> -o <输出.c>
```

常用参数：

- `--sheet`：工作表名，默认第一张
- `--prefix`：生成数组名前缀
- `--value-map`：数值映射，默认 `-15:2,0:0,15:1`
- `--start-row`：第一个温区起始行，默认 2
- `--frame-count`：每温区帧数，默认 45

转换规则：索引 `index = old_gray * 16 + new_gray`，每帧固定 256 字节。

## 3. 建议流程

1. 生成到临时文件后与目标驱动文件做 diff 校验；
2. 确认无误再拷贝到正式驱动源文件。