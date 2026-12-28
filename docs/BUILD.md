# 构建（BUILD）

本仓库是 **UniXNU format-2 设备仓库**（`board.toml`），面向 macOS 27.3
（26C5035r）在小米 Pad 7 Pro（`muyu`）上的 4 KiB 页内核。完整构建需要：

1. 本设备仓库（`xiaomi-pad-7-pro-macos`）；
2. UniXNU 框架（包含 `unixnu` 驱动、`profiles/os/macos-27.3-26C5035r`、
   `scripts/` 与内核构建管线）；
3. Mu-Silicium UEFI 树（生成 3 MiB UEFI FD）；
4. 本机 Apple IPSW 缓存（`unixnu ipsw fetch`，首次需要网络）；
5. 本机 Data seed（`.dbr`）与一个唯一芯片 ID（不进仓库）。

> 说明：设备层补丁、驱动与组包脚本在本仓库；框架与 UEFI 的少量本地改动
> 记录在 `patches/framework/` 与 `patches/uefi/`。实际镜像构建时请使用与
> 这些补丁匹配的 UniXNU / Mu-Silicium 树。

## 0. 主机依赖（macOS）

- macOS 26+，Xcode 26.x（当前镜像使用 Xcode 26.6 工具链）
- Homebrew 工具：`llvm`、`lld`、`dtc`、`mtools`、`python@3.12` 或更新
  （`python3` 需 3.11+，因为使用 `tomllib`）
- `llvm-objcopy`（Xcode 自带或 Homebrew llvm）
- Python 包/工具：构建 Apple runtime IPSW 需要 `ipsw`/`hdiutil` 等
  （按 UniXNU 框架的说明安装；`avbtool.py` 可从 AOSP `external/avb` 获取）
- Apple 的 IPSW 下载与解包占用大量磁盘（建议 ≥60 GB 空闲）

```sh
brew install llvm lld dtc mtools python@3.12
```

## 1. 准备 UniXNU 框架与源码

```sh
# 1) 取得 UniXNU 框架（本设备仓库的 unixnu.lock 固定 xnu 等源码 commit）
git clone <你的 UniXNU 框架仓库，包含 profiles/os/macos-27.3-26C5035r> UniXNU
# 若你的框架尚未包含本地补丁，先应用仓库内保存的差异（在 UniXNU 根目录执行）：
#   git apply ../xiaomi-pad-7-pro-macos/patches/framework/unixnu-macos27-local.patch
#   cp ../xiaomi-pad-7-pro-macos/patches/framework/cshash-timebase-fixup-revalidation.patch \
#      profiles/os/macos-27.3-26C5035r/patches/xnu-12377/cshash-timebase-fixup-revalidation.patch

# 2) 取得本设备仓库并进入
cd xiaomi-pad-7-pro-macos

# 3) 拉取固定依赖（xnu、libplatform/libdispatch、IPSW 等）
../UniXNU/unixnu fetch -D .
../UniXNU/unixnu ipsw fetch -D .
```

`feeds.toml` 中的 SoC 层 `sm7675` 与 `Ath12kWifi` 按 commit 固定；
GopFramebuffer、Adreno740、AdrenoMetal、AppleKeyStoreState、ArmDTPlatform、
QcomIris 已直接放在 `drivers/` 并在 `feeds.toml` 里声明为 `local`。

## 2. NativeMetal V2 macOS 插件（GPU addon）

payload 构建会读取 `UNIXNU_GPU_PLUGIN_DIR` 中的 NativeMetal macOS bundle：

```sh
# 在 UniXNUMain 仓（或你使用的 NativeMetal 仓）中构建 macOS 27 插件：
python3 scripts/build-native-metal-macos27.py
# 产物目录默认：UniXNUMain/build/native-metal-macos27/
# 需包含 NativeAdrenoMetalV2.bundle；构建完成后：
export UNIXNU_GPU_PLUGIN_DIR=$PWD/../UniXNUMain/build/native-metal-macos27
export ADRENO_BUNDLE_NAME=NativeAdrenoMetalV2.bundle
```

（NativeMetal 源码/版本由你的 GPU 组件仓决定；不同 commit 可能产生不同
cdhash，需与 payload 中 trust cache 的 owner 策略一致。）

## 3. 构建内核

