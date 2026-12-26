import SwiftUI
#if canImport(AppKit)
import AppKit
#endif
#if canImport(Virtualization)
import Virtualization
#endif

@MainActor
public final class TriadWorkspaceViewModel: ObservableObject {
    @Published public var activeSlot: TriadGuestSlot = .linux
    @Published public var sharedFolderPath: String
    @Published public var statusMessage: String = "Ready — Press Option+Tab or click a tab to switch OS"

    public let hostController = TriadMacHostController()

    public init() {
        self.sharedFolderPath = hostController.sharedHostURL.path
    }

    public func select(_ slot: TriadGuestSlot) {
        hostController.switchTo(slot)
        activeSlot = hostController.activeSlot
        #if canImport(Virtualization)
        let vm = hostController.ensureVirtualMachine(for: slot)
        let stateStr = (vm?.state == .running) ? "Running" : "Bootloader Ready (Provision Disks in ~/TriadOS_VMs)"
        statusMessage = "Focused: \(slot.rawValue) [\(stateStr)] | Present #\(hostController.metalPresentCount)"
        #else
        statusMessage = "Focused: \(slot.rawValue) | Present #\(hostController.metalPresentCount)"
        #endif
    }

    public func cycleNext() {
        select(hostController.cycleOptionTab())
    }
}

#if canImport(Virtualization) && canImport(AppKit)
struct VZGuestViewportRepresentable: NSViewRepresentable {
    let slot: TriadGuestSlot
    let controller: TriadMacHostController

    func makeNSView(context: Context) -> VZVirtualMachineView {
        let view = VZVirtualMachineView()
        view.capturesSystemKeys = true
        view.virtualMachine = controller.ensureVirtualMachine(for: slot)
        return view
    }

    func updateNSView(_ nsView: VZVirtualMachineView, context: Context) {
        nsView.capturesSystemKeys = true
        nsView.virtualMachine = controller.ensureVirtualMachine(for: slot)
    }
}
#endif

public struct TriadMainWorkspaceView: View {
    @StateObject private var vm = TriadWorkspaceViewModel()

    public init() {}

    public var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 8) {
                ForEach(TriadGuestSlot.allCases, id: \.self) { slot in
                    Button(action: { vm.select(slot) }) {
                        HStack(spacing: 6) {
                            Circle()
                                .fill(vm.activeSlot == slot ? Color.green : Color.gray.opacity(0.4))
                                .frame(width: 8, height: 8)
                            Text(slot.rawValue)
                                .font(.system(size: 13, weight: vm.activeSlot == slot ? .semibold : .regular))
                        }
                        .padding(.horizontal, 12)
                        .padding(.vertical, 6)
                        .background(vm.activeSlot == slot ? Color.accentColor.opacity(0.22) : Color.clear)
                        .cornerRadius(6)
                    }
                    .buttonStyle(.plain)
                }
                Spacer()
                Button("Cycle OS (⌥Tab)") { vm.cycleNext() }
                    .keyboardShortcut(.tab, modifiers: [.option])
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 8)
            .background(Color(NSColor.windowBackgroundColor))

            Divider()

            ZStack {
                Color.black
                #if canImport(Virtualization) && canImport(AppKit)
                VZGuestViewportRepresentable(slot: vm.activeSlot, controller: vm.hostController)
                #endif
                VStack(spacing: 10) {
                    Text(vm.activeSlot.rawValue)
                        .font(.title2.bold())
                        .foregroundColor(.white)
                    Text("virtio-fs Shared Mount: \(vm.sharedFolderPath)")
                        .font(.caption.monospaced())
                        .foregroundColor(.white.opacity(0.75))
                    Text(vm.statusMessage)
                        .font(.footnote)
                        .foregroundColor(.green)
                }
                .padding(20)
                .background(Color.black.opacity(0.65))
                .cornerRadius(12)
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .frame(minWidth: 1024, minHeight: 680)
    }
}

@main
struct BriansTriadOSApp: App {
    var body: some Scene {
        WindowGroup("BriansTriadOS — Multi-OS Workspace") {
            TriadMainWorkspaceView()
        }
    }
}
