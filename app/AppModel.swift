import Foundation
import AppKit
import SwiftUI
import UniformTypeIdentifiers

// MARK: - JSON models produced by the bundled `ipod-shuffle-restore` helper

struct DeviceInfo: Codable, Equatable {
    var index: Int?
    var vendor: String?
    var product: String?
    var revision: String?
    var family_id: UInt32?
    var updater_family_id: UInt32?
    var serial: String?
    var build_id: String?
    var fw_part_size: UInt32?
    var will_flash: Bool?
    var usb_power: Bool?
    var supported: Bool?
    var tested: Bool?
    var firmware_version: String?
    var firmware_file: String?
}

struct InfoResponse: Codable, Equatable {
    var state: String
    var message: String?
    var scsi_count: Int?
    var usb1303: Int?
    var dfu_present: Bool?
    var device: DeviceInfo?
}

struct QuickResponse: Codable, Equatable {
    var state: String
    var scsi_count: Int
    var usb1303: Int
    var dfu_present: Bool
}

// MARK: - UI state types

enum StepID: String, CaseIterable {
    case prepare
    case bootloader
    case firmware
    case reset

    var title: String {
        switch self {
        case .prepare: return "准备固件"
        case .bootloader: return "写入 Bootloader"
        case .firmware: return "写入 Firmware"
        case .reset: return "复位设备"
        }
    }
}

enum StepPhase {
    case pending
    case running
    case done
    case failed
}

struct StepInfo: Equatable {
    var phase: StepPhase = .pending
    var done: UInt32 = 0
    var total: UInt32 = 0
    var bytesDone: UInt64 = 0
    var bytesTotal: UInt64 = 0
}

struct FlashPlan: Equatable {
    var firmwareFile: String = ""
    var firmwareVersion: String = ""
    var bootloaderBytes: UInt32 = 0
    var bootloaderChunks: UInt32 = 0
    var chunk1: UInt32 = 4096
    var firmwareBytes: UInt32 = 0
    var firmwareChunks: UInt32 = 0
    var chunk0: UInt32 = 16384
}

struct LogEntry: Identifiable {
    let id = UUID()
    let time: Date
    let text: String
    let isError: Bool
}

struct FlashOutcome: Equatable {
    var ok: Bool
    var step: StepID?
    var message: String
    var exitCode: Int32
}

// MARK: - App model

@MainActor
final class AppModel: ObservableObject {
    static let shared = AppModel()

    @Published var info: InfoResponse?
    @Published var quick: QuickResponse?
    @Published var isProbing = false
    @Published var lastProbeError: String?

    @Published var logs: [LogEntry] = []
    @Published var steps: [StepID: StepInfo] = AppModel.freshSteps()
    @Published var plan: FlashPlan?
    @Published var isFlashing = false
    @Published var outcome: FlashOutcome?

    private var lastQuickSignature: String?
    private var pollTask: Task<Void, Never>?
    private var isRefreshing = false

    private var helperProcess: Process?
    private var lineBuffer = Data()
    private var pendingExitStatus: Int32?
    private var readerFinished = false

    private static let timeFormatter: DateFormatter = {
        let f = DateFormatter()
        f.dateFormat = "HH:mm:ss"
        return f
    }()

    private static func freshSteps() -> [StepID: StepInfo] {
        var d: [StepID: StepInfo] = [:]
        for id in StepID.allCases {
            d[id] = StepInfo()
        }
        return d
    }

    // MARK: Derived state

    var canRestore: Bool {
        !isFlashing && !isRefreshing && info?.state == "ready"
    }

    var showProgressSection: Bool {
        isFlashing || outcome != nil || steps.values.contains { $0.phase != .pending }
    }

    var overallProgress: Double? {
        guard let plan else { return nil }
        let total = Double(plan.bootloaderBytes) + Double(plan.firmwareBytes)
        guard total > 0 else { return nil }
        let done = Double(steps[.bootloader]?.bytesDone ?? 0) + Double(steps[.firmware]?.bytesDone ?? 0)
        return min(1.0, max(0.0, done / total))
    }

