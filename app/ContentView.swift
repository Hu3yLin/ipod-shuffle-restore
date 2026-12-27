import SwiftUI
import AppKit

extension View {
    func cardStyle() -> some View {
        self
            .background(
                RoundedRectangle(cornerRadius: 12, style: .continuous)
                    .fill(Color(nsColor: .controlBackgroundColor))
            )
            .overlay(
                RoundedRectangle(cornerRadius: 12, style: .continuous)
                    .stroke(Color.primary.opacity(0.08), lineWidth: 1)
            )
    }
}

struct USBStatusLine: View {
    @EnvironmentObject var model: AppModel

    var body: some View {
        if let info = model.info {
            Text("USB 枚举：iPod 1303 × \(info.usb1303 ?? 0) · DFU 1233 \(info.dfu_present == true ? "存在" : "不存在") · SCSI 接口 × \(info.scsi_count ?? 0)")
                .font(.system(size: 10.5, design: .monospaced))
                .foregroundColor(.secondary)
        }
    }
}

struct InfoRow: View {
    let label: String
    let value: String

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(label).font(.system(size: 10.5)).foregroundColor(.secondary)
            Text(value.isEmpty ? "—" : value)
                .font(.system(size: 13, weight: .medium))
                .textSelection(.enabled)
                .lineLimit(2)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }
}

struct ContentView: View {
    @EnvironmentObject var model: AppModel
    @State private var showConfirm = false

    private var isActive: Bool {
        model.isFlashing || model.outcome != nil
    }

    var body: some View {
        VStack(spacing: 0) {
            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    header
                    DeviceCard(compact: isActive)
                    if !isActive {
                        SupportCard()
                    }
                    if !model.isFlashing && model.outcome?.ok != true {
                        actionArea
                    }
                    if model.showProgressSection {
                        ProgressCard()
                    }
                    if let outcome = model.outcome {
                        ResultCard(outcome: outcome)
                    }
                }
                .padding(20)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            Divider()
            LogPanel()
                .padding(.horizontal, 20)
                .padding(.top, 10)
            footer
                .padding(.horizontal, 20)
                .padding(.top, 6)
                .padding(.bottom, 10)
        }
        .background(Color(nsColor: .windowBackgroundColor))
        .alert("确认恢复固件？", isPresented: $showConfirm) {
            Button("取消", role: .cancel) { }
            Button("确认写入", role: .destructive) { model.startRestore() }
        } message: {
            Text(confirmMessage)
        }
    }

    private var confirmMessage: String {
        let dev = model.info?.device
        let serial = dev?.serial ?? "未知"
        let file = dev?.firmware_file ?? "匹配固件"
        let ver = dev?.firmware_version ?? ""
        return """
        将向序列号 \(serial) 的 iPod 写入 \(file)（\(ver)）的 Bootloader 与 Firmware，随后复位设备。

        • 请保持 USB 连接稳定，写入过程中不要拔线或退出 App。
        • 不会格式化音乐分区，但仍建议提前备份音乐。
        • 非 Apple 官方工具，刷写有风险，请自行确认并承担风险。
        """
    }

    private var appVersion: String {
        (Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String) ?? "0.1.0"
    }

    private var header: some View {
        HStack(spacing: 12) {
            Image(nsImage: NSApp.applicationIconImage)
                .resizable()
                .interpolation(.high)
                .frame(width: 48, height: 48)
            VStack(alignment: .leading, spacing: 2) {
                Text("iPod Shuffle Restore").font(.system(size: 21, weight: .bold))
                Text("iPod shuffle 4（A1373 / S5L8443）固件恢复工具 · macOS")
                    .font(.system(size: 12))
                    .foregroundColor(.secondary)
            }
            Spacer()
            Text("v\(appVersion)")
                .font(.system(size: 11, design: .monospaced))
                .foregroundColor(.secondary)
        }
    }

    private var footer: some View {
        HStack(spacing: 8) {
            Text("仅支持 iPod shuffle 4（A1373，FamilyID 133 / UpdaterFamilyID 134–136；已实机验证 134）· 非 Apple 官方工具，刷写风险自负 · MIT")
                .font(.system(size: 10))
                .foregroundColor(.secondary)
                .lineLimit(2)
            Spacer(minLength: 0)
        }
    }

    private var actionArea: some View {
        VStack(alignment: .leading, spacing: 8) {
            Button {
                showConfirm = true
            } label: {
                HStack(spacing: 8) {
                    Image(systemName: model.isFlashing ? "arrow.triangle.2.circlepath" : "arrow.down.circle.fill")
                    Text(model.outcome?.ok == false ? "重试恢复固件" : (model.isFlashing ? "正在写入固件…" : "开始恢复固件"))
                        .font(.system(size: 15, weight: .semibold))
                }
                .frame(maxWidth: .infinity)
                .padding(.vertical, 4)
            }
            .buttonStyle(.borderedProminent)
            .controlSize(.large)
            .disabled(!model.canRestore || model.isFlashing)
            .keyboardShortcut(.defaultAction)

            if let dev = model.info?.device, model.info?.state == "ready" {
                Text("将写入 \(dev.firmware_file ?? "固件")（\(dev.firmware_version ?? "")）：Bootloader + Firmware → 复位。")
                    .font(.system(size: 11.5))
                    .foregroundColor(.secondary)
            } else if model.isFlashing {
                Text("正在写入，请勿拔线或退出。")
                    .font(.system(size: 11.5))
                    .foregroundColor(.secondary)
            } else {
                Text("设备就绪后可点击开始；其他型号或不兼容固件会被自动拒绝。")
                    .font(.system(size: 11.5))
                    .foregroundColor(.secondary)
            }
        }
    }
}

