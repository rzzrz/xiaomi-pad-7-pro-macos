# 状态与已知限制（STATUS）

本文记录本仓库当前可验证的能力与未完成项，避免把“已构建”误当成
“已上机验证”。镜像构建成功不代表硬件通过；每条结论都注明了证据阶段。

## 1. 已验证（r52 真机，纯 RAM `fastboot boot`）

r52 内核（macOS 27.3 / 26C5035r，4K 页，6 GiB 受管窗口）在小米平板 7 Pro
（`muyu`，12 GB）上通过 StageA 纯内存启动：

- ✅ 进入完整 macOS 桌面（WindowServer / Dock / 菜单栏）
- ✅ 原生 HID 多点触控屏（`MuyuTouchScreen`，非鼠标模拟）：
  单指点按落点准确、拖动、双指轻触右键、多指报告
- ✅ 电池电量百分比显示（ADSP/PMIC → YudiBattery）
- ✅ GPU/Metal 桌面渲染：NativeMetal V2 addon + GopFramebuffer CPU 拷贝扫描输出
- ✅ UFS 根存储挂载与持久 Data 卷（Data store 位于 userdata 尾部窗口）
- ✅ 开机菜单（UniXNU UEFI 菜单）+ DarwinBoot + XNU 4K 页内核链路

## 1.1 已验证：持久菜单与专用 GPT 分区（2026-12-28 真机实测）

- ✅ UEFI `gptsetup` 在 LUN0 `userdata` 尾部精确切出 `macos_nvram`（8 MiB）与
  `macos_esp`（1016 MiB），`userdata` 严格缩小 1 GiB（Data store 绝对 LBA 不变）。
- ✅ `boot_a` / `vendor_boot_a` 写入 v4 持久菜单镜像（payload 作 `unixnu_payload`
  fragment，菜单参数带 `log-reserve=0`，去掉易误入安卓的 UEFI `Restart` 项）。
- ✅ 用户按电源键正常冷启动：UniXNU 菜单自动选择 → 显示 Booting macOS 27.3 → 进入 macOS。
- 注意：若菜单内核未启用 BootGuard 自动清零，连续失败计数达到阈值后菜单会暂停自动启动并
  把默认项指向 `Reboot to Fastboot`（防变砖保护），手动选 `macOS 27.3 (muyu)` 即可进入。

## 2. 已构建、待真机验证（r58–r60 镜像）

- 🧪 **低分辨率切换卡死修复（r53 显示缩放 patch）— 部分实测通过**
  - 问题：WindowServer 切低分辨率时递较小 surface 的缩放/黑边 swap，
    旧 `validateSwap` 只接受整屏原生 surface，导致 swap 永不退役卡死。
  - 修复：接受缩放/letterboxed `srcRect/dstRect`，`kickOnce` 走 CPU 缩放
    blit（packed XR10 与 BGRA/half-float 路径），黑边填不透明黑。
  - **2026-12-28 真机实测（r59-6g-oldfd，纯 r52+r53 缩放）**：切到
    **1600×1068 成功**，不再卡死；但切到**更低的档位时屏幕直接变黑**。
    10 GiB（`r61-10g-newfd`）亦已实测进入用户空间（非内核早期挂死）。
    更低档黑屏与 10 GiB 显示接管问题仍在定位中，请使用 r52/r52-fresh 作为
    已实测可用的桌面基线。
- 🧪 **12 GB 内存解锁（10 GiB 窗口，r58/r60）**
  - UEFI `MemoryMapLib` 静态声明高区 5 段 DRAM；DarwinBoot 窗口 10 GiB
    （0x880000000..0xB00000000）配 64 槽 `darwinboot-memory-excluded`
    列出高区 3 个洞与尾页；XNU 4K `pmap-bootstrap-32p` 支持到 14 GiB。
  - r58 10 GiB 首次上机到达苹果 logo 后停住。分析发现 6 GiB 基线时
    `arm_vm_outside_init` 因高区残段使 outside span >4 GiB 被自动禁用，
    10 GiB 窗口首次启用低区 `ml_adopt_outside_memory` / `gpu-pool` 采纳路径。
    已构建 `memory-outside=0` 诊断镜像（r58/r59/r60）及 9 GiB 单跨段回退镜像
    （r60-9g-newfd）用于隔离该路径。