    var statusTitle: String {
        guard let info else { return "正在检测…" }
        switch info.state {
        case "ready": return "已检测到可恢复的 iPod"
        case "dfu": return "设备处于 DFU 模式"
        case "usb_only": return "检测到 USB 设备，但未找到刷写接口"
        case "unsupported": return "不支持的设备"
        case "not_flashable": return "设备暂不可刷写"
        case "error": return "检测出错"
        case "no_device": return "未检测到 iPod"
        default: return "未知状态"
        }
    }

    func timeString(_ date: Date) -> String {
        Self.timeFormatter.string(from: date)
    }

    var logsPlainText: String {
        logs.map { "\(Self.timeFormatter.string(from: $0.time))  \($0.text)" }.joined(separator: "\n")
    }

    // MARK: Helper lookup / polling

    private func helperPath() -> String? {
        if let override = ProcessInfo.processInfo.environment["ISR_HELPER"], !override.isEmpty {
            return override
        }
        if let url = Bundle.main.url(forAuxiliaryExecutable: "ipod-shuffle-restore") {
            return url.path
        }
        // Development fallback: helper next to the app executable or in PATH-like spots.
        let dir = Bundle.main.bundleURL
        for candidate in [dir.appendingPathComponent("ipod-shuffle-restore"),
                          dir.appendingPathComponent("bin/ipod-shuffle-restore")] {
            if FileManager.default.isExecutableFile(atPath: candidate.path) {
                return candidate.path
            }
        }
        return nil
    }

    func start() {
        guard pollTask == nil else { return }
        Task { await self.probe() }
        pollTask = Task { @MainActor [weak self] in
            var tick = 0
            while !Task.isCancelled {
                try? await Task.sleep(nanoseconds: 1_000_000_000)
                guard let self else { break }
                if self.isFlashing { continue }
                tick += 1
                await self.pollQuick()
                if tick % 5 == 0, self.info?.state == "error" {
                    await self.probe()
                }
            }
        }
    }

    private func runHelperJSON<T: Decodable>(_ type: T.Type, args: [String]) async -> (T?, String?) {
        guard let path = helperPath() else {
            return (nil, "找不到内置的 ipod-shuffle-restore 组件。请重新安装完整的 App。")
        }
        return await withCheckedContinuation { (cont: CheckedContinuation<(T?, String?), Never>) in
            DispatchQueue.global(qos: .userInitiated).async {
                let process = Process()
                process.executableURL = URL(fileURLWithPath: path)
                process.arguments = args
                let outPipe = Pipe()
                process.standardOutput = outPipe
                process.standardError = FileHandle.nullDevice
                do {
                    try process.run()
                } catch {
                    cont.resume(returning: (nil, "无法启动检测组件: \(error.localizedDescription)"))
                    return
                }
                let data = outPipe.fileHandleForReading.readDataToEndOfFile()
                process.waitUntilExit()
                if let decoded = try? JSONDecoder().decode(T.self, from: data) {
                    cont.resume(returning: (decoded, nil))
                } else {
                    let text = String(data: data, encoding: .utf8) ?? ""
                    cont.resume(returning: (nil, "检测输出无法解析: \(text.prefix(200))"))
                }
            }
        }
    }

    func refreshNow() {
        guard !isFlashing, !isRefreshing else { return }
        Task { await self.probe() }
    }

    func probe() async {
        guard !isFlashing, !isRefreshing else { return }
        isRefreshing = true
        if info == nil { isProbing = true }
        let (resp, err) = await runHelperJSON(InfoResponse.self, args: ["info", "--json"])
        isProbing = false
        isRefreshing = false
        if let resp {
            info = resp
            lastProbeError = nil
        } else if let err {
            lastProbeError = err
        }
    }

    private func pollQuick() async {
        guard !isFlashing, !isRefreshing else { return }
        let (q, _) = await runHelperJSON(QuickResponse.self, args: ["info", "--quick", "--json"])
        guard let q else { return }
        quick = q
        let sig = "\(q.state):\(q.scsi_count):\(q.usb1303):\(q.dfu_present)"
        if sig != lastQuickSignature {
            let hadPrevious = lastQuickSignature != nil
            lastQuickSignature = sig
            if hadPrevious || q.scsi_count > 0 || q.state != "no_device" {
                await self.probe()
            }
        }
    }

    // MARK: Flash run

