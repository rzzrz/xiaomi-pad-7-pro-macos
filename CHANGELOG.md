# 更新记录

## r61（boot-progress 诊断能力 + 10 GiB 用户空间实测）

- 打通 `XNU_BOOT_PROGRESS` 诊断链路（默认关闭，纯 opt-in；defconfig 默认 not set，仅在 config 与内核参数 `boot-progress=1` 同时打开时才激活）：
  - `scripts/build-boot-progress.py` 使用 `kits/muyu/` 源路径并补 `-I scripts` / `-I kits/muyu`；
    用 `-Dboot_progress_poll=boot_progress_poll_unused` 把本副本的 poll 改名让位，并剔除
    `BootWatchdogPolicy.o`（muyu 的 `libShengUfs.a` 已含 `SourceStorage.o` / `BootWatchdogPolicy.o`，避免 `_boot_progress_poll` / `_PE_builtin_boot_args` / `_sheng_watchdog_policy*` 重复定义）；
  - 静态内核链接对未定义弱数据符号仍会报 Undefined：新增 `package/BootProgressStubs.c` 提供 9 个弱 fallback 定义；
    `package/BootProgress.c` 对 `&symbol` 守卫处的符号标 `weak_import`（避免 `-Werror,-Wpointer-bool-conversion`）；
  - `package/BootFaultProbe.c` 补 `vm/vm_map_xnu.h` / `vm/vm_map_internal.h` include；
  - RELEASE/LTO 参考内核固定 `-DXNU_BOOT_PROGRESS=0`（参考链接不带 board 档案）；最终 DEVELOPMENT 内核在 `BOOT_PROGRESS=1` 时 force-load 裁剪后的 `libBootProgress.a` 与 `BootProgressStubs.o`（见 `patches/framework/unixnu-macos27-local.patch`）。

> **重要警告：`boot-progress=1` 只能用于抓早期启动卡死，不能用于测桌面或低分辨率切换。**
> 它的监控线程在 120 秒观察上限或 30 秒 UFS 空闲后会触发 `frozen`，执行 `msr daifset,#15` 屏蔽当前核全部中断并进入 `for(;;) wfe`，
> 同时渲染器直接往 GOP 物理帧缓冲画字（与桌面/合成帧互相覆盖）。
> 不带 `boot-progress=1` 参数时 `enabled=0`，ticker 完全不启动线程、不碰显示，等同普通内核。

- r61 诊断镜像实测（带 `boot-progress=1`，内核 `aa0a19b1…`）：
  - `r61-6g-oldfd` 与 `r61-10g-newfd` **都进入了 macOS 用户空间**（10 GiB 下进程退出累计 878 次、UFS 读取 74106 次 0 失败、`published=3`）。
  - 因此此前 r58 “10 GiB 卡苹果 logo” **不是早期内核/pmap 卡死**，方向转为用户空间桌面合成/显示接管（WindowServer/backboardd/Metal）与 `memory-outside` 采纳路径。
  - 干净对照镜像 `r61c-*`（同一内核、去掉 `boot-progress=1`）用于验证真实桌面与低分辨率切换。

## r60（当前仓库快照）

- 内核：`af609ddb…`（macOS 27.3 / 26C5035r，4K 页）
  - r53 缩放/黑边显示交换修复（低分辨率切换卡死）
  - r54 思路重实现：Boot Guard 在首个被接受 swap 后清零
  - 重新启用 uke `macos-jetsam-swap-policy`（proactive compressor swapout）
- 镜像（纯 RAM StageA，未写盘）：
  - `muyu-macos-stageA-r60-6g-oldfd.img` — 6 GiB 基线 + 旧 FD（验证显示/guard/jetsam）
  - `muyu-macos-stageA-r60-10g-nooutside.img` — 10 GiB + excluded 64 槽 + `memory-outside=0`
  - `muyu-macos-stageA-r60-9g-newfd.img` — 9 GiB 单跨段（0x8C0000000..0xB0000000，尾 16KB 排除）
- 持久启动镜像（FD `cc9e3c73…`，未写 GPT/分区）：
  - `muyu-gptsetup-v0.img`
  - `menu-boot-v4.img` / `menu-vendor_boot-v4.img`（args 含 `log-reserve=0`，990B）
- UEFI 关键改动：
  - `MemoryMapLib.c` 高区 5 段 DRAM Static Conventional（12 GB SKU）
  - DarwinBoot 窗口上限 8→14 GiB（与 4K `pmap-bootstrap-32p` 对齐）
  - UniXNU `gptsetup` 动作 + Boot Guard 记录/清除

## r52（已实测基线）

- 纯 RAM 启动进入 macOS 桌面
- 原生 HID 多点触控屏（`MuyuTouchScreen`）与电池百分比显示
- NativeMetal V2 + GopFramebuffer GPU 桌面渲染
- UFS 根存储 + 持久 Data 卷

## 已知失败/待定位

- r53/r54/r56/r57 早期组合出现引导后黑屏；r58 回退显示/guard 后黑屏消失，
  但 10 GiB 10g-newfd 到达苹果 logo 后停住。
- r58 分析显示：6 GiB 基线时 `arm_vm_outside_init` 因高区残段 >4 GiB 被禁用，
  10 GiB 窗口首次启用低区 outside adoption/gpu-pool。已产出 `memory-outside=0`
  与 9 GiB 单跨段镜像用于隔离。