// MARK: - Device card

struct DeviceCard: View {
    @EnvironmentObject var model: AppModel
    var compact: Bool = false

    var body: some View {
        VStack(alignment: .leading, spacing: compact ? 8 : 10) {
            HStack {
                Text("设备状态").font(compact ? .subheadline.weight(.semibold) : .headline)
                Spacer()
                if model.isProbing {
                    ProgressView().controlSize(.small)
                }
                if !model.isFlashing {
                    Button {
                        model.refreshNow()
                    } label: {
                        Label("重新检测", systemImage: "arrow.clockwise")
                    }
                    .disabled(model.isProbing)
                }
            }
            content
        }
        .padding(compact ? 12 : 16)
        .cardStyle()
    }

    @ViewBuilder private var content: some View {
        if let info = model.info {
            switch info.state {
            case "ready":
                if compact {
                    compactReadyView(info)
                } else {
                    readyView(info)
                }
            case "no_device":
                noticeView(
                    icon: "ipod",
                    color: .secondary,
                    title: "未检测到 iPod",
                    message: "请用支持数据传输的线材把 iPod shuffle 4 连接到 Mac，并确保连接稳定。",
                    extra: [
                        "设备需处于 WTF/SCSI 模式（USB PID 1303）才能写入；正常开机且能播放的 iPod 无需恢复。",
                        "如果 iPod 一直闪琥珀色灯、访达提示「iPod 处于恢复模式」，但这里仍显示未检测到：重新插拔或换一个 USB 口再试；若插入后处于 DFU 模式（1233），请先用访达/iTunes 走一次恢复到报 1430。",
                        "本工具只支持 iPod shuffle 4（A1373），其他型号不会被识别。"
                    ]
                )
            case "dfu":
                noticeView(
                    icon: "exclamationmark.triangle.fill",
                    color: .orange,
                    title: "iPod 处于 DFU 模式（05ac:1233）",
                    message: info.message ?? "",
                    extra: [
                        "本工具需要设备处于 WTF/SCSI 模式（05ac:1303）才能写入。",
                        "处理方法：让访达/iTunes 用对应的 ipsw 开始一次恢复（访达中按住 Option 点按「恢复」），等它报 1430 后不要拔线，直接回到这里点「重新检测」，设备应变为可恢复状态。",
                        "如果恢复流程在 1641 就失败、根本没上传 WTF：可换一台装有 iTunes 的 Windows 走一次恢复到 1430，或参考 README 的排查说明。"
                    ]
                )
            case "usb_only":
                noticeView(
                    icon: "exclamationmark.triangle.fill",
                    color: .orange,
                    title: "检测到 iPod USB 设备，但未找到刷写接口",
                    message: info.message ?? "",
                    extra: [
                        "请确认 USB 连接稳定（可换一个 USB 口或线材），等待几秒后重新检测。",
                        "如果设备已经能正常开机播放，则无需恢复；若无法开机且一直闪琥珀色灯，请重新插拔后再试。"
                    ]
                )
            case "unsupported":
                unsupportedView(info)
            case "not_flashable":
                noticeView(
                    icon: "exclamationmark.triangle.fill",
                    color: .orange,
                    title: "设备暂时不可刷写",
                    message: info.message ?? "",
                    extra: [
                        "请确认使用了支持数据传输的原装线且 USB 供电稳定；必要时先给 iPod 充电 20 分钟。"
                    ]
                )
            case "error":
                noticeView(
                    icon: "xmark.octagon.fill",
                    color: .red,
                    title: "检测出错",
                    message: info.message ?? "",
                    extra: [
                        "关闭访达/iTunes 的恢复提示，拔插 iPod 后重试。",
                        "若问题持续，请复制下方日志一并反馈。"
                    ]
                )
            default:
                noticeView(
                    icon: "info.circle.fill",
                    color: .secondary,
                    title: model.statusTitle,
                    message: info.message ?? "",
                    extra: []
                )
            }
        } else if let err = model.lastProbeError {
            noticeView(icon: "xmark.octagon.fill", color: .red,
                       title: "无法检测设备", message: err, extra: [])
        } else {
            HStack(spacing: 8) {
                ProgressView().controlSize(.small)
                Text("正在检测 iPod…").foregroundColor(.secondary)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
    }

    private func noticeView(icon: String, color: Color, title: String, message: String,
                            extra: [String]) -> some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(alignment: .firstTextBaseline, spacing: 8) {
                Image(systemName: icon).foregroundColor(color)
                Text(title).font(.system(size: 15, weight: .semibold))
            }
            if !message.isEmpty {
                Text(message)
                    .font(.system(size: 12.5))
                    .foregroundColor(.secondary)
                    .textSelection(.enabled)
                    .fixedSize(horizontal: false, vertical: true)
            }
            if !extra.isEmpty {
                VStack(alignment: .leading, spacing: 4) {
                    ForEach(extra, id: \.self) { line in
                        HStack(alignment: .firstTextBaseline, spacing: 6) {
                            Text("•").foregroundColor(.secondary)
                            Text(line)
                                .font(.system(size: 12))
                                .foregroundColor(.secondary)
                                .fixedSize(horizontal: false, vertical: true)
                        }
                    }
                }
            }
            USBStatusLine()
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    private func compactReadyView(_ info: InfoResponse) -> some View {
        let dev = info.device
        return HStack(spacing: 8) {
            Circle().fill(Color.green).frame(width: 9, height: 9)
            Text("序列号 \(dev?.serial ?? "—")")
                .font(.system(size: 13, weight: .semibold))
            Text("· FamilyID \(dev?.family_id.map { String($0) } ?? "?") / UpdaterFamilyID \(dev?.updater_family_id.map { String($0) } ?? "?") · \(dev?.firmware_file ?? "")")
                .font(.system(size: 12))
                .foregroundColor(.secondary)
            Spacer(minLength: 0)
            if dev?.tested == false {
                Text("该家族未实机验证").font(.system(size: 10.5, weight: .semibold))
                    .padding(.horizontal, 6).padding(.vertical, 2)
                    .background(Color.orange.opacity(0.16)).foregroundColor(.orange)
                    .clipShape(Capsule())
            } else {
                Text("已实机验证").font(.system(size: 10.5, weight: .semibold))
                    .padding(.horizontal, 6).padding(.vertical, 2)
                    .background(Color.green.opacity(0.14)).foregroundColor(.green)
                    .clipShape(Capsule())
            }
        }
    }

    private func readyView(_ info: InfoResponse) -> some View {
        let dev = info.device
        return VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 8) {
                Circle().fill(Color.green).frame(width: 9, height: 9)
                Text("已检测到可恢复的 iPod shuffle 4")
                    .font(.system(size: 15, weight: .semibold))
                Spacer()
                if dev?.tested == false {
                    Text("该固件家族未实机验证")
                        .font(.system(size: 10.5, weight: .semibold))
                        .padding(.horizontal, 7).padding(.vertical, 3)
                        .background(Color.orange.opacity(0.16))
                        .foregroundColor(.orange)
                        .clipShape(Capsule())
                } else if dev?.tested == true {
                    Text("已实机验证家族")
                        .font(.system(size: 10.5, weight: .semibold))
                        .padding(.horizontal, 7).padding(.vertical, 3)
                        .background(Color.green.opacity(0.14))
                        .foregroundColor(.green)
                        .clipShape(Capsule())
                }
            }
            LazyVGrid(
                columns: [GridItem(.flexible(), alignment: .leading),
                          GridItem(.flexible(), alignment: .leading)],
                alignment: .leading,
                spacing: 10
            ) {
                InfoRow(label: "设备", value: "\(dev?.vendor ?? "Apple") \(dev?.product ?? "iPod")")
                InfoRow(label: "序列号", value: dev?.serial ?? "—")
                InfoRow(label: "固件家族", value: familyLabel(dev))
                InfoRow(label: "当前 BuildID", value: (dev?.build_id?.isEmpty == false) ? (dev?.build_id ?? "—") : "—")
                InfoRow(label: "固件包", value: dev?.firmware_file ?? "—")
                InfoRow(label: "供电 / 可刷写", value: powerLabel(dev))
            }
            if dev?.tested == false {
                Text("注意：UpdaterFamilyID \(dev?.updater_family_id.map { String($0) } ?? "?") 会按设备自报家族自动匹配，但尚未在真机验证；已实测的是 Family 134（1.0.1）。")
                    .font(.system(size: 11.5))
                    .foregroundColor(.orange)
                    .fixedSize(horizontal: false, vertical: true)
            }
            USBStatusLine()
        }
    }

