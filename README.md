# iPod Shuffle Restore

[English README](README.en.md)

在 macOS 上修复卡在 **错误 1430** 的 **iPod shuffle 4（A1373 / S5L8443）**。
App 通过 Apple 自己的厂商 SCSI 协议直接写入 Bootloader 与 Firmware，不依赖 Finder / iTunes 的恢复流程。

![macOS 13+](https://img.shields.io/badge/macOS-13%2B-blue)
![Universal](https://img.shields.io/badge/universal-arm64%20%7C%20x86__64-lightgrey)
![MIT](https://img.shields.io/badge/license-MIT-green)
![Tested](https://img.shields.io/badge/tested-family%20134-success)

![恢复进行中](docs/screenshots/progress.png)

---

## 下载

到 **[Releases](https://github.com/Hu3yLin/ipod-shuffle-restore/releases/latest)** 下载：

- `iPod-Shuffle-Restore-0.1.0.dmg`：图形界面 App（内含命令行 helper）
- `ipod-shuffle-restore-0.1.0-macos.tar.gz`：仅命令行工具，适合终端用户

系统要求：**macOS 13 及以上**，通用二进制（Apple Silicon / Intel）。

安装：

1. 打开 DMG，把 `iPod Shuffle Restore.app` 拖进「应用程序」。
2. 首次打开：在「应用程序」里**右键 → 打开 → 打开**；或在「系统设置 → 隐私与安全性」里点「仍要打开」。
   本项目没有 Apple 开发者签名与公证，所以首次会被 Gatekeeper 拦一下，这是正常现象。
   如果提示「App 已损坏，无法打开」，执行：
   ```sh
   xattr -dr com.apple.quarantine "/Applications/iPod Shuffle Restore.app"
   ```
3. 不需要管理员权限、不需要关闭 SIP，也不需要安装驱动或 iTunes。

---

## 支持范围（重要声明）

| 项目 | 支持情况 |
|---|---|
| 设备型号 | **仅 iPod shuffle 4（A1373，FamilyID 133）**。其他 iPod / iPhone 一律拒绝写入 |
| 固件家族（UpdaterFamilyID） | **134（1.0.1）已实机验证**；135（1.0.2）、136（1.0.3）会按设备自报家族自动匹配，但**尚未在真机验证**，风险自负 |
| 设备模式 | 需要 WTF/SCSI 模式（USB `05ac:1303`）。DFU 模式（`05ac:1233`）需先让 Finder/iTunes 走一次恢复到报 1430 |
| 实测环境 | macOS 27.0.1（26A434，Apple Silicon），iPod shuffle 4 2GB，UpdaterFamilyID 134，固件 1.0.1 |
| 实测结果 | 写 Bootloader 33×4096 字节 + Firmware 178×16384 字节 + reset 全部成功，设备恢复正常启动与挂载 |

**免责声明**

- 这是非官方工具，与 Apple 无关。`iPod`、`iTunes`、`macOS` 等商标归 Apple Inc. 所有。
- 固件不包含在本仓库或 App 中：App 从 Apple 官方 CDN 下载 IPSW，并在写入前做 SHA-256 校验。
- 刷写只针对隐藏固件区，**不会主动格式化音乐分区**；但为防万一，**请先备份音乐**。
- 刷写失败可重试；若操作不当或设备存在硬件问题，风险由使用者自行承担（MIT 协议，无任何担保）。

---

## 它解决什么问题

典型症状：

- iPod shuffle 4 无法开机，LED 闪琥珀色灯；
- Finder / iTunes 提示「iPod 处于恢复模式，需要恢复」；
- 点恢复或刷机后报 **「无法恢复 iPod。发生未知错误 (1430)」**（或在 macOS 27 上直接报 1641 /「软件当前不可用」）；
- 设备能挂载成 `IPOD` 盘，但无法播放。

根因（在本机实测确认，详见 [docs/PROTOCOL.md](docs/PROTOCOL.md)）：

- Apple 恢复流程写 **Firmware（type 0）** 时按 **4096 字节/块**发送，设备写到偏移 `0xC000` 时返回
  `MEDIUM ERROR (03/80/00)`，Apple 恢复栈内部返回 30，界面显示 1400+30 = **1430**。
- 本工具用 Apple 自己的厂商 SCSI 命令（CDB `0xC6`）写：
  - **Bootloader（type 1）：4096 字节/块，33 块**（原始 133459 字节补零到 135168）；
  - **Firmware（type 0）：16384 字节/块，178 块**（2916352 字节）；
  - 最后 `SCSIClose` + `SCSIReset`。
- 实测参数与 Apple 自己的 `iPodUpdater.framework`（`ShroudedPod`）调用顺序一致；我们只是绕开了 macOS
  恢复流程中失败的那一步。

---

## 使用步骤

1. **备份** iPod 里的音乐（工具不格式化音乐分区，但仍建议先备份，并保证 iPod 有一定电量）。
2. 用支持数据传输的线材把 iPod shuffle 4 连接到 Mac，确保连接稳定（换线或换 USB 口都可以尝试）。
3. 打开 App，等待自动识别（或点「重新检测」）。就绪时显示绿色状态，以及序列号、FamilyID、
   UpdaterFamilyID、匹配到的固件包；不是支持的型号会明确显示「不支持」并拒绝写入。
4. 点 **「开始恢复固件」**，在确认框中确认。App 自动完成：
   - 下载 / 复用缓存中的官方 IPSW，校验整包 SHA-256、manifest、Bootloader 与 Firmware 的 SHA-256；
   - 写入 Bootloader（进度按块显示）；
   - 写入 Firmware（进度按块显示）；
   - 复位设备。
5. 成功后会显示绿色「恢复完成」。拔掉 iPod，等几秒重新插入，它应当以正常 `IPOD` 卷挂载并可播放。
6. 失败会显示红色结果与排查建议，完整日志可「复制」或「保存…」。
   先重试（必要时换线/换 USB 口）。如果重新插入后设备处于 DFU 模式，按下面 FAQ 的方法回到可写入状态再试。
   中途失败不会擦除音乐。

> 如果 App 显示 **DFU 模式（05ac:1233）**：在访达中按住 **Option** 点按「恢复」并选择对应 ipsw
> （或使用 iTunes），等它报 **1430** 之后**不要拔线**，回到 App 点「重新检测」，
> 设备会变成可恢复状态（WTF/SCSI，05ac:1303）。这一步只是在让系统把 WTF 上传到设备，
> 并不会写入你的固件。

![恢复完成](docs/screenshots/success.png)

---

## 常见问题（FAQ）

**Q：之前恢复时报 1430，这个工具能修好吗？**
A：这正是它的目标场景。1430 的根因是 type 0 用 4 KB 块写入会失败；本工具改用设备接受的 16 KB 块
写 Firmware，并使用实测成功的 Bootloader 4 KB 块参数。

**Q：显示 DFU 模式怎么办？**
A：见上面「使用步骤」的提示：用访达（Option+恢复）/ iTunes 选对应的 IPSW 走一次恢复，
到报 1430 后设备会停在 WTF/SCSI 模式，点 App 的「重新检测」即可继续。

**Q：我的机器是 135 / 136 家族，能用吗？**
A：工具会根据 `UpdaterFamilyID` 自动下载对应固件，但 135/136 没有实机验证，界面会显示
「该固件家族未实机验证」。134 是已确认可用的版本。

**Q：支持其他 iPod 吗？**
A：不支持。只支持 `FamilyID 133` 且 `UpdaterFamilyID` 为 134/135/136 的 iPod shuffle 4。
其他型号会被明确拒绝，不会写入任何数据。

**Q：会清空歌曲吗？**
A：工具只写隐藏固件区，不调用格式化。此次实测修复后原有曲库文件仍在（iTunesDB 会重建）。
但如果之前已经被 iTunes/Finder 擦除过，那部分数据无法由本工具恢复——所以请先备份。

**Q：需要管理员权限 / 关闭 SIP / 安装驱动吗？**
A：都不需要。实测普通用户通过 IOKit 的 `SCSITaskUserClient` 即可独占访问并发送厂商 SCSI 命令。

**Q：为什么首次打开提示未验证开发者 / 已损坏？**
A：App 使用 ad-hoc 签名，没有 Apple 公证。右键打开、系统设置允许，或执行
`xattr -dr com.apple.quarantine "/Applications/iPod Shuffle Restore.app"` 即可。详见「下载」一节。

**Q：为什么只支持 macOS？**
A：这个方法目前只在这台 Mac 上完成过端到端实测；Windows 存在驱动/独占访问的问题，Linux 也还没有验证过的实现。
因此 0.1.0 只发布 macOS 版本，避免提供未经证实的“修复”路径。Windows 移植的接口说明和避坑清单见
[docs/WINDOWS_PORT.md](docs/WINDOWS_PORT.md)（尚未实测，仅供参考）。

**Q：固件从哪里来？合法吗？**
A：与 iTunes/Finder 一样直接从 Apple 官方 CDN 下载，App 与仓库不内嵌任何 Apple 固件字节；
下载后校验整包以及内部两个固件的 SHA-256，校验值固定在代码中。

**Q：写入中途失败了，会变砖吗？**
A：设备仍然可以重新进入恢复流程（它本来就处于需要恢复的状态）。拔掉设备等 5 秒再插回，
按 App 的提示重试；如果回到 DFU 模式，用上面的方法让 Finder/iTunes 上传 WTF 到报 1430 后再试。
请不要在写入过程中拔线或退出 App（App 在写入期间也会阻止退出）。

---

## 工作原理（简述）

```
iPod shuffle 4 (WTF/SCSI, 05ac:1303)
        │  IOKit SCSITaskUserClient (iPodUserClientDevice)
        ▼
INQUIRY + VPD 0xC0..0xD0 → SysInfoExtended XML → UpdaterFamilyID (134/135/136)
        │
        ▼ 下载并校验 Apple IPSW → 解包 Bootloader.rb3 + Firmware.MSE
C6 90 open(type=1, len=135168) → C6 91 × 33 @4096 → C6 92 close
C6 90 open(type=0, len=2916352) → C6 91 × 178 @16384 → C6 92 close
C6 31 reset
```

- 协议细节、VPD 页布局、完整的 CDB 字节序列、逆向方法和失败样本分析见
  **[docs/PROTOCOL.md](docs/PROTOCOL.md)**。
- 工具只依赖设备自报的 `FamilyID/UpdaterFamilyID`，拒绝不匹配的固件包；写入前校验三次 SHA-256；
  界面会展示确认信息，全程有步骤进度与可保存日志。

---

## 从源码构建

需要 Xcode 命令行工具（`swiftc`、`codesign`、`hdiutil`）与系统自带 `curl`。

```sh
git clone https://github.com/Hu3yLin/ipod-shuffle-restore.git
cd ipod-shuffle-restore

make                 # 构建命令行工具 ipod-shuffle-restore 并跑单元测试
make app             # 构建 App（arm64 + x86_64）、ad-hoc 签名并打包 dist/*.dmg 与 CLI 压缩包
make test-full IPSW=/path/to/iPod_134.1.0.1.ipsw   # 额外用真实 IPSW 验证解包与校验
```

产物：

```
build/iPod Shuffle Restore.app
dist/iPod-Shuffle-Restore-0.1.0.dmg
dist/ipod-shuffle-restore-0.1.0-macos.tar.gz
```

### 命令行用法

App 内部自带同一个 helper，也可以单独使用：

```sh
ipod-shuffle-restore info              # 只读查看设备状态
ipod-shuffle-restore info --json       # 输出 JSON（App 使用）
ipod-shuffle-restore info --quick      # 只枚举 USB/SCSI 设备，不占用设备
ipod-shuffle-restore restore --dry-run # 探测、下载校验、打印计划，不写入
ipod-shuffle-restore restore           # 交互确认后写入并复位
ipod-shuffle-restore restore --yes     # 非交互确认（高级用户）
```

常用选项：`--ipsw PATH`（使用本地未修改的官方 IPSW）、`--cache-dir DIR`、
`--chunk1 N` / `--chunk0 N`（默认 4096 / 16384，实测值，非必要不要改）、
`--events`（给 GUI 输出 `ISR_EVENT {...}` 进度事件）。

---

## 测试与验证

- `make test`：**497 项**主机侧断言，全部通过。不需要 iPod。
  - SHA-256 / CRC-32 测试向量；
  - XML plist 解析；
  - ZIP（stored + deflate）解包与 CRC；
  - mock SCSI 传输下，逐字节核对 Bootloader 33×4096、Firmware 178×16384 的完整 CDB 序列、
    数据补齐、复位命令，以及 type 0 在 `0xC000` 失败时的错误处理；
  - VPD `0xC0` 索引 + `0xC2..` 分页拼接成 SysInfoExtended 的解析。
- `make test-full IPSW=...`：额外对真实 `iPod_134.1.0.1.ipsw` 做整包校验、manifest 解析、
  Bootloader/Firmware 解包与 SHA-256 校验（**502 项**断言全部通过）。
- 实机记录（2026-12-20）：iPod shuffle 4，2GB，UpdaterFamilyID 134，固件 1.0.1 上，
  先写 Bootloader 33 块全部成功，再写 Firmware 178 块全部成功，reset 后设备重新以 `IPOD` 卷挂载、正常播放。
  （README 截图为演示数据，序列号已脱敏。）

## 目录结构

```
app/            SwiftUI 界面源码与 Info.plist
src/            C 核心：SCSI/IOKit、协议、IPSW 下载解包校验、CLI
include/        isr.h 与 puff.h（zlib license）
docs/           PROTOCOL.md 与界面截图
tests/          单元测试与 fixture
scripts/        build_app.sh（打包 DMG）、make_icon.py（生成图标）
assets/         AppIcon.icns
.github/        CI workflow
Makefile
```

## 致谢 / 参考

- 协议来自对 macOS 内置 `iPodUpdater.framework` 的反汇编与真机验证。
- VPD 页格式参考了 libgpod / RockWheel 等开源项目的公开实现。
- DEFLATE 解压使用 Mark Adler 的 **puff**（zlib license）。
- 感谢所有在论坛/社交媒体上记录 1430 现象的人，让这个问题有迹可循。

## License

[MIT](LICENSE) © 2026 Hu3yLin。Apple、iPod、iTunes、macOS 是 Apple Inc. 的商标；本项目与 Apple 无关。
