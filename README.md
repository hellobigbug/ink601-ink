# INK601「墨芯」—— BC-601 自研墨水屏固件

面向 **OBOOK bc_601**（SiFli SF32LB52X 双核 Cortex-M33 / YZC085 758×1024 16 灰阶 / 128 MB SPI NAND）
的自研墨水屏阅读器固件：可编译烧录的源码工程 + 设计文档 + 原厂固件恢复包。

设计基线是 BC-601 原厂固件 v2.4.1 的全量静态逆向。
逆向成果只提供**不可改的硬件事实**与**必须规避的缺陷清单**，不复用其代码。

---

## 目录

```
ink601/
├── docs/                     设计文档（ADRs、架构、显示/排版/服务/UI/数据格式、移植排障记录、用户说明书）
├── firmware-sifli/           自研固件实机工程（scons + SiFli SDK，BC-601 板级适配，可编译烧录）
├── official-firmware/        官方固件 NAND 整包与一键恢复脚本/工具（刷回原厂用）
├── release/                  最新可刷写自研固件（main.bin / bootloader.bin / ftab.bin）与构建刷写说明
└── tools/official_ui/        官方固件 UI 改造工具与协议说明
```

---

## 五个核心设计决定

| # | 决定 | 解决原厂的什么问题 |
|---|---|---|
| 1 | **全链路 A4 / 16 灰** | 原厂字形 A2（4 灰）强映射到 16 灰面板，边缘只剩 3 个过渡级 → 字缘毛刺 |
| 2 | **分区残影预算**取代「每 40 页全刷」 | 纯文字翻页时残影远未到需要全刷（浪费一次黑闪）；图片/局部高亮 40 页又不够 |
| 3 | **单层字形缓存 + 一致性封装** | 原厂三层缓存里 GPU persist 层无 dcache clean、无代际校验、无锁 → 残字闪烁（雪花） |
| 4 | **OTA 不碰用户数据**（A/B 双槽 + 系统/用户分区分离） | 原厂 OTA 整分区重写 `root` 与 `nvm`，升级失败即丢书丢进度 |
| 5 | **静态应用表**取代 `.so` 动态加载 | 原厂动态应用同地址空间、无签名、3 处「缺失放行」后门 |

---

## 快速开始

### 编译自研固件

```powershell
.\build.ps1
```

`build.ps1` 调用 scons 编译 BC-601 工程，并把最新的
`main.bin` / `ftab.bin` / `bootloader.bin` 同步到 `release\`。
需要 SiFli SDK、`arm-none-eabi-gcc 14.2.1` 与 Python 包 `jinja2`、`rich`。
手动构建见 `release/BUILD.md` 与 `firmware-sifli/README.md`。

### 刷写自研固件

```powershell
.\firmware-sifli\flash.ps1 -Port COM8
```

### 恢复原厂固件

原厂整包镜像在 `official-firmware/images/`，恢复流程与烧录地址见
`official-firmware/README.md`。也可以使用 `firmware-sifli/restore-factory.ps1`：

```powershell
.\firmware-sifli\restore-factory.ps1 -Port COM8
```

> 恢复官方固件会覆盖整片 NAND，自研固件与用户数据都会被清除。

---

## 当前状态

| 交付物 | 状态 |
|---|---|
| 自研固件源码 | `firmware-sifli/`：BC-601 实机工程，scons 构建通过 |
| 最新固件产物 | `release/`：随最近提交同步更新 |
| 原厂恢复包 | `official-firmware/`：官方 NAND 整包 + 恢复脚本/工具 + 说明 |
| 设计文档 | `docs/`：架构、显示/排版、数据格式、UI 规范、移植排障与恢复记录 |
| 官方固件改造工具 | `tools/official_ui/`：EPUI 打包/注入工具与说明 |

---

## 与逆向资料的关系

- 硬件参数（引脚、寄存器、时序、101 项放电曲线、波形 bin 结构、禁则掩码）全部来自逆向证据，
  文档中标注了原厂函数名或地址，可回查。
- 原厂的安全缺陷（伪熵源、DFU 假公钥、finsh 无认证、动态应用零隔离、OTA 明文且无签名）
  在 `docs/06_安全与OTA.md` 中逐条给出本设计的对应措施。
- 自研固件不含任何原厂固件二进制；`official-firmware/` 中的原厂镜像仅用于恢复用户自有设备，
  版权归原厂所有，请勿再分发。