```sh
export UNIXNU_CORE=$PWD/../UniXNU
export UNIXNU_OUT=$PWD/../out-macos
export MUYU_LLVM_OBJCOPY=$(command -v llvm-objcopy)
./scripts/macos/build-kernel.sh
```

脚本等价于（核心参数）：

```sh
cd "$UNIXNU_CORE"
export XNU_SOURCE_STORAGE_TABLES=userdata
export MUYU_LLVM_OBJCOPY=/path/to/llvm-objcopy
./unixnu build kernel --os macos-27.3-26C5035r -D "$DEVICE" --out "$UNIXNU_OUT" \
  --local-module driver:ArmDTPlatform=$DEVICE/drivers/ArmDTPlatform \
  --local-module driver:GopFramebuffer=$DEVICE/drivers/GopFramebuffer \
  --local-module driver:Adreno740=$DEVICE/drivers/Adreno740 \
  --local-module driver:AdrenoMetal=$DEVICE/drivers/AdrenoMetal \
  --local-module driver:AppleKeyStoreState=$DEVICE/drivers/AppleKeyStoreState \
  --local-module kit:Sm8550Platform=$DEVICE/kits/Sm8550Platform \
  --local-module kit:Sm7675Platform=$DEVICE/kits/Sm7675Platform
```

输出：`$UNIXNU_OUT/muyu/macos-27.3-26C5035r/muyu_macos_4k/kernel/kernel.macho`
（以及同目录 `kernel.json`）。若需要 `Ath12kWifi` 使用本地 checkout，
在 `drivers/Ath12kWifi` 放好源码或设置 `ATH12K_WIFI_DIR`。

> 补丁层：`patches/xnu-27/series`（设备层）与框架的 arch/soc/os 层由
> `board.toml [kernel].patch_series` 声明。修改补丁后务必保证 series
> 与 `.patch` 文件一一对应。

## 4. 构建 payload

```sh
export UNIXNU_DATA_RAMDISK=/path/to/your/data-seed.dbr
export UNIQUE_CHIP_ID=0x...     # 与 Data seed 匹配的 63-bit 平台种子，勿提交
./scripts/macos/build-payload.sh
```

输出：`$UNIXNU_OUT/muyu/macos-27.3-26C5035r/muyu_macos_4k/payload/payload.img`
与 `payload.packed`。`board.toml` 的 macOS override 已包含：

- `owned_memory_size = "0x280000000"`（10 GiB 窗口）与 `owned_memory_excluded_ranges = 64`
- `owned_memory_outside_ranges = 64` 与 `owned_memory_outside_reserved`
- `kernel_args` 末尾含 `memory-outside=0`（当前 10 GiB 调试配置；若测试 6 GiB
  基线可在临时拷贝的 board 中改小 `owned_memory_size` 并去掉 excluded）

## 5. UEFI FD（3 MiB）

UEFI FD 由 Mu-Silicium 树生成，包含本设备的

- `MemoryMapLib.c`：5 段高区 DRAM Static Conventional（12 GB 机型）与 GMU Pool
  保留，见 `patches/uefi/muyu-memorymap-12gb.patch`；
- DarwinBoot：14 GiB 窗口上限与 excluded/outside 内存交接，见
  `patches/uefi/muyu-darwinboot-window14g.patch`；
- UniXNU UEFI 库的 `gptsetup` 与 BootGuard 动作/状态（参考源码在
  `patches/uefi/unixnu-echo-src/`，集成方式见对应 UniXNU 仓或 Release 的
  预构建 FD）。

典型命令（路径按你的本机布局替换）：

```sh
cd "$UEFI_UNIXNU/fwbuild/unixnu-echo"
./unixnu defconfig muyu-userland_defconfig -D "$DEVICE"
./unixnu build firmware -D "$DEVICE" --uefi "$MU_SILICIUM" --edk2 "$MU_SILICIUM/Mu_Basecore" \
  --clang-bin "$CLANG_BIN" --local-module "refer:edk2=$MU_SILICIUM/Mu_Basecore" --skip-preflight -j 4
# 产物：$MU_SILICIUM/Build/muyuPkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd
```

也可以直接使用 Release 中附带的 `SILICIUM_UEFI-*.fd`（校验 SHA-256 与长度
3,145,728 字节）。

## 6. 组装 StageA 测试镜像（纯 RAM）

需要：一个已包含 BootShim+旧 FD+DTB 的 v0 boot 模板（如 Release 里的
`muyu-gpu-boot-v0-fb533r.img`）、UEFI FD 和 `Mu_Basecore` 目录。

