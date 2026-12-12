# OBOOK bc_601 官方固件与恢复方式

本目录保存 **官方出厂固件（NAND 整包）** 及可复现的恢复（刷回官方）流程。
用于把设备从自研固件 / 变砖状态恢复到官方系统。

> ⚠️ 恢复官方固件会**覆盖整片 NAND**：自研固件、/progress.cfg、书签、设置、
> TF 卡之外的所有用户数据都会被清除。执行前请确认。

---

## 目录内容

```
official-firmware/
├─ images/                     # 官方整包镜像（按地址烧录）
│  ├─ ftab.bin                 # 分区表           @0x62000000
│  ├─ ftab_b.bin               # 分区表备份       @0x62020000
│  ├─ bootloader.bin           # 二级引导         @0x62060000
│  ├─ ER_IROM1.bin             # 主程序镜像       @0x62100000
│  ├─ sys.bin                  # 系统资源         @0x62080000
│  ├─ root.bin                 # 根文件系统       @0x62940000
│  ├─ dyn.bin                  # 动态应用/书城     @0x64E60000
│  ├─ epdui.bin                # UI 宿主镜像      @0x69000000
│  ├─ nvm.bin                  # NVM 配置         @0x69A00000
│  ├─ .version / .product      # 官方版本标识
│  └─ downfile.ini             # 官方打包配置（参考）
└─ restore/
   ├─ restore_official.ps1     # 一键恢复脚本（推荐）
   ├─ ImgDownUart.exe          # 串口烧录工具 v3.8
   ├─ ram_patch_52X_NAND.bin   # RAM 下载桩
   ├─ sig_pub.der              # 签名公钥
   ├─ ImgBurnList_官方整包.txt # 工具清单（原始绝对路径版本，供参考）
   └─ 救砖方案_v0.1.md         # 早期救砖分析记录
```

单文件均小于 GitHub 100 MB 限制，无需 Git LFS。

---

## 恢复步骤（Windows + 磁铁 CH340 数据线）

1. **连接设备**：用磁铁适配器（CH340）连接设备与电脑；确保设备处于
   **下载模式**（霍尔 PA44 触发，或在上电窗口内），工具能执行
   `EnterDebugMode`。
2. **确认用户数据可清空**（见顶部警告）。
3. 在 PowerShell 中执行：

   ```powershell
   cd <repo>\official-firmware\restore
   powershell -ExecutionPolicy Bypass -File .\restore_official.ps1
   ```

   脚本会：
   - 自动按 VID_1A86 找 CH340 串口（也可手动指定 `-Port COM9`）；
   - 生成临时烧录清单（相对路径、GBK 编码）；
   - 以 `1000000` 波特率、`SF32LB52X_NAND` 设备执行整包烧录 + 校验；
   - 检查日志内的 `FINAL_PASS` 并给出结果。

4. 看到 `RESTORE PASS` 后拔掉磁铁线，设备自动重启进入官方系统。
   首次开机较慢（会重建用户分区），请耐心等待。

### 手动方式（等价命令）

若脚本不可用，可自行生成清单并执行：

```
ImgDownUart.exe --func 0 --port COM9 --baund 1000000 --loadram 1 --postact 1 ^
  --device SF32LB52X_NAND --file <list.txt> --verify --log <log.txt>
```

清单格式见 `restore/ImgBurnList_官方整包.txt`，把 `FILE*` 路径改成本目录
`images/` 下的实际路径即可；`RAM_PATCH` / `SIG_PUB` 指向 `restore/` 内文件。

### 烧录地址表（与官方打包一致）

| 文件 | 地址 |
|---|---|
| ftab.bin | 0x62000000 |
| ftab_b.bin | 0x62020000 |
| bootloader.bin | 0x62060000 |
| sys.bin | 0x62080000 |
| ER_IROM1.bin | 0x62100000 |
| root.bin | 0x62940000 |
| dyn.bin | 0x64E60000 |
| epdui.bin | 0x69000000 |
| nvm.bin | 0x69A00000 |

---

## 常见问题

- **工具返回 0 但失败**：ImgDownUart 失败也返回 0，必须以日志里的
  `FINAL_PASS` / `FINAL_FAIL` 为准（脚本已处理）。
- **COM 口权限错误 / 设备不响应**：CH340 可能卡死。拔插磁铁线，或在设备管理器
  禁用→启用 CH340；仍不行时对设备做一次长按电源硬复位（约 20 秒）再试。
- **写入中途失败**：重新进入下载模式后重跑脚本即可，整包流程可重复。
- **想刷回自研固件**：见仓库根目录 `release/` 与 `firmware-sifli/project/`
  下的烧录脚本与清单（与官方整包互不影响）。

---

## 说明

本目录只存放用于**恢复用户自有设备**的官方整包镜像与烧录工具。
官方固件版权归原厂所有，请勿用于再分发或其他用途。
