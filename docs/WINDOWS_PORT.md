# Windows 移植交接文档（iPod Shuffle Restore）

> 目标：在 Windows 上实现与本仓库 macOS 版**同等行为**的工具（先 CLI，后 GUI），
> 只做已实测成功的写入路径：WTF/SCSI 模式（USB `05ac:1303`）下通过 Apple 厂商 SCSI CDB `0xC6`
> 写 Bootloader + Firmware + reset。
>
> **状态说明**：macOS 版已在真机（iPod shuffle 4，2GB，UpdaterFamilyID 134，固件 1.0.1）上验证通过；
> Windows 版**尚未有实测通过的实现**。本文件是移植说明和避坑清单，不是“已验证结论”。
> Windows 端请保持本仓库的安全门槛，不要把未验证的路径标成“已支持”。
>
> **实现进度（已完成的代码部分）**：
>
> | 内容 | 位置 | 状态 |
> |---|---|---|
> | SPTI 传输层（6 个 `scsi_*` 函数） | `src/scsi_windows.c` | 已实现、已编译，**未真机验证** |
> | 平台适配（`CreateProcessW`/`mkdir_p`/`isatty`/缓存目录） | `src/util.c`、`src/main.c`、`src/ipsw.c` | 已实现 |
> | Windows CLI（`info`/`restore`/`--json`/`--events`） | `src/main.c` + `src/scsi_windows.c` | 已构建 |
> | Windows 图形界面（Win32，调用 CLI helper） | `src/gui_windows.c` | 已构建并做过界面/协议烟雾测试 |
> | 构建脚本 | `Makefile.win`、`scripts/build_windows.sh` | 可用（MinGW-w64 / w64devkit） |
> | 发布产物 | `release/windows-x64/`（静态 exe + 说明 + SHA256SUMS） | 已生成 |
>
> 已跑通的验证（GCC 16.2 / w64devkit，x86-64）：
> - `tests/test_core.exe`：497 项 mock 断言全部通过；
> - `test-full` + 真实 `iPod_134.1.0.1.ipsw`：502 项断言全部通过（含 `curl.exe` 自动下载、三级 SHA-256 校验）；
> - GUI 启动、轮询 `info --quick --json`、DPI 缩放布局均已实机（本机）检查；
> - **尚未完成**：在 Windows 真机上连 iPod 做 `info` 只读验证与一次完整写入（见 §7）。
>
> 注意：Windows 上 Apple 的恢复流程报的是 **错误 1439**（macOS 是 1430），根因与修复方式相同。

---

## 1. 需要做什么（范围）

只移植**传输层**并补上 Windows 的平台适配，协议与校验逻辑全部复用：

| 文件 | macOS 版作用 | Windows 端处理 |
|---|---|---|
| `src/scsi_macos.c` | IOKit `SCSITaskUserClient`（`iPodUserClientDevice`） | **重写**为 Windows SPTI 后端（见 §2） |
| `src/s5l.c` | INQUIRY / VPD 读取、CDB `0xC6` 协议、流写入/校验/补齐 | **直接复用** |
| `src/ipsw.c` | Apple 固件目录、下载、SHA-256 校验、解包校验 | 复用；`curl.exe` 调用与文件操作按 §4 适配 |
| `src/zip.c` / `src/inflate.c` / `src/sha256.c` / `src/crc32.c` / `src/plist.c` | 纯 C，无平台依赖 | 直接复用 |
| `src/main.c` | CLI（`info` / `restore`，`--json` / `--events`） | 复用；`isatty` 等少量 POSIX 调用需适配 |
| `src/util.c` | `fork/execvp`、`mkdir_p` 等 | `run_program` 改 `CreateProcessW`；其余按 §4 适配 |
| `tests/test_core.c` | 主机侧 mock 测试（无需设备） | **直接复用**，用于验证 Windows 协议层与参数 |

移植后两个平台应产出**完全相同的 CDB 序列**（见 §3、`tests/test_core.c` 的断言）：

- Bootloader（type 1）：**4096 字节/块 × 33**（原始 133459 → 补零 135168，`SCSIOpen` 的 length 填 135168）；
- Firmware（type 0）：**16384 字节/块 × 178**（2916352 字节）；
- 每次写完 `SCSIClose`，最后 `SCSIReset`。

---

## 2. Windows 传输层：SPTI 实现指南

### 2.1 需要的 API

Windows 对上文的 USB 大容量存储设备提供标准 SCSI pass-through：

