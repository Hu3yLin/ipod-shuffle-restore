# iPod shuffle 4（S5L8443）固件写入协议与排障记录

本文记录 `ipod-shuffle-restore` 所依据的协议、根因分析和实测数据。所有结论都来自
一台 **iPod shuffle 4（A1373，2 GB，UpdaterFamilyID 134，固件 1.0.1）** 在 macOS 27.0.1
（Apple Silicon）上的实际修复过程；标注「未实测」的内容请勿当成已验证事实。

---

## 1. 结论摘要

| 项目 | 结论 |
|---|---|
| 设备 USB ID | 正常/WTF/SCSI 模式 `05ac:1303`；DFU 模式 `05ac:1233` |
| 硬件家族 | FamilyID **133**；UpdaterFamilyID **134 / 135 / 136** 对应三个硬件 revision |
| 写入通道 | Apple 厂商 SCSI CDB `0xC6`（`iPodUpdater.framework` 中的 `ShroudedPod`） |
| 需要写入的对象 | `Bootloader.rb3`（type 1）与 `Firmware.MSE`（type 0） |
| 本次成功参数 | Bootloader：**4096 字节/块 × 33**；Firmware：**16384 字节/块 × 178**；随后 reset |
| 1430 的直接原因 | 写 **Firmware(type 0)** 时若按 **4096 字节/块** 发送，写到偏移 `0xC000` 处设备返回 `MEDIUM ERROR (03/80/00)`；Apple 恢复流程内部返回 30，界面显示 1400+30=**1430**（macOS）；Windows 上 Apple Devices / iTunes 报同一错误的编号是 **1439** |
| 为什么 Finder 恢复不行 | 除了上面的块大小问题，macOS 27 的 DFU 反查表里没有 iPod 条目（无 Option 自动恢复会以 1641 死在开始前）；按住 Option 手动选 ipsw 可把 WTF 传上去并把 Bootloader 写到 100%，随后仍会在 type 0 处 1430 |

---

## 2. 设备身份：INQUIRY 与 SysInfoExtended（VPD）

标准 SCSI `INQUIRY`（6 字节 CDB `12 00 00 00 24 00`）返回：

```
Vendor:   "Apple   "
Product:  "iPod            "
Revision: "2.70"
```

### 2.1 VPD 页结构

`INQUIRY` 带 EVPD=1（`12 01 <page> 00 FF 00`，allocation length 255）读取 Apple 私有 VPD 页：

1. **页 `0xC0`** 返回一个索引列表。响应头 4 字节：
   - `[0]` = 0x00（direct access device）
   - `[1]` = 0xC0
   - `[2..3]` = 大端 payload 长度（本机为 15）
   - `[4..]` = 支持的页号，本机为 `0xC2 .. 0xD0`（共 15 页）。

2. **页 `0xC2..0xD0`** 每页返回一段 XML。响应头同样是 4 字节：
   - `[0]` = 0x00
   - `[1]` = 页号
   - `[2..3]` = 大端 payload 长度（每页最多 251 字节；本机前 14 页 payload 都是 248 字节，最后一页 119 字节）
   - `[4..]` = SysInfoExtended XML 的一段。

   把 15 页的 payload 顺序拼接，去掉每页 4 字节头，正好得到 **3591 字节** 的
   `SysInfoExtended` XML plist。

`ipod-shuffle-restore` 的 `s5l_probe()` 按上述方式组装并解析，只依赖其中的几个键：

```xml
<key>FamilyID</key><integer>133</integer>
<key>UpdaterFamilyID</key><integer>134</integer>
<key>SerialNumber</key><string>…</string>
<key>BuildID</key><string>1.0.1</string>
<key>FWPartSize</key><integer>4096</integer>
<key>PowerInformation</key><dict>
  <key>WillFlash</key><true/>
  <key>USB</key><true/>
</dict>
```

- `UpdaterFamilyID` 是选择固件包的**唯一依据**（不能靠 USB bcdDevice、产品名或机身型号判断，
  A1373 覆盖 2010/2012/2015 三代）。
- `WillFlash` 为 `false` 时工具拒绝写入。

---

## 3. Apple 厂商 SCSI 命令（CDB `0xC6`）

CDB 固定 **16 字节**。子命令在 byte 1：

| CDB 布局 | 含义 |
|---|---|
| `C6 90 <type:u8> <length:u32 BE @3..6> …` | **SCSIOpen**：打开某类固件流，`length` 是即将写入的总字节数（含补齐） |
| `C6 91 <blocks:u16 BE @2..3> …` + data-out | **SCSIDownload**：写一块，数据长度 = `blocks × 4096` 字节 |
| `C6 92 …` | **SCSIClose**：提交/关闭当前流 |
| `C6 31 …` | **SCSIReset**：复位设备 |

