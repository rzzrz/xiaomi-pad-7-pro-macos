## 这个 PR 做了什么

（一段话：改了什么、为什么）

## 变更类型

- [ ] 设备层 XNU 补丁（`patches/xnu-27/`，已同步登记 `series`）
- [ ] 框架本地差异（`patches/framework/`）
- [ ] UEFI / DarwinBoot 差异（`patches/uefi/`）
- [ ] 驱动 / 板级组件（`drivers/`、`package/`、`kits/`）
- [ ] 构建 / 组包脚本（`scripts/`）
- [ ] 配置 / pin（`board.toml`、`feeds.toml`、`unixnu.lock`、defconfig）
- [ ] 文档

## 如何验证

- [ ] 仅静态检查（bash -n / py_compile / CI 绿）
- [ ] QEMU 预检
- [ ] 真机（muyu）验证：方式（纯 RAM / 写分区）、镜像 sha256、关键日志
- [ ] 未上机（请说明原因）

## 检查清单

- [ ] `series` 与 `patches/xnu-27/*.patch` 一一对应（如适用）
- [ ] pin 变更与补丁计数在同一提交内一起更新（如适用）
- [ ] 无个人路径 / 芯片 ID / 序列号 / 账号 / 令牌 / 专有二进制
- [ ] vendored 组件改动遵守其各自 LICENSE
- [ ] 文档（README / docs/STATUS.md）已按需更新