```c
#include <windows.h>
#include <winioctl.h>
#include <ntddscsi.h>

IOCTL_SCSI_PASS_THROUGH_DIRECT   // 0x0004D014
SCSI_PASS_THROUGH_DIRECT
```

- **打开设备**：`CreateFileW(L"\\\\.\\PhysicalDriveN", GENERIC_READ | GENERIC_WRITE,
  FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)`。
  也可以用盘符 `\\.\X:` 先做只读探测（标准 INQUIRY / VPD），但**写入请用 `PhysicalDriveN`**
  并通过 INQUIRY 确认身份，不要只凭盘符猜设备。
- **权限**：需要管理员权限（`GENERIC_WRITE` + SCSI passthrough 通常要求 elevated）。
  启动时明确检测并提示“请以管理员身份运行”，失败时打印 `GetLastError()`。
- **不要替换驱动**：在 `05ac:1303`（WTF/SCSI）模式下必须走系统 USBSTOR/磁盘栈。**不要用
  WinUSB / Zadig 替换 1303 的驱动**，否则该 SCSI 通道就不存在了。
- 复用同一个设备句柄；不要把 `CreateFile` 放在每个 chunk 的循环里。

### 2.2 设备发现

枚举 `PhysicalDrive0..N`（或 SetupAPI 枚举 `USBSTOR` / `SCSI` 设备）逐个探测：

```c
// 标准 INQUIRY（6 字节 CDB，36 字节 data-in）
cdb = { 0x12, 0x00, 0x00, 0x00, 0x24, 0x00 };
// 期望：vendor "Apple   "、product "iPod            "、revision "2.70"
```

找到 Apple iPod 后，用 `s5l_probe()` 读取 VPD `0xC0` → `0xC2..0xD0` 并解析 SysInfoExtended，
以 `FamilyID == 133` 且 `UpdaterFamilyID ∈ {134, 135, 136}` 作为支持条件。不要用 USB bcdDevice、
产品名或型号 A1373 推断固件家族（134/135/136 对应三批不同硬件）。

DFU 模式 `05ac:1233` 不是 SCSI 设备，SPTI 找不到它；`info` 里可以用 SetupAPI 检查
VID_05AC&PID_1233 并在状态/日志里提示“先走一次 iTunes 恢复直到报 1430”（见 §6）。

### 2.3 单条 SCSI 命令的构造

对应 `src/scsi_macos.c` 的 `scsi_exec()`：输入 CDB（最长 16）、可选的 data-out/data-in 缓冲、
长度、方向；返回 0 仅当 `DeviceIoControl` 成功且 `ScsiStatus == 0 (SCSI_STATUS_GOOD)`。

```c
typedef struct {
    SCSI_PASS_THROUGH_DIRECT sptd;
    UCHAR sense[32];            // 实际大小按需；至少 18 字节
} MY_SPT;

BYTE *buf = aligned_alloc(4096, buf_len);   // 建议页对齐（VirtualAlloc / _aligned_malloc）
memset(&pkt, 0, sizeof(pkt));
pkt.sptd.Length = sizeof(SCSI_PASS_THROUGH_DIRECT);
pkt.sptd.CdbLength = (UCHAR)cdb_len;        // 协议命令为 16，INQUIRY 为 6
memcpy(pkt.sptd.Cdb, cdb, cdb_len);
pkt.sptd.DataTransferLength = buf_len;
pkt.sptd.DataBuffer = buf;
pkt.sptd.TimeOutValue = 60;                 // 秒
pkt.sptd.SenseInfoLength = sizeof(pkt.sense);
pkt.sptd.SenseInfoOffset = offsetof(MY_SPT, sense);

if (buf_len > 0) {
    pkt.sptd.DataIn = dir_out ? SCSI_IOCTL_DATA_OUT : SCSI_IOCTL_DATA_IN;
    // SCSI_IOCTL_DATA_OUT = 0, SCSI_IOCTL_DATA_IN = 1
}

DWORD bytes = 0;
BOOL ok = DeviceIoControl(handle, IOCTL_SCSI_PASS_THROUGH_DIRECT,
                          &pkt, sizeof(pkt), &pkt, sizeof(pkt), &bytes, NULL);
// 成功条件：ok == TRUE && pkt.sptd.ScsiStatus == SCSI_STATUS_GOOD(0)
```

要点：

- `SCSI_PASS_THROUGH_DIRECT` 的 buffer 建议 4096 对齐（我们的 chunk 都是 4096 的倍数）。
- 注意 `DataIn` 的取值：`SCSI_IOCTL_DATA_OUT` 是 **0**，`SCSI_IOCTL_DATA_IN` 是 **1**；
  data-out 时不要写反，否则会变成读。