- 🧪 **Boot Guard 清除（r54 思路，r60 重建）**
  - UEFI 菜单每次启动 xnu 会增加 `boot_bin`；连续 ≥2 次未确认会阻止自动倒计时。
  - 内核在显示首个被接受的 swap 后 5 秒清零 guard（优先 `macos_nvram`，
    尚未建立该分区时回退 userdata 尾部 512 MiB 保留区）。
- 🧪 **Jetsam/swap 策略（uke `macos-jetsam-swap-policy`）**
  - 启用 proactive compressor swapout、swap tier promotion 与 swap-aware
    jetsam health policy；r60 内核已确认包含相关字符串。
- 🧪 **持久启动链镜像（build/r60-optimized 形态）**
  - `muyu-gptsetup-v0.img`：纯 RAM 执行 UEFI GPT setup（userdata 尾 1 GiB
    精确切出 `macos_nvram` 8 MiB + `macos_esp` 1016 MiB，成功自动关机）。
  - `menu-boot-v4.img` 与 `menu-vendor_boot-v4.img`：AVB NONE 封尾、沿用
    stock props/os_version，payload 作为 vendor_boot 平台 ramdisk 单 fragment。
  - **尚未写入任何分区，也未验证持久启动菜单。**

## 3. 实验性 / 未完成

- 🚧 **Wi-Fi**：`Ath12kWifi`（WCN7850）驱动与用户态 supplicant/firmware
  已接入构建，但尚未完成真机连接验证；不能保证可开。
- 🚧 **USB Host/外设**：部分 USB 支持已接入（`usb-host=10`），未验证外设兼容性。
- ❌ **蓝牙**：无 WCN7850 蓝牙 HCI 驱动（udev/WCN 固件未接入）。
- ❌ **音频**：无音频输出 HAL/编解码器；视频/音乐应用可能因无音频设备异常。
- ❌ **睡眠/唤醒**：`sleep-disabled=1`，短按电源不会正常锁屏/睡眠；
  长按电源可调出系统关机/重启菜单。
- ❌ **热管理与 DVFS**：无 thermal zone、无 freq 调节；`wdt=-1`，长时间高负载
  注意散热。
- ❌ **外接显示器、键盘套/触控板、手写笔、相机**：未实现/未验证。
- ❌ **系统在线更新、FileVault、x86 应用**：不支持。
- ⚠️ **12 GB 内存**：在 `memory-outside=0` 路径验证前，可用内存仍相当于
  6 GiB 窗口基线；9 GiB/10 GiB 结果以真机测试为准。

## 4. 版本与来源

- 目标 OS：macOS 27.3（26C5035r），XNU 12377.121.6，4K 页
- 设备层补丁：`patches/xnu-27/series`
- 内核构建配置：`configs/muyu_macos_4k_defconfig`
- Data seed UUID：`79157BD4-6A8C-45D6-A0EB-11FEA89BDE46`
  （Data seed 文件本身不进仓库；每台设备的 `unique-chip-id` 由使用者生成，
  不要提交到 Git）
- UEFI 12 GB 关键改动：
  - `patches/uefi/muyu-memorymap-12gb.patch`
  - `patches/uefi/muyu-darwinboot-window14g.patch`
  - `patches/uefi/unixnu-echo-src/`（gptsetup + guard 参考源码）

## 5. 下一步优先级

1. 真机测试 r60 的 6 GiB 稳定基线（显示缩放、guard clear、jetsam）；
2. 真机测试 10 GiB `memory-outside=0` 与 9 GiB 单跨段镜像，确认 12 GB 内存
   解锁路径并修复 outside adoption 问题；
3. 验证持久菜单/GPT 流程（先备份原厂 boot_a/vendor_boot_a 与 GPT）；
4. 追上 uke 的后续优化：NativeMetal/Adreno740 新 pin、DPU9/QSEED 硬件合成、
   UFS MCQ、音频/蓝牙、16K 页评估等。
