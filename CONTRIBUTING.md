# 参与共建（CONTRIBUTING）

感谢你对小米平板 7 Pro（`muyu`）macOS 移植项目的关注。这是一个完全开放的
协作项目：代码、驱动、设备树、构建脚本、文档与真机测试反馈都在共建范围内。
动手之前请先读 [`README.md`](README.md) 与 [`docs/STATUS.md`](docs/STATUS.md)，
了解当前已验证与未验证的边界。

## 1. 你可以贡献什么

- **代码与驱动**：`drivers/`、`package/`、`kits/` 下的板级组件；XNU 设备层
  补丁（`patches/xnu-27/`）；UEFI 与 DarwinBoot 补丁（`patches/uefi/`）。
- **构建与组包**：`scripts/`、`scripts/macos/` 下的构建、镜像组包与校验脚本。
- **真机测试与反馈**：在 `muyu` 上复现、验证、报告问题。硬件项目的很多结论
  只能由真机给出——一份带日志和截图的测试报告与一段代码同样有价值。
- **文档**：[`docs/`](docs/) 下的构建、安装、状态文档；纠错与补充永远欢迎。

## 2. 环境准备

完整构建流程见 [`docs/BUILD.md`](docs/BUILD.md)。要点：

- macOS 26+ / Xcode 26.x；`brew install llvm lld dtc mtools python@3.12`。
- 本仓库是 UniXNU format-2 设备仓库，需要配套 UniXNU 框架树与 Mu-Silicium
  UEFI 树；框架/UEFI 的本地差异以 `patches/framework/`、`patches/uefi/` 为准。
- 依赖 commit 全部固定在 `feeds.toml` 与 `unixnu.lock`，不要私自改动 pin；
  确需升级时，pin 与补丁计数要在同一个提交里一起动，并在 PR 里说明理由。
- 专有固件（GPU 三件套、触控、VPU）按 [`proprietary-files.txt`](proprietary-files.txt)
  的 sha256 从设备自身分区提取，**不随仓库分发**，也不要提交到任何地方。

## 3. 补丁与代码约定

- **设备层 XNU 补丁**放在 `patches/xnu-27/`，并逐项追加到同目录 `series`
  文件。CI 会校验 series 与 `*.patch` 一一对应、无重复；漏登记会直接红。
- **框架本地差异**放 `patches/framework/`，**UEFI/DarwinBoot 差异**放
  `patches/uefi/`。这些是"构建树需要打什么"的记录，保持与脚本引用一致。
- `drivers/` 下 vendored 组件（Adreno740、GopFramebuffer、AdrenoMetal、
  QcomIris 等）保留各自 LICENSE；改动它们时遵守上游许可，不要把专有代码
  混入。
- 换行符由 [`.gitattributes`](.gitattributes) 统一为 LF；`.patch` 文件关闭
  whitespace 检查，手写补丁时注意不要引入尾随空格污染。
- 提交信息用英文祈使句，可带 `fix:` / `docs:` / `feat:` 前缀，例如
  `fix: accept letterboxed swaps in validateSwap`。一个提交只做一件事。

## 4. CI 会检查什么

每次 push 与 PR 都会跑 [`.github/workflows/ci.yml`](.github/workflows/ci.yml)：

1. **结构校验**：`board.toml` / `feeds.toml` / `unixnu.lock` 可解析、板名与
   OS profile 正确、`series` 与补丁文件一致、本地 feed 源存在、defconfig 存在。
2. **脚本语法**：`scripts/macos/*.sh` 过 `bash -n`，全部 `*.py` 过
   `python3 -m py_compile`。
3. **公开仓库卫生**：文本文件里不允许出现主机家目录路径（`/Users/<x>`、
   `C:\Users\<x>`）。这一条同时保护你和所有贡献者——**不要在任何提交里
   写入个人路径、设备序列号、芯片 ID、账号或令牌**。

PR 请保持 CI 全绿；本地可以先跑：

```sh
python3 -m py_compile $(find scripts -name '*.py')
for s in scripts/macos/*.sh; do bash -n "$s"; done
```

## 5. 真机测试与反馈规范（重要）

本项目所有真机操作都遵守 [`docs/INSTALL.md`](docs/INSTALL.md) 的安全红线，
反馈问题时请同样遵守：

- **纯 RAM 优先**：日常验证一律用 `fastboot boot` 启动 StageA 镜像，零写盘。
  涉及写分区（`boot_a`/`vendor_boot_a`/GPT）的结论必须单独标注，且先取得
  仓库维护者同意。
- **不要分享设备唯一标识**：芯片 ID、序列号、UDID 等一律不出现在 issue、
  PR、日志截图与 Release 资源里。贴日志前通读一遍。
- **不要上传 Apple/厂商二进制**：IPSW、根镜像、Data seed、原厂分区备份、
  GPU/触控固件都属于使用者本地产物。
- fastboot 用 34.0.5（v37 的 `flash` 会先执行不兼容的 `fetch super`）；
  电量 ≥ 3700 mV 再启动。

### 测试报告模板

```text
设备：muyu（小米平板 7 Pro），内存 12 GB / 其他
BL：unlocked=yes，当前 slot：a
镜像：<名称> sha256=<前 12 位即可>
启动参数：<完整 bootargs 或菜单项>
结果：进入桌面 / 卡在第 X 步 / panic
最后日志：<原样贴出，可截断，确认无个人标识>
截图/录屏：<可选>
备注：<温度、外设、是否重复出现>
```

## 6. Issue 与 PR

- Bug 报告用 **Bug report** 模板，功能请求用 **Feature request** 模板，
  真机验证结果用 **Test report** 模板（见 [.github/ISSUE_TEMPLATE/](.github/ISSUE_TEMPLATE/)）。
- PR 描述请写清：改了什么、为什么、如何验证（QEMU 预检/真机/仅静态检查），
  以及是否影响 `series`、pin 或文档。
- 涉及硬件行为的改动，请尽量附上真机日志或说明"未上机"。

## 7. 许可

提交即同意你的贡献以 **BSD-2-Clause-Patent**（与仓库主体一致）发布；
vendored 组件按其各自许可处理。Apple、Qualcomm、小米的固件与系统镜像
版权归各自权利人，本仓库只接收补丁、驱动源码与脚本，不接收专有二进制。