- 返回 `FALSE` 时 `GetLastError()` 可能是 121（`ERROR_SEM_TIMEOUT`，超时）或 87
  （`ERROR_INVALID_PARAMETER`，CDB/缓冲不合法）等；`SCSI_PASS_THROUGH_DIRECT` 失败时
  如果 `ScsiStatus != 0`，解析 sense：通常位于 `sense[]`，`sense[0] & 0x7f == 0x70/0x71`，
  sense key = `sense[2] & 0x0f`，ASC = `sense[12]`，ASCQ = `sense[13]`。
- 一定要把 `CDB [hex] failed: status/sense` 写进错误信息（与 macOS 版的格式一致），
  方便用户反馈。
- 我们只需要发送**固定长度、4096 倍数**的数据（4096 / 16384），无需担心超大单次传输。

### 2.4 需要实现的函数（`include/isr.h`）

Windows 端实现同一组符号，`s5l.c` / `main.c` 不用改调用方式：

```c
int  scsi_device_count(void);
int  scsi_open(int index, isr_err *err);
void scsi_close(void);
void scsi_set_timeout(uint32_t seconds);
int  scsi_exec(const uint8_t *cdb, int cdb_len, void *buf, uint32_t buf_len, int dir_out,
               scsi_result *res, isr_err *err);
int  scsi_usb_find(uint16_t vid, uint16_t pid, char *desc, size_t descsz); /* 可选：DFU 提示 */
```

- `scsi_open(index)`：按枚举顺序打开第 `index` 个 Apple iPod SCSI 设备（默认 0），保存句柄。
- `scsi_exec()`：按 §2.3 发命令；`res` 填 `transferred/status/sense_key/asc/ascq/io_return`。
- `scsi_close()`：关闭句柄；如做过卷锁/卸载，在这里恢复。
- `scsi_usb_find()`：可用 SetupAPI 检查 USB VID/PID 是否存在，供 `info` 报 DFU 提示；不实现时可返回 0。

### 2.5 卷/独占/缓存（Windows 特有坑）

- 关闭 iTunes、Apple Mobile Device Service、资源管理器窗口、同步工具，避免它们占用设备。
- 以管理员运行；若 `CreateFile` 或 `DeviceIoControl` 因共享冲突失败，可先对同一物理磁盘上的
  卷句柄做（可选）：`FSCTL_LOCK_VOLUME` → `FSCTL_DISMOUNT_VOLUME`，刷完设备 reset 后系统会重新枚举。
  先验证不做锁也能正常写入时，保持实现简单。
- reset 后设备会从 USB 断开/重新枚举；如果后续还要探测，需重新枚举设备句柄。
- 写入过程中不要允许退出程序（Windows GUI 同样阻止退出/关机提示即可）。
- **Bootloader 用 4096/块**：早期 Windows 实验记录里 32 KiB 块写 type 1 会出现超时
  （`GetLastError=121`），4096 单扇区块 33/33 成功；Firmware 用 16384（或 32768）块。
  保持与 Mac 实测参数一致，不要随意改默认值。
- 设备 reset 之后再插上，如果处于 DFU 模式（`05ac:1233`），见 §6。

---

## 3. 协议与安全门槛（不要改）

完整细节见 [`docs/PROTOCOL.md`](PROTOCOL.md)，这里只列实现必须保持的硬约束：

| 项 | 值 |
|---|---|
| 设备 | 仅 iPod shuffle 4（FamilyID 133，UpdaterFamilyID 134/135/136） |
| 打开流 | `C6 90 <type:u8> <length:u32 BE @3..6>`，type 1=Bootloader，0=Firmware |
| 写块 | `C6 91 <blocks:u16 BE @2..3>` + data-out `blocks × 4096` 字节 |
| 关闭/复位 | `C6 92` / `C6 31` |
| Bootloader | 4096/块，33 块；133459 字节补零到 135168；SCSIOpen length=135168 |
| Firmware | 16384/块，178 块；2916352 字节；SCSIOpen length=2916352 |
| 顺序 | Bootloader open→33×download→close；Firmware open→178×download→close；reset |
| 校验 | IPSW 整包 SHA-256 + manifest 家族匹配 + Bootloader/Firmware 各自 SHA-256，全过才允许写 |
| 电源门槛 | SysInfoExtended 中 `WillFlash=false` 时拒绝写入 |
| 未验证家族 | 135/136 自动识别但必须标注「未实机验证」，由用户自担风险 |

