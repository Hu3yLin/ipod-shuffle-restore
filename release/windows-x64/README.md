# iPod Shuffle Restore — Windows x64

修复卡在恢复模式（**错误 1439**）的 **iPod shuffle 4（A1373 / S5L8443）**。
Windows 上 Apple 的恢复流程报 **1439**（macOS 上对应 1430），根因相同；本工具用 Apple 自己的
厂商 SCSI 命令（CDB `0xC6`）直接写入 Bootloader 与 Firmware，绕过会失败的那一步。

下载 `ipod-shuffle-restore-0.1.0-win-x64.zip` 解压即用，**单文件可执行**（静态链接，只依赖系统 DLL，
无需安装运行时或驱动）。

## 压缩包内容

| 文件 | 说明 |
|---|---|
| `ipod-shuffle-restore-win-x64-gui.exe` | 图形界面（双击运行，会自动请求管理员权限） |
| `ipod-shuffle-restore-win-x64-tui.exe` | 命令行工具（供图形界面调用，也可以单独在管理员终端里用） |
| `README.md` | 本说明 |
| `SHA256SUMS-win-x64.txt` | 两个 exe 的 SHA-256 校验值 |

两个 exe 必须**放在同一目录**。

> 系统要求：Windows 10 / 11 x64。需要**管理员权限**（Windows 的 SCSI 直通只能以管理员打开物理磁盘）。

## ⚠️ 支持范围与验证状态

| 项目 | 状态 |
|---|---|
| 设备 | **仅 iPod shuffle 4**（FamilyID 133）。其他型号一律拒绝写入 |
| 固件家族 | UpdaterFamilyID **134（1.0.1）已实机验证**（macOS 端）；**135 / 136 自动识别但未在真机验证**，风险自负 |
| 设备模式 | 需要 **WTF/SCSI 模式（USB `05ac:1303`）**，不是 DFU 模式（`05ac:1233`） |
| Windows 写入路径（SPTI） | **已实现并通过协议层测试，但尚未在 Windows 真机上完成一次写入验证** |
| 已完成验证 | Windows 上编译通过；主机侧 mock 测试 497 项断言全部通过；真实 `iPod_134.1.0.1.ipsw` 下载、SHA-256 校验、解包校验（502 项断言）通过 |

如果你在 Windows 上成功写入了一台 iPod，欢迎把日志反馈回来，以便把上面的状态改成“已实机验证”。

## 使用步骤

### 1. 让 iPod 进入 WTF/SCSI 模式（USB `05ac:1303`）

Windows 上**不需要也不要**用 Zadig / WinUSB 替换 `05ac:1303` 的驱动——那样反而会让 SCSI 通道消失。
保持 Windows 自带的 USBSTOR 驱动即可。

插上 iPod 后，如果它处于 DFU 模式（`05ac:1233`），用下面任意一种方式走一次 Apple 的恢复流程，
**直到界面报错 1439**：

- **推荐**：从 Microsoft Store 安装 **Apple Devices** 应用 → 插入 iPod → 按提示安装
  **iPod Support** 组件 → 执行一次恢复 → 等到报错 1439；
- 或者：安装**旧版本 iTunes**，插入 iPod 执行恢复 → 等到报错 1439。

**报错后不要拔线。** 此时设备停在 WTF/SCSI 模式（`05ac:1303`），可以直接运行本工具。

> 为什么？WTF 只在内存里，掉电就没了；而 `05ac:1303` 只会在 WTF 已经上传成功之后出现。

### 2. 运行图形界面

1. 双击 `ipod-shuffle-restore-win-x64-gui.exe`，在 UAC 提示中选“是”。
2. 等待“设备状态”变成 **可以恢复：设备已就绪**（会显示序列号、FamilyID、UpdaterFamilyID、匹配固件包）。
3. 点 **开始恢复** → 确认。工具会：
   - 自动从 Apple CDN 下载对应 IPSW（**默认无需手动选固件**；离线时也可点下方的“改用本地 IPSW…”），
     并做三级 SHA-256 校验；
   - 写 **Bootloader（type 1）：4096 字节/块 × 33**；
   - 写 **Firmware（type 0）：16384 字节/块 × 178**；
   - `SCSIClose` + `SCSIReset`。
