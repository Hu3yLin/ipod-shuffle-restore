# Changelog

## 0.1.0 — Windows x64 移植（2026-12-27）

- 新增 Windows SPTI 传输层 `src/scsi_windows.c`（`IOCTL_SCSI_PASS_THROUGH_DIRECT`）：
  `PhysicalDrive` 枚举 + INQUIRY 识别 Apple iPod、SetupAPI 枚举 DFU/USB 设备、管理员权限检查。
- `src/util.c` / `src/main.c` / `src/ipsw.c` 新增 Windows 平台适配：
  `CreateProcessW` 启动 `curl.exe`、`_mkdir` 递归建目录、`%LOCALAPPDATA%\ipod-shuffle-restore` 缓存、
  `isatty` 与 UTF-8 控制台输出。
- 新增 Win32 图形界面 `src/gui_windows.c`（内嵌 requireAdministrator + Common Controls v6 清单，
  DPI 感知布局，通过 `info --json` / `restore --events` 驱动 CLI helper）：设备状态卡、
  两级进度条、实时日志（复制/保存）、可选本地 IPSW、写入期间阻止退出。
- 新增 Windows 构建：`Makefile.win`、`scripts/build_windows.sh`、`assets/windows/`（清单与资源）。
- 新增发布目录 `release/windows-x64/`：静态链接的 `ipod-shuffle-restore-win-x64-gui.exe` 与
  `ipod-shuffle-restore-win-x64-tui.exe`、使用说明、`SHA256SUMS-win-x64.txt`。
- 文档：补充 Windows 使用路径（Apple Devices 应用 / Microsoft Store 或旧版 iTunes 恢复到报
  **错误 1439**），并在 CLI/GUI 中把 Windows 的报错编号与 macOS 的 1430 区分开。
- 验证：Windows 上 497 项 mock 断言全部通过；真实 `iPod_134.1.0.1.ipsw` 的 502 项断言
  （含 `curl.exe` 自动下载）全部通过。**SPTI 真机写入仍未验证**。

## 0.1.0 — 2026-12-27

首个公开版本。

- 图形界面 App「iPod Shuffle Restore」（SwiftUI，macOS 13+，arm64 + x86_64 通用二进制，DMG 分发）。
  - 自动识别 iPod shuffle 4 与 WTF/SCSI 状态，展示序列号、FamilyID、UpdaterFamilyID、匹配固件包；
  - 支持范围声明与未验证家族提示；不支持的型号一律拒绝写入；
  - 下载/缓存 Apple 官方 IPSW 并做三级 SHA-256 校验；
  - 四步进度（准备固件 / 写 Bootloader / 写 Firmware / 复位）+ 可复制/保存的实时日志；
  - 成功/失败结果卡与排查建议；写入期间阻止退出 App。
- 命令行工具 `ipod-shuffle-restore`：`info`（`--json` / `--quick`）与 `restore`
  （`--dry-run` / `--ipsw` / `--cache-dir` / `--yes` / `--events`）。
- 协议与逆向细节见 `docs/PROTOCOL.md`。
- 实测：UpdaterFamilyID 134（固件 1.0.1）在 macOS 27.0.1 上完成 33×4096 + 178×16384 写入与复位。
  135 / 136 自动匹配但尚未实机验证。
- 测试：497 项主机侧断言；使用真实 `iPod_134.1.0.1.ipsw` 时 502 项断言全部通过。