```sh
export UNIXNU_BASE_V0=/path/to/muyu-gpu-boot-v0-fb533r.img
export UNIXNU_FD=/path/to/SILICIUM_UEFI-r51-guard.fd
export MU_BASECORE=/path/to/Mu-Silicium/Mu_Basecore
./scripts/macos/compose-stagea.sh
```

输出：`$UNIXNU_OUT/stagea/muyu-macos-stageA.img` 及 `.json`。
若使用 6 GiB 基线实验，可在 `board.toml` 临时改
`owned_memory_size = "0x180000000"` 并注释 `owned_memory_excluded_ranges`
后重新执行第 3~4 步，再用旧 FD 模板组装。

## 7. 持久菜单 v4 镜像

需要：stock `boot.img`（96 MiB）与 stock `vendor_boot.img`（96 MiB）、
AOSP `avbtool.py`、`mkbootimg.py`、v4 base（包含 Muyu BootShim/UEFI/DTB 字段）、
当前 FD。可选 `patches/xnu-27` 等保持不变。

```sh
export AVBTOOL=/path/to/avbtool.py
export MKBOOTIMG=/path/to/mkbootimg.py
export STOCK_BOOT=/path/to/stock-boot.img
export STOCK_VENDOR_BOOT=/path/to/stock-vendor_boot.img
export BASE_V4=/path/to/menu-r33-boot-v4.img
export UNIXNU_FD=/path/to/SILICIUM_UEFI-r51-guard.fd
export MU_BASECORE=/path/to/Mu-Silicium/Mu_Basecore
./scripts/macos/build-persistent-menu.sh
```

脚本会从 `payload/payload.img` 复制菜单 payload、写入带
`log-reserve=0` 的 `unixnu.toml`（若命令行超过 1000 字节会自动去掉
`muyu-logo-status=0`），并生成：

- `menu-payload.img` / `menu-payload.packed`
- `menu-boot-v4.img`（AVB NONE 封装，保留 stock boot props/os_version）
- `menu-vendor_boot-v4.img`（vendor_boot v4，ramdisk 为 packed payload 单
  fragment `unixnu_payload`，保留 stock DTB/bootconfig，AVB NONE）

## 8. 校验清单

- 内核：`shasum -a 256 .../kernel/kernel.macho` 与 `kernel.json` 中
  `candidate_sha256` 一致；确认包含 `MUYU-TSCREEN`、`MUYU-BATT`、
  `boot-guard healthy clear`、`Proactive in-core compressor swapout` 等字符串。
- payload ADT: 解析 `kernel.macho.adt` 确认 `darwinboot-memory-size`、
  `darwinboot-memory-excluded`（非 zero 表长 1024 字节）等属性。
- StageA JSON：`output_boot_sha256` 与实际文件一致；`uefi_fd_sha256` 与 FD 一致。
- 持久镜像：`avbtool info_image --image ...` 确认 Algorithm NONE、stock props；
  `menu-vendor_boot-v4.img` 的 ramdisk 应逐字节等于 `menu-payload.packed`。

## 常见问题

- **`unixnu: the kernel command line is N bytes; the limit is 1000`**：
  精简 boot args（菜单脚本会自动尝试去掉 `muyu-logo-status=0`）或调整
  `board.toml` 中 `kernel_args`。
- **`The kernel does not match the Adreno ABI ...`**：必须给
  `unixnu build payload --kernel` 指向带有同名 `.json` sidecar 的内核文件
  （build kernel 输出目录里的是 `kernel.macho` 与 `kernel.json`）。
- **`prepare-xnu-source.py` 拉 GitHub raw 超时**：全新构建树会重新获取
  TrustCache 5 个头文件；确保网络可达 GitHub raw 或为
  `.cache/xnu-work/EXTERNAL_HEADERS/TrustCache` 提供本地缓存副本。
- **`/vm` 或 Data 卷无法挂载**：`UNIXNU_DATA_RAMDISK` 必须是与
  `CONFIG_XNU_OWNER_DATA_VOLUME_UUID` 一致的 Data seed；`unique-chip-id` 需与
  seed 构建时的平台种子一致。
- **构建时间**：4K XNU 内核 LTO 约 4–5 分钟（M 系列 Mac，增量更快）；
  payload/StageA 约 1 分钟；首次 `unixnu fetch`/IPSW 解包更久。