4. 完成后拔下 iPod，等几秒再插回；正常情况会以 `IPOD` 卷挂载并可以播放。
5. 出问题请把日志区的日志用“保存日志…”导出后反馈。

写入过程中**不要拔线、不要断电、不要关机**，并且不要强行退出程序（界面会二次确认）。

### 3. 命令行（管理员终端）

```bat
ipod-shuffle-restore-win-x64-tui.exe info
ipod-shuffle-restore-win-x64-tui.exe info --json
ipod-shuffle-restore-win-x64-tui.exe restore --dry-run
ipod-shuffle-restore-win-x64-tui.exe restore --yes
ipod-shuffle-restore-win-x64-tui.exe restore --ipsw D:\path\iPod_134.1.0.1.ipsw --yes
ipod-shuffle-restore-win-x64-tui.exe restore --cache-dir E:\isr-cache --yes
```

- `info --quick --json`：只做 USB/SCSI 存在性探测（图形界面每 2.5 秒轮询用）。
- `restore --events`：在 stdout 输出 `ISR_EVENT {...}` 结构化事件（图形界面用）。
- 缓存目录：默认 `%LOCALAPPDATA%\ipod-shuffle-restore\`。
- 下载依赖系统自带的 `curl.exe`（Windows 10 1803+ 自带；如果 PATH 里有 Git 的 curl 也可以）。

## 常见问题

| 现象 | 处理 |
|---|---|
| `GetLastError=5` / Access is denied | 没有管理员权限：右键“以管理员身份运行”，或在管理员终端里执行 |
| `GetLastError=32` / 共享冲突 | 关闭 iTunes、Apple Devices、Apple Mobile Device Service、资源管理器里的 iPod 窗口后重试 |
| `GetLastError=121` / 超时 | 换 USB 口/数据线；确认 Bootloader 用 4096、Firmware 用 16384 块（默认值，不要改） |
| 显示 DFU 模式（`05ac:1233`） | 先走一次 Apple 恢复流程到报错 1439（见上），不要拔线再运行本工具 |
| 显示 `usb_only`（找到 1303 但没有 SCSI 接口） | 确认管理员权限；关闭占用设备的程序；重新插拔 |
| 显示 `not_flashable`（WillFlash=false） | 检查 USB 供电/数据线，直接插电脑 USB 口并先充电 |
| 写入中途失败 | 拔掉设备等 5 秒再插；不要反复 reset；若回到 DFU 模式按上面流程重新进入 WTF 模式再试 |

## 安全门槛（不会被绕过）

- 只支持 FamilyID 133（iPod shuffle 4），UpdaterFamilyID 134 / 135 / 136；
- `SysInfoExtended` 中 `WillFlash=false` 时拒绝写入；
- 三级 SHA-256：IPSW 整包 → `manifest.plist` 家族匹配 → Bootloader / Firmware 各自校验，全过才写；
- 工具**不内嵌**任何 Apple 固件，只保存 Apple CDN 地址和校验值；
- 音乐分区不会被主动格式化，但仍**建议先备份**。

## 免责声明

非官方工具，与 Apple 无关。`iPod`、`iTunes`、`Apple Devices`、`macOS` 等商标归 Apple Inc. 所有。
刷写失败可以重试，但操作不当或硬件本身有问题的风险由使用者自行承担（MIT 协议，无任何担保）。

更多技术细节见仓库内 [docs/PROTOCOL.md](../../docs/PROTOCOL.md) 与 [docs/WINDOWS_PORT.md](../../docs/WINDOWS_PORT.md)。