    private func familyLabel(_ dev: DeviceInfo?) -> String {
        guard let dev else { return "—" }
        let fid = dev.family_id.map { String($0) } ?? "?"
        let upd = dev.updater_family_id.map { String($0) } ?? "?"
        let ver = dev.firmware_version.map { " · 固件 \($0)" } ?? ""
        return "FamilyID \(fid) / UpdaterFamilyID \(upd)\(ver)"
    }

    private func powerLabel(_ dev: DeviceInfo?) -> String {
        let wf = dev?.will_flash.map { $0 ? "WillFlash=true" : "WillFlash=false" } ?? "WillFlash=未知"
        let usb = dev?.usb_power.map { $0 ? "USB=true" : "USB=false" } ?? "USB=未知"
        return "\(wf) · \(usb)"
    }

    private func unsupportedView(_ info: InfoResponse) -> some View {
        let dev = info.device
        let fid = dev?.family_id.map { String($0) } ?? "?"
        let upd = dev?.updater_family_id.map { String($0) } ?? "?"
        return VStack(alignment: .leading, spacing: 8) {
            HStack(alignment: .firstTextBaseline, spacing: 8) {
                Image(systemName: "nosign").foregroundColor(.red)
                Text("不支持的设备，已拒绝写入")
                    .font(.system(size: 15, weight: .semibold))
            }
            Text(info.message ?? "该设备不在支持范围内。")
                .font(.system(size: 12.5))
                .foregroundColor(.secondary)
            VStack(alignment: .leading, spacing: 3) {
                Text("检测到的设备：\(dev?.vendor ?? "?") \(dev?.product ?? "?") · FamilyID \(fid) · UpdaterFamilyID \(upd)")
                    .font(.system(size: 12))
                if let serial = dev?.serial, !serial.isEmpty {
                    Text("序列号：\(serial)").font(.system(size: 12))
                }
            }
            Text("本工具目前只支持 iPod shuffle 4（A1373，FamilyID 133，UpdaterFamilyID 134/135/136）。其他 iPod 型号不会写入任何数据。")
                .font(.system(size: 12))
                .foregroundColor(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            USBStatusLine()
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }
}

// MARK: - Support statement

struct SupportCard: View {
    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack(spacing: 6) {
                Image(systemName: "info.circle.fill").foregroundColor(.orange)
                Text("支持范围与重要声明").font(.system(size: 13, weight: .semibold))
            }
            statement("仅支持 iPod shuffle 4（A1373，FamilyID 133）。工具会按设备自报的 UpdaterFamilyID 自动匹配 134 / 135 / 136 固件，其他型号一律拒绝写入。")
            statement("已实机验证：UpdaterFamilyID 134（固件 1.0.1）。135 / 136 仅有匹配逻辑，尚未在真机验证，风险自负。")
            statement("非 Apple 官方工具，与 Apple 无关。固件从 Apple 官方 CDN 下载并校验 SHA-256，本 App 不包含任何 Apple 固件文件。")
            statement("刷写只写隐藏固件区，不格式化音乐分区；仍建议先备份音乐，并确保线材支持数据传输、USB 连接稳定。")
        }
        .padding(14)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .fill(Color.orange.opacity(0.08))
        )
        .overlay(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .stroke(Color.orange.opacity(0.25), lineWidth: 1)
        )
    }

    private func statement(_ text: String) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: 6) {
            Text("•").foregroundColor(.orange)
            Text(text)
                .font(.system(size: 11.5))
                .foregroundColor(.primary.opacity(0.85))
                .fixedSize(horizontal: false, vertical: true)
        }
    }
}

