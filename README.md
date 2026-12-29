# 小米平板 7 Pro 运行 macOS（UniXNU · macOS 27.3）

> 在 **小米平板 7 Pro（`muyu`，SM8635 / 骁龙 8s Gen 3，Adreno 735）** 上直接运行
> 原生 **macOS 27.3（26C5035r）** 的开源移植仓库。

这不是虚拟机或串流：XNU 内核直接运行在平板的硬件上，4 KiB 页、
原生 HID 多点触控屏、电池电量、GPU/Metal 栈和 UFS 根存储全部由本仓库的
设备配置、内核补丁与驱动提供。当前仍是早期移植阶段，**仅供有解锁
Bootloader、能承受设备变砖/丢数据风险的开发者测试**。

- 设备代号：`muyu`（Xiaomi Pad 7 Pro，SM8635 "cliffs"）
- 目标系统：macOS 27.3（26C5035r），XNU `12377.121.6`
- 内核页大小：4 KiB
- 内存：12 GB 机型（当前基线使用 6 GiB 受管窗口，10 GiB / outside 路径测试中）
- 显示：3200×2136，GOP 帧缓冲 + NativeLegacyDisplay
- 触控：Novatek NVT SPI 触摸屏，原生 `IOHIDDevice` TouchScreen

## 当前状态

| 项目 | 状态 | 说明 |
| --- | --- | --- |
| 纯 RAM 启动进桌面 | ✅ 已实测（r52） | `fastboot boot` StageA 镜像，不写任何分区 |
| 原生 HID 多点触控 | ✅ 已实测（r52） | `MuyuTouchScreen`，标准 HID Touch Screen 描述符，支持点击/拖动/双指 |
| 电池百分比 | ✅ 已实测（r52） | ADSP/PMIC 电量上报 |
| GPU / Metal 桌面渲染 | ✅ 已实测（r52） | NativeMetal V2 addon + GopFramebuffer CPU 拷贝扫描输出 |
| 低分辨率切换卡死修复 | 🧪 已构建（r59/r60） | huanmeng 风格缩放/黑边 CPU blit，待真机验证 |
| 12 GB 内存解锁（10 GiB 窗口） | 🧪 已构建（r58/r60） | UEFI 高区 5 段 Static Conventional + excluded 表；`memory-outside=0` 诊断镜像待测 |
| Boot Guard 清除 | 🧪 已构建（r60） | 桌面首个被接受 swap 后清零 UEFI guard 计数，待真机验证 |
| Jetsam/swap 策略 | 🧪 已构建（r60） | 启用 uke `macos-jetsam-swap-policy` 补丁，待真机验证 |
| 持久启动菜单/GPT 分区 | ✅ 已实测（r59 持久链） | `macos_nvram` + `macos_esp` GPT setup、`boot_a`/`vendor_boot_a` v4 镜像已写入真机，纯电源冷启自动进菜单并进系统 |
| Wi-Fi | 🚧 实验性 | WCN7850/Ath12kWifi 驱动已编译接入，尚未完成真机确认 |
| 蓝牙 | ❌ 未支持 | 无 WCN7850 蓝牙 HCI 驱动 |
| 音频输出 | ❌ 未支持 | 尚无音频 HAL/编解码驱动 |
| 深度睡眠 / 动态调频 | ❌ 未支持 | 无 thermal zone、无 DVFS，测试时请注意温度 |
| 外接显示 / 键盘盖 / 手写笔 | ❌ 未支持 | 后续工作 |

> 表中“已实测（r52）”是历史 r52 内核镜像的结果；当前仓库已经包含 r60
> 的显示缩放、Guard 清除与 Jetsam 策略改动，但 **r60 尚未完成真机验证**。
> 做任何写分区操作前请先读完 [`docs/INSTALL.md`](docs/INSTALL.md)。

## 仓库结构