固件来源（与 iTunes/Finder 相同，App/仓库不内嵌固件）和校验值都在 `src/ipsw.c` 与
`docs/PROTOCOL.md` §5 中；Windows 端请保持相同的 URL 和 SHA-256。

---

## 4. Windows 构建与 POSIX 适配

建议用 **MinGW-w64（gcc）** 起步，POSIX 兼容层能省很多事；MSVC 也可，但需要处理：

- `util.c`：`run_program()` 用 `fork/execvp/waitpid`；Windows 改为 `CreateProcessW` 或直接调用
  `curl.exe`（Windows 10 1803+ 自带）。`read_file` / `mkdir_p` / `path_join` 基本可移植；
  `PATH_MAX`、`strdup` 等注意 MSVC 宏。
- `main.c`：`isatty()` 改 `_isatty(_fileno(stdin/stdout))`（或 `GetConsoleMode`）；
  `unistd.h` 在 MSVC 不存在。
- `ipsw.c`：`access()` / `unlink()` → `_access` / `_unlink`（MinGW 一般有）。
- `s5l.c` / `zip.c` / `inflate.c` / `sha256.c` / `crc32.c` / `plist.c`：纯 C，基本无需改。
- 控制台输出中文/UTF-8：`SetConsoleOutputCP(CP_UTF8)`；把 `output` 重定向到管道的 GUI 场景不需要。
- 下载：调用 `curl.exe -f -L -sS --retry 3 --connect-timeout 15 -o <tmp> <url>`；
  缓存目录建议 `%LOCALAPPDATA%\ipod-shuffle-restore\`。
- 不要把 `src/scsi_macos.c` 编译进 Windows 目标；用条件编译或独立的源文件列表。

### 推荐的实现顺序

1. 先用现有 `tests/test_core.c`（mock 传输层，不依赖设备）在 Windows 上编译通过并全绿
   （497 项断言；可在 Linux/Windows 上用 `cc` 或 MinGW 编译）。
2. 写 `scsi_windows.c`，实现 §2.4 的六个函数；编译 CLI。
3. 真机只读验证：`info` 应显示 `Apple iPod`、序列号、`FamilyID 133`、`UpdaterFamilyID`、
   `WillFlash=true`、匹配固件包；`info --json` / `info --quick --json` 输出结构与 Mac 版一致。
4. `restore --dry-run`：探测 + 下载/校验 IPSW + 打印计划，不写入。
5. 真机写入：用 **134 家族设备**（已实测家族）完成一次完整写入并保存日志：
   Bootloader 33 块全部 GOOD、Firmware 178 块全部 GOOD、reset 成功、设备正常挂载。
6. 确认后再封装 GUI；135/136 仍标「未实机验证」。

---

## 5. CLI / GUI 接口约定（可直接复用）

Mac 版的 GUI 只通过 helper 子进程 + JSON/事件行通信，Windows GUI 可以照搬同一套约定，不用改 C 核心：

```sh
ipod-shuffle-restore-win-x64-tui.exe info --json
# → 单个 JSON 对象："state" = ready | unsupported | not_flashable | dfu | usb_only | no_device | error
#   "device": { family_id, updater_family_id, serial, build_id, will_flash, usb_power,
#               supported, tested, firmware_version, firmware_file, ... }

ipod-shuffle-restore-win-x64-tui.exe info --quick --json
# → {"state":"present|dfu|usb_only|no_device","scsi_count":N,"usb1303":N,"dfu_present":bool}
#   用于 GUI 定时轮询，避免频繁打开设备