`type` 取值：

| type | 对象 | 说明 |
|---|---|---|
| 1 | Bootloader（`Bootloader.rb3`） | 实测必须用 4096 字节/块 |
| 0 | Firmware（`Firmware.MSE`） | 实测必须用 16384 字节/块（或更大，4096 的倍数） |
| 2 | SysCfg | Apple 代码中有此类型；本机未使用；type ≥ 2 打开时返回 sense `09/26/02`（Invalid field in parameter list） |

### 3.1 4.43% 的来历

`iPodUpdater.framework` 的 `-[ShroudedPod updateFirmware:andFormat:]` 调用链是：

```
updateFirmwareType:type=1（0% → 4.43%）
updateFirmwareType:type=0（4.43% → 100%）
SCSIReset
```

`135168 / (135168 + 2916352) = 4.43%`。也就是说 Apple 自己也是：
**先 type 1（Bootloader，135168 字节 = 33 × 4096），再 type 0（Firmware，2916352 字节 = 178 × 16384）**。
日志里的 `wrote Bootloader: 135168 complete: 100.000000% (0.044295%)` 正好对应这个比例。

### 3.2 关键发现：type 0 的块大小限制

对 type 0 用不同块大小进行测试（数据内容是 `Firmware.MSE`）：

| 块大小（blocks 字段） | 结果 |
|---|---|
| 4096（blocks=1） | 第 13 块（offset `0xC000` = 49152）失败，sense `03/80/00`（MEDIUM ERROR, vendor specific）|
| 4096 写全 0 数据 / 写不同长度 | 仍在 offset `0xC000` 失败 → 不是数据内容或 alignment 问题 |
| 16384（blocks=4） | **178/178 全部 GOOD** |
| 32768（blocks=8） | 也能成功（额外测试） |

type 1（Bootloader）则相反，**4096 字节/块稳定 33/33 成功**。

Bootloader 原始大小 **133459** 字节不是 4096 的整数倍；写入前要补零到 **135168**（33 × 4096），
并且 **SCSIOpen 的 length 也使用补齐后的 135168**。补零部分的最后一个块必须发满 4096 字节。
（最初用 133459 原始长度发送或按 4K 未对齐的假设被实测排除；补齐后的数据被设备接受。）

### 3.3 一次成功写入的完整 CDB 序列（本机实测）

```
# ---- Bootloader：type 1 ----
C6 90 01 00 02 10 00 00 00 00 00 00 00 00 00 00   open(type=1, len=0x21000=135168)
C6 91 00 01 ... × 33                             每块 4096 字节（data-out）
C6 92 ...                                         close
# ---- Firmware：type 0 ----
C6 90 00 00 2C 80 00 00 00 00 00 00 00 00 00 00   open(type=0, len=0x2C8000=2916352)
C6 91 00 04 ... × 178                            每块 16384 字节（data-out）
C6 92 ...                                         close
# ---- 复位 ----
C6 31 ...                                         reset
```

每次写完都必须 `SCSIClose`，最后 `SCSIReset`。成功标志：写完 reset 后拔插设备，
设备不再停留在 1233/1303 恢复形态，而是正常以 `IPOD` 卷挂载、可以播放。

---

## 4. macOS 宿主实现要点（IOKit）

在 macOS 上通过 `SCSITaskUserClient` 向 iPod 发送原始 CDB：

1. **匹配服务**：`IOServiceGetMatchingServices` 匹配属性
   `kIOPropertySCSITaskDeviceCategory = "iPodUserClientDevice"`
   （实际节点是 `com_apple_driver_iPodSBCNub`，`IOUserClientClass = SCSITaskUserClient`）。
   注意 Apple 文档里常见的 `SCSITaskUserClientDevice` 是**错的**。
2. `IOCreatePlugInInterfaceForService` →
   `QueryInterface(kIOSCSITaskDeviceInterfaceID)` →
   `ObtainExclusiveAccess` → `CreateSCSITask`。
3. **必须复用同一个 SCSITask**：每条命令前调用 `ResetForNewTask(task)`。
   早期实验里每块都 `CreateSCSITask` 新任务，到第 ~15 块开始返回 `NULL`，
   看起来像「设备在第 15 块失败」，实际是 user client 句柄泄漏。
4. 每条命令：
   `SetCommandDescriptorBlock(task, cdb, 16)`；
   有数据时 `SetScatterGatherEntries(task, &sge, 1, len, dir)`；
   `SetTimeoutDuration(task, 60s)`；`ExecuteTaskSync(task, &sense, &status, &transferred)`。
   成功条件：`kr == kIOReturnSuccess && status == kSCSITaskStatus_GOOD`。
