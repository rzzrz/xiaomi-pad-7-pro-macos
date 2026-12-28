# 安装与启动（INSTALL）

> ⚠️ **先读完整篇再动手。** 本移植仍处于实验阶段，操作涉及 Bootloader、
> GPT 分区与 UFS 根存储；错误操作可能清空整机数据。请先备份所有重要数据，
> 并准备一台电脑（macOS/Linux/Windows 均可）+ 能传数据的 USB 线。

## 1. 前提条件

- 小米平板 7 Pro（`muyu`），Bootloader 已解锁（`unlocked=yes`）。
- 平板电量 **≥ 3700 mV**（用 `fastboot getvar battery-voltage` 确认）。
- 建议使用墙充/可靠数据线；不要在供电不足的 USB Hub 上长时间测试。
- 工具：**fastboot 34.0.5**（测试通过的版本）。不要使用 v37；部分 v37
  版本在 `flash` 时先执行不兼容的 `fetch super`。
- 不要在平板上启用 `muyu-buttons=1`（旧调试参数会劫持按键并写死掩码）。
- 从本仓库 Release 或自行构建获取所需镜像（下文以占位名表示）。

## 2. 冷进 FASTBOOT（必须盯屏确认）

1. 长按电源键 **满 15 秒** 强制断电，确认屏幕全黑、松手。
2. 立刻按住 **音量下键** 不放，短按电源键约 1 秒开机。
3. 保持音量下键按住，直到屏幕出现白色 **FASTBOOT** 字样再松手。

**注意：** 如果开机过程中进入 Android 或 recovery（常见为 `0x18d1/4e11`
的 recovery/adbd 模式），Android 的 `vold` 可能把 `userdata` 根块格式化。
一旦发现没进 FASTBOOT，立刻长按电源 15 秒关机，重新按上述手法进入。
可以把 USB 插在电脑上，用 `dmesg`/系统日志观察是否出现 `18d1:d00d`
（FASTBOOT）或 `18d1:4e11`（recovery）。

## 3. 探活与安全门禁

收到设备进入 FASTBOOT 后，先做一次 8 秒探活（不要把输出接给 `head` 或
`grep -m1`，SIGPIPE 会让设备侧 fastboot 服务卡死；先重定向再读文件）：

```sh
FB=/path/to/fastboot   # 34.0.5
timeout 8 "$FB" getvar product > /tmp/fb_probe.txt 2>&1; echo rc=$?
cat /tmp/fb_probe.txt    # 必须看到 product: muyu

timeout 8 "$FB" getvar battery-voltage > /tmp/fb_bat.txt 2>&1
grep -o 'battery-voltage: *[0-9]*' /tmp/fb_bat.txt    # 必须 >= 3700
```

`getvar` 超时（rc=124）或没有 `product: muyu` 时，**不要**执行任何
`fastboot boot` / `fastboot flash`；确认屏幕仍在 FASTBOOT、重插数据线或
重新冷进 FASTBOOT 再探。

## 4. 纯 RAM 试启动（零分区写入，推荐第一步）

先在已有 `userdata` 根/Data seed 的情况下用 StageA 镜像验证：

```sh
timeout 60 "$FB" boot muyu-macos-stageA-r60-6g-oldfd.img
```

- 该命令只把镜像下载进内存，不写任何分区。
- 新 UEFI FD 带有 Boot Guard 计数：若之前多次失败尝试使 `boot_bin >= 2`，
  UniXNU 菜单不会自动倒计时，需要手动选择第一项 **macOS 27.3 (muyu)**。
- 进入桌面后应检查：原生触控（单指点击、拖动、双指）、状态栏电量百分比、
  “关于本机”内存容量、设置→显示器切换低分辨率（验证缩放修复）。
- 若在 DVT/实验镜像间切换，用同一 `fastboot boot ...` 重新启动即可；
  **不要在 macOS 运行时执行 fastboot**（没有设备接口且可能干扰）。

## 5. 持久菜单与 GPT 分区（实验性，需先备份）

本仓库提供一套 UniXNU 持久启动链镜像：

- `muyu-gptsetup-v0.img`：纯 RAM 启动 UEFI `gptsetup` 动作；
- `menu-boot-v4.img`：Android v4 `boot` 分区镜像（BootShim + 3 MiB UEFI FD + DTB）；
- `menu-vendor_boot-v4.img`：vendor_boot v4 镜像，payload 作为
  UNXNFAT1 平台 ramdisk fragment `unixnu_payload` 传递；
- 构建后对应 JSON 中记录了输入/输出 SHA-256。

**GPT 布局（只影响 LUN0 的 `userdata` 尾部）：**

- `gptsetup` 把 `userdata` 尾部精确缩小 1 GiB（262144 × 4096B blocks），
  在释放空间创建：
  - `macos_nvram`：8 MiB（Boot Guard 记录、持久状态）
  - `macos_esp`：1016 MiB（ESP）
- 原有 Data store 的绝对 LBA 窗口保持不变（需要菜单启动参数
  `log-reserve=0`，本仓库的 `menu-*` 镜像已带该参数）。
- 因此**不要用带 `log-reserve=0` 的 `menu-*` 镜像在改 GPT 之前启动**，
  否则日志窗口会与 Data store 错位。

### 5.1 备份原厂分区（必须）

在执行任何写盘前，自行备份至少 `boot_a`、`vendor_boot_a` 与 LUN0 GPT
（可用 `fastboot fetch`/读卡工具或已有备份流程），确认文件 SHA-256 与读回一致。
原厂镜像可用 `fastboot getvar current-slot`、分区表工具读取；不要跳过备份。

### 5.2 执行 GPT setup

```sh
timeout 60 "$FB" boot muyu-gptsetup-v0.img
```