| 路径 | 说明 |
| --- | --- |
| `board.toml` | format 2 设备描述（`muyu`，`os_profile = macos-27.3-26C5035r`） |
| `feeds.toml` / `unixnu.lock` | 依赖 pin：SoC 层与已 vendored 的驱动源码 |
| `configs/muyu_macos_4k_defconfig` | macOS 27.3 4K 页内核配置 |
| `dts/muyu.dts` | 硬件 DTS（CPU、GIC、UFS、内存等） |
| `drivers/` | 设备/板级驱动源码（vendored：GopFramebuffer、Adreno740、AdrenoMetal、AppleKeyStoreState、ArmDTPlatform、ShengUfs、ShengHidInput、ShengNovatekTouch、QcomIris 等） |
| `package/` | 板级 C/C++ 模块（Linux/显示/触控/电池/日志/内存策略等） |
| `patches/xnu-27/` | macOS 27.3 设备层 XNU 补丁序列（`series` 逐项列出） |
| `patches/uefi/` | Mu-Silicium UEFI 与 DarwinBoot 补丁（12 GB 内存映射、14 GiB 窗口上限、GPT setup/guard 源码参考） |
| `patches/framework/` | 当前构建所需的 UniXNU 框架 fork 本地差异补丁 |
| `scripts/` | 板级构建脚本（GOP/开机组件/数据卷/固件等） |
| `scripts/macos/` | macOS 镜像组包脚本：内核/负载/StageA/持久菜单 v4 镜像 |
| `docs/` | 构建、安装、状态与许可文档 |
| `kits/` | 本地 vendored 的 SM8550/SM7675 SoC platform kit |
| `firmware/`、`proprietary-files.txt` | 专有固件清单与校验值（二进制不随仓库分发） |

## 快速开始

- **你要先读**：[`docs/INSTALL.md`](docs/INSTALL.md)（纯 RAM 启动与持久安装流程、
  冷进 FASTBOOT 手法、禁止事项、回滚）
- **从源码构建**：[`docs/BUILD.md`](docs/BUILD.md)（macOS 主机依赖、UniXNU 框架、
  NativeMetal 插件、内核/payload/StageA/持久菜单镜像与 UEFI FD）
- **逐项状态与限制**：[`docs/STATUS.md`](docs/STATUS.md)

仓库不提交大体积二进制（IPSW、Apple 根镜像、Data seed、3 MiB UEFI FD、
64–100 MiB 启动镜像）。Release 资源命名与生成方式见 `docs/BUILD.md`。

## 参与共建

这是一个开放共建项目，欢迎以下形式的参与：

- **代码 / 驱动 / 补丁**：设备层 XNU 补丁、UEFI 差异、板级驱动与构建脚本。
  补丁登记、pin 纪律与 CI 检查见 [`CONTRIBUTING.md`](CONTRIBUTING.md)。
- **真机测试反馈**：持有 `muyu` 真机的朋友请用 **Test report** 模板提交验证
  结果（成功与失败都欢迎）。安全红线——纯 RAM 优先、不泄露设备标识、
  不上传专有二进制——请先阅读。
- **问题与功能请求**：使用 [.github/ISSUE_TEMPLATE/](.github/ISSUE_TEMPLATE/)
  下的模板；涉及硬件行为的改动请尽量附上真机日志。

所有贡献以 BSD-2-Clause-Patent 发布（inbound = outbound），详见
[`CONTRIBUTING.md`](CONTRIBUTING.md) 第 7 节。

## 开源与许可

- 本仓库代码采用 **BSD-2-Clause-Patent**，见 [`LICENSE`](LICENSE) 与
  [`NOTICE.md`](NOTICE.md)。
- `drivers/Adreno740`、`drivers/GopFramebuffer` 等 vendored 组件保留各自
  LICENSE（例如 Adreno740 为 MIT，GopFramebuffer 为 BSD-2-Clause-Patent，
  QcomIris 为 GPL-2.0）；详见各目录 `LICENSE` 与 `NOTICE.md`。
- Apple、Qualcomm、小米的固件与系统镜像版权归各自权利人所有；本仓库只提供
  补丁、驱动与组包脚本，不分发 Apple/macOS 或厂商专有二进制。

## 致谢

本项目站在 UniXNU 社区的工作之上：UniXNU 主仓、UniXNU-uke / POCO Pad X1
（`TongHuaQWQ`）、OnePlus Pad 2 Pro（`yzddmr6`）、UniXNU-sheng、huanmeng、
opd2515、pad6max 以及 Project-Silicium / Mu-Silicium UEFI 项目。详见
[`NOTICE.md`](NOTICE.md)。

## 免责声明

这是面向解锁 Bootloader 设备的实验性移植。没有温度管理与动态调频，
长时间运行请注意散热；不保证数据安全。刷写/启动风险由操作者自行承担。