// MARK: - Progress

struct ProgressCard: View {
    @EnvironmentObject var model: AppModel

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack {
                Text("恢复进度").font(.headline)
                Spacer()
                if let p = model.overallProgress {
                    Text("\(Int((p * 100).rounded()))%")
                        .font(.system(size: 13, weight: .semibold, design: .monospaced))
                        .foregroundColor(.secondary)
                } else if model.isFlashing {
                    ProgressView().controlSize(.small)
                }
            }
            if let plan = model.plan, !plan.firmwareFile.isEmpty {
                Text("固件包：\(plan.firmwareFile)（\(plan.firmwareVersion)）")
                    .font(.system(size: 11.5))
                    .foregroundColor(.secondary)
            }
            if let p = model.overallProgress {
                ProgressView(value: p)
                    .progressViewStyle(.linear)
            }
            ForEach(StepID.allCases, id: \.self) { step in
                StepRow(step: step)
            }
        }
        .padding(16)
        .cardStyle()
    }
}

struct StepRow: View {
    @EnvironmentObject var model: AppModel
    let step: StepID

    var body: some View {
        let info = model.steps[step] ?? StepInfo()
        HStack(alignment: .top, spacing: 10) {
            icon(for: info.phase)
                .frame(width: 18, height: 18)
            VStack(alignment: .leading, spacing: 4) {
                HStack(alignment: .firstTextBaseline) {
                    Text(step.title).font(.system(size: 13, weight: .medium))
                    Spacer()
                    Text(detail(info))
                        .font(.system(size: 11, design: .monospaced))
                        .foregroundColor(.secondary)
                }
                if step == .bootloader || step == .firmware {
                    if info.total > 0 {
                        ProgressView(value: Double(info.done), total: Double(info.total))
                            .progressViewStyle(.linear)
                    } else if info.phase == .running {
                        ProgressView().progressViewStyle(.linear)
                    }
                }
            }
        }
    }

