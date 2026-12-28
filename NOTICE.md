# NOTICE

本仓库是小米平板 7 Pro（`muyu`，SM8635）运行 macOS 27.3 的设备移植仓库。
仓库内设备层代码采用 BSD-2-Clause-Patent（见 `LICENSE`），并包含以下
第三方/上游组件（各组件目录保留其原始 LICENSE）：

- **UniXNU** — 框架、DarwinBoot、XNU 补丁与构建工具：
  BSD-2-Clause-Patent，<https://github.com/UniXNU/UniXNU>
- **UniXNU-uke / POCO Pad X1** (`TongHuaQWQ/UniXNU-uke-macOS`) —
  Uke 的 macOS 移植工作、jetsam/swap 策略与 GPU/显示对齐参考
- **UniXNU-braveark** — 同 SM8635 SoC 的早期设备仓库（本仓库 `braveark`
  命名的来源）
- **UniXNU-sheng / huanmeng / opd2515 / pad6max** — macOS 27 线内存窗口、
  缩放显示与各自板级移植的公开参考
- **Project-Silicium / Mu-Silicium** — Qualcomm UEFI 固件基座
- **GopFramebuffer** — BSD-2-Clause-Patent（`drivers/GopFramebuffer/LICENSE`）
- **Adreno740** — MIT（`drivers/Adreno740/LICENSE`）
- **AdrenoMetal / NativeMetal** — MIT（`drivers/AdrenoMetal/LICENSE`）
- **AppleKeyStoreState** — BSD-2-Clause-Patent
  （`drivers/AppleKeyStoreState/LICENSE`）
- **ArmDTPlatform** — BSD-2-Clause-Patent（`drivers/ArmDTPlatform/LICENSE`）
- **ShengUfs** — BSD-2-Clause（`drivers/ShengUfs/LICENSE`）
- **QcomIris** — GPL-2.0（`drivers/QcomIris/LICENSE`）
- **ShengHidInput / ShengNovatekTouch / QcomGeniSpi** 等 — 见各目录许可证
- **Sm7675Platform / Sm8550Platform kit** — 来自 `UniXNU-sm7675-common` /
  `UniXNU-sm8550-common` 上游仓库，保留其原始许可
- **Apple open source**（libplatform/libdispatch/pthread/corecrypto 等）
  按 UniXNU 框架的固定 commit 获取，不在本仓库再分发。

Apple、macOS、Qualcomm、Xiaomi 的名称、固件与系统镜像归各自权利人所有。
本仓库不包含 Apple 的 IPSW、macOS 根镜像、Data seed、UEFI 固件二进制或
厂商专有固件；这些输入由使用者按 `docs/BUILD.md` 在本地获取/构建。
