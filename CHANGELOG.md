# Changelog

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
