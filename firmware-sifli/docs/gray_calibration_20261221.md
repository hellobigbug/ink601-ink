# 照片灰阶标定套件（2026-12-21）

## 背景与诊断

相册照片出现明显色调分离（硬色带）。逐级测量相册照片发现面板只能分辨约 7 到 8 级，亮端挤在一起（160/170/173，间距 3），暗端间距大到 35。官方固件用同一套 16×16 灰阶转移矩阵波形，字体走 A2 硬量化。结论是面板灰阶响应不均匀，抖动算法本身在均匀级上输出柔和。修复方向是把亮度到 nibble 的映射按实测面板响应标定。

## 关键仿真结论

用非均匀面板模型对水平渐变做 FS 抖动仿真，比较三种做法相对理想伽马曲线的偏差。

| 做法 | 平均偏差 | 最大偏差 |
| --- | --- | --- |
| 仅改选择表 s_sel（反馈不动） | 37.8 | 60.7 |
| 输入预 warp | 12.8 | 38.8 |
| 感知域抖动 + 实测亮度反馈（采用） | 1.1 | 6.8 |

仅改选择表会被误差扩散反馈抵消，几乎无效。采用的做法在感知域（s_gamma）里抖动，用实测 16 级亮度做误差反馈，输出仍经 s_inv 走渲染器伽马，保证落到目标 nibble。默认路径逐位不变，标定默认关闭、可逆。

## 到手测试流程

1. 刷机后串口运行 graydiag。屏幕上方画 16 个精确 nibble 色块（顶部 0 黑到底部 15 白），右侧白底黑字标 00 到 15，底部一条 Bayer 抖动渐变。
   诊断图会留在屏上（ui_freeze=1），拍完照运行 uifreeze 0 恢复界面，无需重启。
2. 拍照，逐级量出实际亮度（0 到 255）。用取色工具读每个色块中心像素值即可。
3. 把 16 个亮度交给生成器。

   python firmware-sifli/tools/gen_gray_cal.py --meas b0,b1,...,b15 -o gray.cal --preview preview.png

   脚本输出 20 字节文件（'GC16' 加 16 字节亮度），打印级间距与仿真前后对比指标，并可选生成预览图（上方为默认抖动，下方为标定后）。亮度也可按百分比给出，加 --scale 100。
4. 把 gray.cal 拷到设备 /gray.cal（可用 putfile 或蓝牙传文件），串口运行 graycal load。
5. 打开相册照片对比。满意则保留，不满意运行 graycal reset 恢复默认。

## 串口命令

| 命令 | 作用 |
| --- | --- |
| graydiag | 16 级标定色块加抖动渐变诊断图 |
| uifreeze 0/1 | 恢复/暂停界面重绘（解除 graydiag 与 grayramp 的留屏） |
| graycal load [path] | 载入实测标定（默认 /gray.cal） |
| graycal reset | 恢复默认抖动 |
| photogamma <exp> | 免测量试验，用幂曲线合成 16 级亮度假设 |
| photogamma reset | 恢复默认 |
| wavecal load [path] | 实验，载入自定义 32×256 灰阶差分波形 |
| wavecal reset | 恢复官方波形 |

photogamma 的 exp 等于 1 近似均匀，小于 1 亮端挤（与本机面板类似），大于 1 暗端挤。它合成一条假设曲线供快速试方向，精确标定仍以 graycal 实测为准。

## 文件格式

gray.cal 共 20 字节。前 4 字节 'GC16'，后 16 字节是 nibble 0 到 15 的实测亮度（0 到 255，单调递增）。设备端校验魔数与长度，并强制单调。

wave.cal 共 8196 字节。前 4 字节 'WC32'，后 8192 字节是 32 帧乘 256 项的极性（每字节 0/1/2，fill_lut 时左移 3 位）。设备端校验魔数、长度与取值范围。

## 波形实验安全说明

wavecal 直接覆盖灰阶差分波形，错误表可能加重残影甚至损伤面板。默认关闭，只影响灰阶差分刷新，不动全刷与纯黑白快翻。务必先用 graydiag 与 ghosttest 在真机光学验收，确认无异常再用于日常。reset 立即恢复官方表。

## 涉及文件

- firmware-sifli/src/ui/page_album.cpp（PhotoDither 标定路径，photogamma 与 graycal 命令）
- firmware-sifli/src/ui/ui_core.cpp（graydiag 诊断图）
- firmware-sifli/src/boards/display_dbi/epd_configs_opm060d.c（wavecal 波形实验）
- firmware-sifli/tools/gen_gray_cal.py（标定文件生成器，仅依赖标准库）