ipod-shuffle-restore-win-x64-tui.exe restore --yes --events
# 普通日志走 stderr/stdout；结构化事件行走 stdout，以 "ISR_EVENT " 开头：
# ISR_EVENT {"type":"step","id":"prepare|bootloader|firmware|reset","state":"running|done|failed"}
# ISR_EVENT {"type":"plan","firmware_file":...,"bootloader_bytes":...,"chunk1":4096,...}
# ISR_EVENT {"type":"progress","step":"bootloader","done":N,"total":33,"bytes_done":...,"bytes_total":...}
# ISR_EVENT {"type":"result","ok":true|false,"step":...,"message":...}
```

事件格式和字段定义以 `src/main.c` 为准；Mac 的 SwiftUI 界面（`app/`）可以直接作为 Windows GUI 的
信息架构参考：设备状态卡、支持范围声明、四步进度、结果卡、日志面板（复制/保存）。

---

### 推荐进入 WTF/SCSI 模式的方式（Windows）

1. 从 **Microsoft Store 安装 Apple Devices 应用**；插入 iPod，按提示完成 **iPod Support** 组件安装；
   走一次恢复流程，直到界面报错 **1439**。
2. 或使用 **旧版本 iTunes** 做一次恢复，直到报错 **1439**。

无论哪种方式：**报错后不要拔线**，设备就停在 WTF/SCSI 模式（`05ac:1303`），此时直接运行本工具。
Windows 上**不要**用 WinUSB/Zadig 替换 `05ac:1303` 的驱动，否则 SCSI 通道会消失。

## 6. DFU（`05ac:1233`）与 WTF 上传：本工具不负责

这是 Mac 版刻意留下的边界，Windows 版也应明确说明：

- 本工具需要设备已经处于 **WTF/SCSI 模式（`05ac:1303`）**。WTF 只在 RAM 中，重新上电后如果
  Bootloader/Firmware 仍不完整，设备可能回到 DFU `05ac:1233`。
- 从 DFU 到 WTF 这一步在 Mac 版未实现；用户可以用 **iTunes** 选择对应 ipsw 开始恢复，
  等它报 **1430** 后设备会停在 WTF/SCSI 模式（1303），此时不要拔线，直接运行本工具/点重新检测。
  在 Windows 上对应的是 **Microsoft Store 的 Apple Devices 应用**（按提示安装 iPod Support 组件）
  或**旧版 iTunes**，走一次恢复到报 **1439**，效果相同。
- 另一条已知思路（此前的 Windows 研究记录，不是本工具已验证路径）：用 `dfu-util` 上传
  Apple 的 `WTF.x1233.RELEASE.dfu`（145481 字节恢复包内，146579 字节镜像）后设备进入 SCSI 模式；
  若要在 Windows 版里实现，需要单独处理 DFU 驱动（WinUSB/Zadig 绑定 `05ac:1233`）与
  Apple 驱动的冲突，复杂度高，建议作为后续独立步骤，不要阻塞 v1 的 SPTI 路径。
- 界面/文档中把“DFU 模式”作为独立状态提示处理步骤，不要把它误标为“不支持”。

---

## 7. 验收标准（完成定义）

- [x] `make test` 等价的 mock 断言在 Windows 编译通过并全部成功（`scripts/build_windows.sh`，497 项）；
- [x] `fw_prepare` 走真实 IPSW（含 `curl.exe` 下载）的 502 项断言通过；
- [x] Windows CLI 与 GUI 可构建为静态单文件 exe，产物在 `release/windows-x64/`；
- [ ] `info --json` 在真机（WTF/SCSI 模式）上正确返回设备身份与家族；
- [ ] `restore --dry-run` 完整校验 IPSW 并打印 33×4096 / 178×16384 计划；
- [ ] 在 134 家族真机上完成一次写入：日志记录 Bootloader 33/33、Firmware 178/178、reset；
      拔插后设备正常以 `IPOD` 挂载；
- [ ] 失败路径处理正确（type 0 失败时报告块号与偏移、`03/80/00`、不继续 reset、给出排查建议）；
- [x] 安全门槛全部保留（FamilyID/UpdaterFamilyID/WillFlash/三级 SHA-256），错误信息清晰；
- [x] README 明确标注 Windows 版的验证状态与未验证项（135/136、DFU 上传、SPTI 真机写入）。

---

## 8. 参考文件清单

- 协议/实测数据：[`docs/PROTOCOL.md`](PROTOCOL.md)
- macOS 传输层参照：[`src/scsi_macos.c`](../src/scsi_macos.c)
- Windows 传输层：[`src/scsi_windows.c`](../src/scsi_windows.c)
- Windows 图形界面：[`src/gui_windows.c`](../src/gui_windows.c)
- Windows 构建：[`Makefile.win`](../Makefile.win)、[`scripts/build_windows.sh`](../scripts/build_windows.sh)
- Windows 发布产物与说明：[`release/windows-x64/`](../release/windows-x64/)
- 协议与流写入：[`src/s5l.c`](../src/s5l.c)
- 固件目录/下载/校验：[`src/ipsw.c`](../src/ipsw.c)
- 公共接口：[`include/isr.h`](../include/isr.h)
- mock 测试（必须全部通过）：[`tests/test_core.c`](../tests/test_core.c)
- CLI 与事件协议：[`src/main.c`](../src/main.c)
- 固件包校验值：[`docs/PROTOCOL.md` §5](PROTOCOL.md)

如有新的 Windows 实测结果（成功或失败），请把完整日志、Windows 版本、驱动栈
（USBSTOR/Apple/iTunes 版本）和 `GetLastError`/sense 记录写回本文档或 `docs/`，再更新
「已验证/未验证」状态。