5. 权限：实测**不需要 root**，普通用户即可 `ObtainExclusiveAccess`；卷处于挂载状态也可以写入。
   但 iTunes/Finder 正在占用设备时可能拿不到独占访问，关闭它们的恢复提示后重试即可。
6. 写完后 `ReleaseExclusiveAccess` / `Release`。

在本次成功流程里，三个步骤（写 Bootloader、写 Firmware、reset）是**分别重新打开用户客户端**完成的，
工具也保留了这一行为（每个 stage 重新 open/close socket 一次），与实测成功的操作完全一致。

---

## 5. 固件包与校验

三个官方 IPSW 的结构完全相同：`manifest.plist` + `Firmware.MSE` + `Bootloader.rb3`（zip/deflate）。
下表数值均来自本机实际下载、解包并核对：

| UpdaterFamilyID | 版本 | IPSW 文件名 | IPSW 大小 | IPSW SHA-256 | Bootloader 大小 / SHA-256 | Firmware 大小 / SHA-256 | 实测状态 |
|---|---|---|---|---|---|---|---|
| 134 | 1.0.1 | `iPod_134.1.0.1.ipsw` | 1811475 | `99e7cb085185f947d8120a5c281cee601383b7a44dd30b22dd7890a5a360da9e` | 133459 / `e0c56eed041663a8bd96eae2d2dad2fb5af3ab28f2d096646b62999182e3a133` | 2916352 / `a382e9a0add840cc129bb7bf966d7d924ddc33b11f81cb4e28a138ea5861996e` | **已实机验证** |
| 135 | 1.0.2 | `iPod_135.1.0.2.ipsw` | 1813224 | `efe260482e82d40e3c53157fa14b985e94db880f0572f8ef04404be6b3b5cf30` | 134003 / `be2fcb360d22adbcfb72cf80b3afce19f48b3b976f9fc61cb6df105f3ab9e952` | 2916352 / `313ee3b5a47f5e763b9ddddbd48f64768c610db6ac6f975ea36e74c22890ae81` | 未实机验证 |
| 136 | 1.0.3 | `iPod_136.1.0.3.ipsw` | 1813485 | `8d36f4ad0dd825b218268bce5648d24b8fc1a8ac6457a838b7a326c8d2824b53` | 134099 / `fc8020a4bea4c90888de6d2294db8197656dab53475046569c667332895d358e` | 2916352 / `9aab06ba57daf5418fd48c3f4058ab117a41e0328a3487ac29cfa1ad6298956f` | 未实机验证 |

Apple CDN 地址（App 从这些地址直接下载，仓库不包含固件）：

- 134：`https://appldnld.apple.com/iPod/SBML/osx/bundles/061-9471.20101102.NbU7y/iPod_134.1.0.1.ipsw`
- 135：`https://appldnld.apple.com/iPod/SBML/osx/bundles/041-6857.20121203.D0c4r/iPod_135.1.0.2.ipsw`
- 136：`https://appldnld.apple.com/ipod/sbml/osx/bundles/031-17484-20150205-77E7B2BE-AC97-11E4-9C3C-8BC5C351B811/iPod_136.1.0.3.ipsw`

三代的 `manifest.plist` 中 `FamilyID` 均为 133，`UpdaterFamilyID` 各自为 134/135/136，
`BootloaderName = Bootloader.rb3`，`FirmwareName = Firmware.MSE`。

工具在写入前做三级校验：

1. IPSW 整包大小与 SHA-256；
2. `manifest.plist` 的 FamilyID/UpdaterFamilyID 与设备自报值一致；
3. 解出的 `Bootloader.rb3` 和 `Firmware.MSE` 分别校验大小与 SHA-256。

只要有一项不符合就拒绝写入。

---

## 6. iPhone/iPod 恢复流程的背景（为什么会 1430）

- 正常 Apple 恢复流程为：DFU（`05ac:1233`）→ 上传 WTF 恢复镜像 → 设备进入 `05ac:1303` 的
  WTF/SCSI 模式 → 用 `ShroudedPod` 写 Bootloader(type 1) 与 Firmware(type 0) → reset。
- macOS 27 上 Finder/AMPDevices 的恢复存在两个坑：
  1. DFU 反查表（`MobileDeviceReverseDFUProductTypeIDs`）里没有 iPod，
     不手动选 ipsw 的恢复会直接以 **1641** 失败，连 WTF 都不会上传。
     按住 **Option** 点「恢复」手动选择对应 ipsw 可以走到上传 WTF 并把 Bootloader 写到 100%，
     但下一条 type 0 仍会失败。
  2. 即使走 iTunes/恢复流程，type 0 按 4096 字节块写入也会在 `0xC000` 处 MEDIUM ERROR →
     Apple 内部返回 30 → 界面显示 **1430**。