    func startRestore() {
        guard !isFlashing, let current = info, current.state == "ready" else { return }
        guard let path = helperPath() else {
            outcome = FlashOutcome(ok: false, step: nil, message: "找不到内置的 ipod-shuffle-restore 组件。", exitCode: -1)
            return
        }

        logs.removeAll()
        steps = Self.freshSteps()
        plan = nil
        outcome = nil
        lineBuffer = Data()
        pendingExitStatus = nil
        readerFinished = false
        isFlashing = true

        let process = Process()
        process.executableURL = URL(fileURLWithPath: path)
        process.arguments = ["restore", "--yes", "--events"]
        let pipe = Pipe()
        process.standardOutput = pipe
        process.standardError = pipe

        appendLog("开始恢复流程：\(current.device?.firmware_file ?? "固件")（序列号 \(current.device?.serial ?? "?")）")

        process.terminationHandler = { [weak self] proc in
            let status = proc.terminationStatus
            DispatchQueue.main.async { self?.processCompleted(status: status) }
        }

        do {
            try process.run()
        } catch {
            isFlashing = false
            outcome = FlashOutcome(ok: false, step: nil, message: "无法启动刷写组件: \(error.localizedDescription)", exitCode: -1)
            appendLog("ERROR: 无法启动刷写组件: \(error.localizedDescription)")
            return
        }
        helperProcess = process

        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let fh = pipe.fileHandleForReading
            var buffer = Data()
            while true {
                let chunk: Data
                do {
                    chunk = try fh.read(upToCount: 4096) ?? Data()
                } catch {
                    break
                }
                if chunk.isEmpty { break }
                buffer.append(chunk)
                while let nl = buffer.firstIndex(of: 0x0A) {
                    let lineData = Data(buffer[buffer.startIndex..<nl])
                    buffer = Data(buffer[buffer.index(after: nl)...])
                    if let text = String(data: lineData, encoding: .utf8) {
                        DispatchQueue.main.async { self?.consume(line: text) }
                    }
                }
            }
            if !buffer.isEmpty, let text = String(data: buffer, encoding: .utf8) {
                DispatchQueue.main.async { self?.consume(line: text) }
            }
            DispatchQueue.main.async { self?.readerCompleted() }
        }

    }

    private func consume(line raw: String) {
        var line = raw
        if line.hasSuffix("\r") { line.removeLast() }
        if line.isEmpty { return }

        if line.hasPrefix("ISR_EVENT ") {
            let json = String(line.dropFirst("ISR_EVENT ".count))
            if let data = json.data(using: .utf8),
               let obj = try? JSONSerialization.jsonObject(with: data),
               let dict = obj as? [String: Any] {
                handle(event: dict)
                return
            }
        }
        appendLog(line)
    }

    private func handle(event ev: [String: Any]) {
        guard let type = ev["type"] as? String else { return }

        switch type {
        case "device":
            if var dev = info?.device {
                if let v = ev["serial"] as? String { dev.serial = v }
                if let v = ev["build_id"] as? String { dev.build_id = v }
                if let v = ev["family_id"] as? NSNumber { dev.family_id = v.uint32Value }
                if let v = ev["updater_family_id"] as? NSNumber { dev.updater_family_id = v.uint32Value }
                if let v = ev["tested"] as? Bool { dev.tested = v }
                if let v = ev["firmware_version"] as? String { dev.firmware_version = v }
                if let v = ev["firmware_file"] as? String { dev.firmware_file = v }
                info?.device = dev
            }

        case "plan":
            var p = FlashPlan()
            p.firmwareFile = ev["firmware_file"] as? String ?? ""
            p.firmwareVersion = ev["firmware_version"] as? String ?? ""
            p.bootloaderBytes = (ev["bootloader_bytes"] as? NSNumber)?.uint32Value ?? 0
            p.bootloaderChunks = (ev["bootloader_chunks"] as? NSNumber)?.uint32Value ?? 0
            p.chunk1 = (ev["chunk1"] as? NSNumber)?.uint32Value ?? 4096
            p.firmwareBytes = (ev["firmware_bytes"] as? NSNumber)?.uint32Value ?? 0
            p.firmwareChunks = (ev["firmware_chunks"] as? NSNumber)?.uint32Value ?? 0
            p.chunk0 = (ev["chunk0"] as? NSNumber)?.uint32Value ?? 16384
            plan = p
            steps[.bootloader]?.bytesTotal = UInt64(p.bootloaderBytes)
            steps[.firmware]?.bytesTotal = UInt64(p.firmwareBytes)

        case "step":
            guard let id = ev["id"] as? String, let step = StepID(rawValue: id),
                  let state = ev["state"] as? String else { return }
            switch state {
            case "running":
                steps[step]?.phase = .running
            case "done":
                steps[step]?.phase = .done
                if let total = steps[step]?.total, total > 0 {
                    steps[step]?.done = total
                }
            case "failed":
                steps[step]?.phase = .failed
            default:
                break
            }

        case "progress":
            guard let id = ev["step"] as? String, let step = StepID(rawValue: id) else { return }
            steps[step]?.done = (ev["done"] as? NSNumber)?.uint32Value ?? steps[step]?.done ?? 0
            steps[step]?.total = (ev["total"] as? NSNumber)?.uint32Value ?? steps[step]?.total ?? 0
            steps[step]?.bytesDone = (ev["bytes_done"] as? NSNumber)?.uint64Value ?? 0
            steps[step]?.bytesTotal = (ev["bytes_total"] as? NSNumber)?.uint64Value ?? steps[step]?.bytesTotal ?? 0

        case "result":
            let ok = ev["ok"] as? Bool ?? false
            let step = (ev["step"] as? String).flatMap { StepID(rawValue: $0) }
            let message = ev["message"] as? String ?? ""
            outcome = FlashOutcome(ok: ok, step: step, message: message, exitCode: 0)
            if ok {
                for id in StepID.allCases where steps[id]?.phase != .pending {
                    steps[id]?.phase = .done
                }
            } else if let step {
                steps[step]?.phase = .failed
            }

        default:
            break
        }
    }

    private func appendLog(_ text: String) {
        let trimmed = text.hasSuffix("\r") ? String(text.dropLast()) : text
        if trimmed.trimmingCharacters(in: .whitespaces).isEmpty { return }
        let lower = trimmed.lowercased()
        let isError = lower.contains("error") || lower.contains("failed") || lower.contains("mismatch") ||
            lower.contains("unsupported") || lower.contains("invalid")
        logs.append(LogEntry(time: Date(), text: trimmed, isError: isError))
        if logs.count > 3000 {
            logs.removeFirst(logs.count - 3000)
        }
    }

    private func readerCompleted() {
        readerFinished = true
        tryFinish()
    }

    private func processCompleted(status: Int32) {
        pendingExitStatus = status
        tryFinish()
    }

    private func tryFinish() {
        guard isFlashing, readerFinished, let status = pendingExitStatus else { return }
        isFlashing = false
        helperProcess = nil

        if var out = outcome {
            out.exitCode = status
            if !out.ok, let step = out.step {
                steps[step]?.phase = .failed
            }
            outcome = out
            appendLog(out.ok ? "流程完成：成功（退出码 0）" : "流程结束：失败（退出码 \(status)）")
        } else {
            let ok = (status == 0)
            outcome = FlashOutcome(ok: ok, step: nil,
                                   message: ok ? "" : "恢复流程异常退出（退出码 \(status)）",
                                   exitCode: status)
            if !ok {
                for id in StepID.allCases where steps[id]?.phase == .running {
                    steps[id]?.phase = .failed
                }
            }
            appendLog(ok ? "流程完成：成功（退出码 0）" : "流程异常结束（退出码 \(status)）")
        }

        lastQuickSignature = nil
        Task {
            try? await Task.sleep(nanoseconds: 2_000_000_000)
            await self.probe()
        }
    }

    // MARK: Log export

    func copyLogs() {
        let pb = NSPasteboard.general
        pb.clearContents()
        pb.setString(logsPlainText, forType: .string)
    }

    func saveLogs() {
        let panel = NSSavePanel()
        panel.title = "保存日志"
        panel.nameFieldStringValue = "ipod-shuffle-restore-log.txt"
        panel.allowedContentTypes = [.plainText]
        if panel.runModal() == .OK, let url = panel.url {
            try? logsPlainText.write(to: url, atomically: true, encoding: .utf8)
        }
    }
}
