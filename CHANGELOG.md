# 更新记录

## r61（boot-progress 诊断能力，当前快照）

- 打通 `XNU_BOOT_PROGRESS` 诊断链路（默认关闭，纯 opt-in）：
  - `scripts/build-boot-progress.py` 修正为 `kits/muyu/` 源路径并补 `-I scripts`（Font.h）；
  - `package/BootFaultProbe.c` 补 `vm/vm_map_xnu.h` / `vm/vm_map_internal.h` include（`current_map` / `vm_map_region_recurse_64`），三个对象全部通过 `-Werror` 编译并归档为 `libBootProgress.a`；
  - `board.toml [kernel].archives` 加入 `build-boot-progress.py`（config 关闭时只建档案不链接）；
  - RELEASE/LTO 参考内核保持 `-DXNU_BOOT_PROGRESS=0`（参考链接不带 board 档案，开 1 会缺 `boot_progress_*` 符号）；最终 DEVELOPMENT 内核按 defconfig 开 1 并 force-load `libBootProgress.a`，两者互不影响。
  - `package/BootProgress.c` 的 virtio 符号补 `weak_import`、virtio / legacy-prepare 计数器读取全部加 `&symbol` 空守卫（板子上没有 virtio 块驱动时弱引用绑 0，不能裸读；注意静态内核链接对未定义弱数据符号仍会报 Undefined，必须配 `-Wl,-U`）；`build-xnu-4k-baseline.sh` 的 ticker 分支为 15 个弱计数符号追加 `-Wl,-U,_…`，允许未绑定弱符号（见 `patches/framework/unixnu-macos27-local.patch`）。
  - 打开方式：选中 defconfig 加 `CONFIG_XNU_BOOT_PROGRESS=y` + 内核参数 `boot-progress=1`，从 arm_init 到 bsd_init/exec 每个阶段实时画到 GOP 横幅；不带参数时完全惰性。
- r61 诊断镜像（6g-oldfd / 9g-newfd / 10g-newfd / 10g-nooutside）用该内核定位 10 GiB 卡苹果 logo 的具体阶段。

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
