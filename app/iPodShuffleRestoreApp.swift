import SwiftUI
import AppKit

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        if AppModel.shared.isFlashing {
            let alert = NSAlert()
            alert.messageText = "正在写入固件"
            alert.informativeText = "固件写入过程中退出会中断恢复流程。请等待流程结束（成功或失败）后再退出。"
            alert.alertStyle = .warning
            alert.addButton(withTitle: "继续等待")
            alert.runModal()
            return .terminateCancel
        }
        return .terminateNow
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }
}

@main
struct IPodShuffleRestoreApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var appDelegate
    @StateObject private var model = AppModel.shared

    var body: some Scene {
        WindowGroup("iPod Shuffle Restore") {
            ContentView()
                .environmentObject(model)
                .frame(minWidth: 760, minHeight: 640)
                .task { model.start() }
        }
        .defaultSize(width: 820, height: 860)
        .windowResizability(.contentMinSize)
        .commands {
            CommandGroup(replacing: .newItem) { }
        }
    }
}