    @ViewBuilder private func icon(for phase: StepPhase) -> some View {
        switch phase {
        case .pending:
            Image(systemName: "circle").foregroundColor(.secondary.opacity(0.45))
        case .running:
            ProgressView().controlSize(.small)
        case .done:
            Image(systemName: "checkmark.circle.fill").foregroundColor(.green)
        case .failed:
            Image(systemName: "xmark.circle.fill").foregroundColor(.red)
        }
    }

    private func detail(_ info: StepInfo) -> String {
        switch step {
        case .prepare:
            switch info.phase {
            case .pending: return "等待"
            case .running: return "探测设备 / 下载并校验 IPSW…"
            case .done: return "完成"
            case .failed: return "失败"
            }
        case .bootloader, .firmware:
            let kb: UInt32
            if step == .bootloader {
                kb = (model.plan?.chunk1 ?? 4096) / 1024
            } else {
                kb = (model.plan?.chunk0 ?? 16384) / 1024
            }
            switch info.phase {
            case .pending:
                let chunks = step == .bootloader ? model.plan?.bootloaderChunks : model.plan?.firmwareChunks
                if let chunks, chunks > 0 {
                    return "等待 · \(chunks) 块 × \(kb) KB"
                }
                return "等待 · \(kb) KB/块"
            case .running:
                return "\(info.done) / \(max(info.total, 1)) 块 · \(kb) KB/块"
            case .done:
                if info.total > 0 { return "\(info.total) / \(info.total) 块 · 完成" }
                return "完成"
            case .failed:
                if info.total > 0 { return "失败于 \(info.done) / \(info.total) 块" }
                return "失败"
            }
        case .reset:
            switch info.phase {
            case .pending: return "等待"
            case .running: return "发送复位命令…"
            case .done: return "完成"
            case .failed: return "失败"
            }
        }
    }
}

