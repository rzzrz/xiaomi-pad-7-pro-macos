# 发布资源（Release assets）

仓库不提交大体积二进制（IPSW、Apple 根镜像、Data seed、UEFI FD、64–112 MiB
启动镜像）。发布时把下列文件作为 GitHub Release 资源上传，并在 Release 说明中
附 SHA-256：

| 文件 | 说明 |
| --- | --- |
| `muyu-macos-stageA-<tag>.img` (+ `.json`) | 纯 RAM 测试镜像（`fastboot boot`，零写盘） |
| `muyu-gptsetup-v0.img` (+ `.json`) | 纯 RAM UEFI GPT setup（切出 `macos_nvram` + `macos_esp`，成功自动关机） |
| `menu-boot-v4.img` (+ `.json`) | 持久 `boot_a` 镜像（BootShim + 3 MiB UEFI FD + DTB，AVB NONE 封尾） |
| `menu-vendor_boot-v4.img` (+ `.json`) | 持久 `vendor_boot_a` 镜像（payload 作为平台 ramdisk fragment） |
| `SILICIUM_UEFI-<tag>.fd` (+ sha256) | 3 MiB UEFI FD（含 12 GB 高区映射、14 GiB 窗口上限、gptsetup/guard） |
| `muyu-gpu-boot-v0-fb533r.img` | v0 boot 模板（供 `compose-stagea.sh` 复用，非每日启动镜像） |
| `menu-r33-boot-v4.img` | v4 boot 模板（供 `build-persistent-menu.sh` 复用） |

**不要上传**：

- Apple IPSW / macOS 根镜像 / Data seed（由使用者本地生成，且含设备相关平台状态）
- 设备唯一芯片 ID、个人密钥、原厂分区备份（用户自行备份原厂 boot/vendor_boot/GPT）

生成上述镜像的步骤见 [`BUILD.md`](BUILD.md)，安装步骤见 [`INSTALL.md`](INSTALL.md)。
发布前建议在每台测试机上核对：

- StageA `.json` 的 `output_boot_sha256` 与实际文件一致
- `avbtool info_image` 显示 Algorithm NONE 且保留 stock props
- `menu-vendor_boot-v4.img` 的 ramdisk 与 `menu-payload.packed` 逐字节一致