- 这是纯 RAM 执行 UEFI GPT 动作，成功后设备会自动关机。
- 重新冷进 FASTBOOT，用只读方式核对 GPT：
  - LUN0 `userdata` 结束 LBA 应减少 262144；
  - 新增 `macos_nvram`（2048 blocks）与 `macos_esp`（260096 blocks）；
  - 读回分区表与主/备 GPT header 校验通过。

> 如果 `gptsetup` 失败或输出不合法，**不要继续写 boot_a/vendor_boot_a**；
> 先排查并还原 GPT。

### 5.3 写入持久启动链（确认备份与 GPT 后再做）

确认备份与 GPT 核对通过后，在**同一个 fastboot 会话**写入并启动：

```sh
timeout 60 "$FB" flash boot_a        menu-boot-v4.img
timeout 60 "$FB" flash vendor_boot_a menu-vendor_boot-v4.img
```

- **禁止** `fastboot reboot bootloader` / `fastboot reboot` 回 Android，
  也禁止在 Android 中正常重启；ABL 的 Android 分支会走 recovery 路径并可能
  格式化 `userdata`。
- 写完后直接按冷进 FASTBOOT 相同按键序列进入系统（持久菜单会显示
  macOS 27.3 / Reboot to Fastboot / Restart / Power off）。
- 菜单会自动倒数 5 秒进入 macOS；如果 Boot Guard 连续失败达到阈值，会自动
  阻止自动启动，此时手动选择 macOS 条目即可。
- 进入桌面并正常出现首个被接受的显示 swap 后，r60 内核会异步清零 Boot Guard
  计数（优先写 `macos_nvram`；还没建立该分区时回退到 userdata 尾部保留区）。
- 如果不稳定或需要恢复 Android：使用之前的原厂 `boot_a`/`vendor_boot_a`
  备份与 GPT 备份还原；**不要在设备 UI 点“抹掉所有数据”或锁回 BL**。

## 6. 已知风险与禁止事项

1. **不要**在 macOS 运行时运行 fastboot 命令。
2. **不要**并发执行多条 fastboot 命令。
3. **不要**让设备在关机/重启间隙落入 Android 或 recovery `4e11`。
4. **不要**在未做备份的情况下写 GPT、boot_a 或 vendor_boot_a。
5. 本移植无温度管理/DVFS，长时间高负载会明显发热；测试时留意机身温度。
6. 不保证第三方应用、文件系统、睡眠、音频、蓝牙、Wi-Fi 的稳定性；
   Wi-Fi/蓝牙/音频当前没有完成验证或未实现。
7. 不要使用 `muyu-buttons=1`；不要在 UEFI 菜单选 Restart（会走 Android 路径）。
8. Data seed / userdata 根镜像属于本机/自行构建输入，不在公开仓库中分发；
   请按 `docs/BUILD.md` 构建或用你已备份的镜像，不要从不可信来源下载。

## 7. 故障自救：两类容易混淆的“黑屏 / 卡苹果 logo”

### 7.1 `NATIVE_UFS manifest rejected st=1`（userdata 根头被抹）

- **症状与判据**：内核早期停在/闪过 `NATIVE_UFS manifest rejected st=1 v=0`
  （`NativeUfs.cpp` 对 `manifestStatus != 0` 主动 panic，`st=1` 表示块 0 没有
  `SHNGROOT` 魔数），随后屏幕可能熄灭呈黑屏；内核根存储根本没挂载。
- **根因**：冷启动手法失误落进了 **recovery（USB `0x18d1:0x4e11`，产品名 `24091RPADC`）**
  或 Android 路径。Recovery/Android 的 `vold` 会往 `userdata` 起始区域写入文件系统
  元数据，直接覆盖块 0 的 `SHNGROOT` 容器头。
- **恢复（必须单一会话，绝不中途重启）**：
  1. 使用你本机已备份、与设备绑定的 `userdata` 根稀疏镜像；必须预先转换为
     **不含 `DONT_CARE` 块**（sparse 内只有 RAW `0xCAC1` 与 FILL `0xCAC2` chunk）的
     稀疏格式，并核对 sha256。macOS 上转换与校验需自己确认 block 0 以 `SHNGROOT` 开头。
  2. 确认 8 秒 `getvar product` 返回 `muyu`、电量 ≥ 3700 mV。
  3. 在**同一个 fastboot 会话**里先 `fastboot flash userdata <verified.sparse>`，
     **紧接着立即** `fastboot boot <known-good-stageA.img>`。两者之间**严禁**
     `fastboot reboot` 或 `reboot bootloader`（否则落入 `0x4e11` 路径再次格根）。

### 7.2 根头正常但卡苹果引导页/进度条（尾部持久 store 被污染）

- **根因**：`data-persist=2` 会把持久 Data 卷的差异页（overlay）保存在 `userdata`
  尾部窗口。若上次在 swap/写盘途中被强制断电或冻结，或 WindowServer 写入了无法恢复的
  显示模式配置，下一次正常启动（无 `data-reset`）会原样套用这个损坏的 overlay。
- **恢复（只清持久 Data overlay，不重刷根容器）**：临时在 payload 内核参数
  （`EFI/UniXNU/unixnu.toml` 的 `args` 或 `board.toml` 的 `kernel_args`）中加入
  **`data-reset=1`** 做一次纯 RAM 启动（总长保持 ≤ 1000 字节）。
  `NativeRamBlock` 会丢弃旧 overlay 页并从 payload 自带的干净 `scratch-data.img`
  种子重新展开 Data（Setup 保持跳过）。代价是 overlay 内的个人设置/改动被重置；
  恢复桌面后即可改回不带 `data-reset=1` 的正常启动参数。