- 因此本工具不重走 Apple 的恢复状态机，而是等设备已经进入 WTF/SCSI 模式（1303）后，
  直接发 CDB `0xC6` 完成 type 1 + type 0 + reset。
- 如果设备重新插上后处于 DFU（1233），说明 WTF 不在设备上（WTF 只存在于 RAM，掉电即失效）。
  需要先用 Finder/iTunes 做一次「Option 恢复」把 WTF 上传到报 1430，设备就会留在 1303 模式，
  然后立刻使用本工具（不需要拔线）。

### 为什么 1430 会看到「Bootloader 写完了才报错」

从 `iPodUpdater` 日志可以确认：

```
STATUS wrote Bootloader: 133459 complete: 100.000000% (0.043760%)
ERROR SCSI ... status 2 ...
ERROR PrintSenseString Key: $03, ASC: $80, ASCQ: $00   ← MEDIUM ERROR
ERROR SCSIDownload returned e00002bc → RestoreUpdatePod:486 Returning 30
```

即 Apple 自己也是先写完 Bootloader，然后在 Firmware(type 0) 的第一批块上失败。
Bootloader 写进去了但 Firmware 没写全，iPod 仍然不能启动 → 重新插拔后表现为 1430/恢复模式。

---

## 7. 逆向来源与方法（可复现）

- 目标：macOS 自带（dyld shared cache 内）的 `iPodUpdater.framework`，ObjC 方法名齐全，
  其中 `ShroudedPod` 封装了全部厂商 SCSI 命令。
- 方法：写一个 `dlopen(".../iPodUpdater.framework")` 后 `sleep` 的 holder 进程，
  `lldb -b -p <pid>` attach →
  `image lookup -rn updateFirmware` 列出符号 →
  `disassemble -n "-[ShroudedPod SCSIDownload:type:startPercent:endPercent:]"` 等；
  `SCSIClose`/`SCSIReset` 的 CDB 常量在 `__TEXT` 常量池中，用 `memory read` 读出
  （`c6 92 00 00…`、`c6 31 00 00…`）。
- 反汇编得到的调用链：
  - `-[ShroudedPod SCSIOpen:length:]` → `C6 90 …`
  - `-[ShroudedPod SCSIDownload:type:startPercent:endPercent:]` → `C6 91 …` 循环
  - `-[ShroudedPod SCSIClose]` → `C6 92 …`
  - `-[ShroudedPod SCSIReset]` → `C6 31 …`
  - `-[ShroudedPod updateFirmwareType:withFirmware:startPercent:endPercent:]`
  - `-[ShroudedPod updateFirmware:andFormat:]`（先 type 1 再 type 0，最后 reset）

VPD 页格式参考了 libgpod / RockWheel 等开源实现的公开文档与代码（页 `0xC0` 索引 + `0xC2..`
分块），本项目中的解析代码为独立重写。

---

## 8. 尚未解决 / 未验证的问题

- **type 0 为什么拒绝 4096 字节块**：设备在 offset `0xC000` 返回 MEDIUM ERROR 的具体固件原因未知；
  工具只是绕过了它（用 16384 字节/块）。不要在没有备份/救砖手段时实验其他块大小。
- **135 / 136**：协议和包结构与 134 相同，但未在对应硬件上实测。工具根据 `UpdaterFamilyID`
  自动匹配并会在界面标注「未实机验证」，风险自负。
- **DFU → WTF 上传**：工具不负责上传 `WTF.x1233.RELEASE.dfu`（146579 字节），
  需要由 Finder/iTunes 完成这一步。这样做是为了保证只使用已实测成功的写入路径。
- **Windows / Linux**：Windows 已提供 CLI + GUI（`release/windows-x64/`，SPTI 传输层），但**真机写入尚未验证**，详见 [`WINDOWS_PORT.md`](WINDOWS_PORT.md)；Linux 暂不支持。
- **Windows 的对应报错是 1439**：根因与修复方式与 macOS 的 1430 相同，仅 Apple 恢复应用的错误编号不同。
- **未公证**：App 是 ad-hoc 签名，首次打开需右键「打开」或在系统设置中允许。

---

## 9. 给实验者的忠告

- 不要在同一个进程里为每个块新建 `SCSITask`（见 §4）。
- 不要用 4096 块写 type 0；不要用未补零的 Bootloader 长度开流。
- 不要在 type 0 失败后直接继续写或反复 reset；拔掉设备等几秒再插，或按 §6 重新进入 WTF 模式。
- 目前没有其他 iPod 型号能套用这套 CDB 的证据；工具显式拒绝 `FamilyID != 133` 的设备。
- Apple 固件版权归 Apple；本仓库只保存 URL 和校验值，不保存任何固件字节。