// MARK: - Result

struct ResultCard: View {
    let outcome: FlashOutcome

    var body: some View {
        let color: Color = outcome.ok ? .green : .red
        HStack(alignment: .top, spacing: 12) {
            Image(systemName: outcome.ok ? "checkmark.seal.fill" : "exclamationmark.triangle.fill")
                .font(.system(size: 24))
                .foregroundColor(color)
            VStack(alignment: .leading, spacing: 6) {
                Text(outcome.ok ? "恢复完成" : "写入失败")
                    .font(.system(size: 15, weight: .semibold))
                if outcome.ok {
                    Text("Bootloader 与 Firmware 已写入并复位。请拔出 iPod，等待几秒后重新插入；它应当以正常 iPod shuffle 4 挂载，可以正常播放。")
                        .font(.system(size: 12.5))
                        .fixedSize(horizontal: false, vertical: true)
                    Text("如果仍闪琥珀色灯：重新插拔一次，再点「重新检测」。")
                        .font(.system(size: 11.5))
                        .foregroundColor(.secondary)
                } else {
                    if !outcome.message.isEmpty {
                        Text(outcome.message)
                            .font(.system(size: 12.5))
                            .foregroundColor(.secondary)
                            .textSelection(.enabled)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    VStack(alignment: .leading, spacing: 2) {
                        Text("排查建议：").font(.system(size: 11.5, weight: .semibold))
                        Text("• 可换 USB 口或线材重试；拔掉 iPod 等 5 秒再插回，失败不会擦除音乐。")
                        Text("• 若重新插入后为 DFU 模式（05ac:1233）：先用访达/iTunes 恢复到报 1430，再回来重试。")
                    }
                    .font(.system(size: 11.5))
                    .foregroundColor(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                }
            }
            Spacer(minLength: 0)
        }
        .padding(14)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .fill(color.opacity(0.08))
        )
        .overlay(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .stroke(color.opacity(0.28), lineWidth: 1)
        )
    }
}

// MARK: - Log panel

struct LogPanel: View {
    @EnvironmentObject var model: AppModel

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                Label("日志", systemImage: "terminal").font(.headline)
                Spacer()
                Button("复制") { model.copyLogs() }
                    .disabled(model.logs.isEmpty)
                Button("保存…") { model.saveLogs() }
                    .disabled(model.logs.isEmpty)
            }
            ScrollViewReader { proxy in
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: 1) {
                        if model.logs.isEmpty {
                            Text("等待操作…")
                                .font(.system(size: 11, design: .monospaced))
                                .foregroundColor(.secondary)
                        }
                        ForEach(model.logs) { entry in
                            Text("\(model.timeString(entry.time))  \(entry.text)")
                                .font(.system(size: 11, design: .monospaced))
                                .foregroundColor(entry.isError ? .red : .primary)
                                .textSelection(.enabled)
                                .frame(maxWidth: .infinity, alignment: .leading)
                                .id(entry.id)
                        }
                        Color.clear.frame(height: 1).id("log-bottom")
                    }
                    .padding(8)
                }
                .background(Color(nsColor: .textBackgroundColor))
                .overlay(
                    RoundedRectangle(cornerRadius: 8, style: .continuous)
                        .stroke(Color.primary.opacity(0.10), lineWidth: 1)
                )
                .frame(height: 160)
                .onChange(of: model.logs.count) { _ in
                    withAnimation(.easeOut(duration: 0.15)) {
                        proxy.scrollTo("log-bottom", anchor: .bottom)
                    }
                }
            }
        }
    }
}
