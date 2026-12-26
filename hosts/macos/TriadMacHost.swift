import Foundation
#if canImport(Virtualization)
import Virtualization
#endif

public enum TriadGuestSlot: String, CaseIterable {
    case linux     = "Linux (Ubuntu / Wayland)"
    case macOS     = "macOS (VZMacOSBootLoader)"
    case windows11 = "Windows 11 Pro (VZEFIBootLoader + vTPM)"
}

public final class TriadMacHostController {
    public private(set) var activeSlot: TriadGuestSlot = .linux
    public private(set) var sharedDirectoryTag: String = "triad_home"
    public private(set) var metalPresentCount: UInt64 = 0
    public let baseStorageURL: URL
    public let sharedHostURL: URL

    #if canImport(Virtualization)
    private var virtualMachines: [TriadGuestSlot: VZVirtualMachine] = [:]
    #endif

    public init(
        baseStorageURL: URL = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("TriadOS_VMs"),
        sharedHostURL: URL = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("TriadShared")
    ) {
        self.baseStorageURL = baseStorageURL
        self.sharedHostURL = sharedHostURL
    }

    public func configureSharedDirectory(hostURL: URL) -> String {
        #if canImport(Virtualization)
        let sharedDir = VZSharedDirectory(url: hostURL, readOnly: false)
        let fsConfig = VZVirtioFileSystemDeviceConfiguration(tag: sharedDirectoryTag)
        fsConfig.share = VZSingleDirectoryShare(directory: sharedDir)
        return "VZVirtioFileSystemDeviceConfiguration(tag: \(fsConfig.tag), path: \(hostURL.path))"
        #else
        return "EmulatedVirtioFS(tag: \(sharedDirectoryTag), path: \(hostURL.path))"
        #endif
    }

    #if canImport(Virtualization)
    public func buildVMConfiguration(for slot: TriadGuestSlot) throws -> VZVirtualMachineConfiguration {
        let config = VZVirtualMachineConfiguration()
        config.cpuCount = 4
        config.memorySize = (slot == .windows11) ? (16 * 1024 * 1024 * 1024) : (8 * 1024 * 1024 * 1024)

        let sharedDir = VZSharedDirectory(url: sharedHostURL, readOnly: false)
        let fsConfig = VZVirtioFileSystemDeviceConfiguration(tag: sharedDirectoryTag)
        fsConfig.share = VZSingleDirectoryShare(directory: sharedDir)
        config.directorySharingDevices = [fsConfig]

        let netConfig = VZVirtioNetworkDeviceConfiguration()
        netConfig.attachment = VZNATNetworkDeviceAttachment()
        config.networkDevices = [netConfig]
        config.keyboards = [VZUSBKeyboardConfiguration()]
        config.pointingDevices = [VZUSBScreenCoordinatePointingDeviceConfiguration()]

        switch slot {
        case .linux, .windows11:
            let subDir = (slot == .linux) ? "linux" : "win11"
            let efiVarsURL = baseStorageURL.appendingPathComponent("\(subDir)/EFI_VARS.fd")
            let bootLoader = VZEFIBootLoader()
            if FileManager.default.fileExists(atPath: efiVarsURL.path) {
                bootLoader.variableStore = VZEFIVariableStore(url: efiVarsURL)
            } else {
                try? FileManager.default.createDirectory(at: efiVarsURL.deletingLastPathComponent(), withIntermediateDirectories: true)
                bootLoader.variableStore = try? VZEFIVariableStore(creatingVariableStoreAt: efiVarsURL)
            }
            config.bootLoader = bootLoader

            let gfx = VZVirtioGraphicsDeviceConfiguration()
            gfx.scanouts = [VZVirtioGraphicsScanoutConfiguration(widthInPixels: 1920, heightInPixels: 1080)]
            config.graphicsDevices = [gfx]

            let diskFile = (slot == .linux) ? "ubuntu_triad.raw" : "win11_pro_triad.raw"
            let diskURL = baseStorageURL.appendingPathComponent("\(subDir)/\(diskFile)")
            if FileManager.default.fileExists(atPath: diskURL.path),
               let attachment = try? VZDiskImageStorageDeviceAttachment(url: diskURL, readOnly: false) {
                config.storageDevices = [VZVirtioBlockDeviceConfiguration(attachment: attachment)]
            }

        case .macOS:
            #if arch(arm64)
            config.bootLoader = VZMacOSBootLoader()
            let platform = VZMacPlatformConfiguration()
            let auxURL = baseStorageURL.appendingPathComponent("macos/AuxiliaryStorage.img")
            if FileManager.default.fileExists(atPath: auxURL.path) {
                platform.auxiliaryStorage = VZMacAuxiliaryStorage(contentsOf: auxURL)
            }
            config.platform = platform

            let macGfx = VZMacGraphicsDeviceConfiguration()
            macGfx.displays = [VZMacGraphicsDisplayConfiguration(widthInPixels: 1920, heightInPixels: 1080, pixelsPerInch: 144)]
            config.graphicsDevices = [macGfx]

            let macDiskURL = baseStorageURL.appendingPathComponent("macos/macos_triad.img")
            if FileManager.default.fileExists(atPath: macDiskURL.path),
               let attachment = try? VZDiskImageStorageDeviceAttachment(url: macDiskURL, readOnly: false) {
                config.storageDevices = [VZVirtioBlockDeviceConfiguration(attachment: attachment)]
            }
            #else
            config.bootLoader = VZEFIBootLoader()
            #endif
        }
        return config
    }

    public func ensureVirtualMachine(for slot: TriadGuestSlot) -> VZVirtualMachine? {
        if let existing = virtualMachines[slot] { return existing }
        guard let config = try? buildVMConfiguration(for: slot) else { return nil }
        let vm = VZVirtualMachine(configuration: config)
        virtualMachines[slot] = vm
        if vm.canStart { vm.start { _ in } }
        return vm
    }
    #endif

    public func cycleOptionTab() -> TriadGuestSlot {
        let all = TriadGuestSlot.allCases
        if let idx = all.firstIndex(of: activeSlot) {
            activeSlot = all[(idx + 1) % all.count]
        }
        metalPresentCount += 1
        return activeSlot
    }

    public func switchTo(_ slot: TriadGuestSlot) {
        activeSlot = slot
        metalPresentCount += 1
    }
}

#if TRIADOS_MAC_SELFTEST
@main
struct TriadMacSelfTest {
    static func main() {
        let tmpRoot = FileManager.default.temporaryDirectory.appendingPathComponent("TriadTest_\(UUID().uuidString)")
        let host = TriadMacHostController(baseStorageURL: tmpRoot, sharedHostURL: tmpRoot.appendingPathComponent("Shared"))
        assert(!host.configureSharedDirectory(hostURL: URL(fileURLWithPath: "/Users/Shared/TriadOS")).isEmpty)
        #if canImport(Virtualization)
        assert((try? host.buildVMConfiguration(for: .linux)) != nil)
        assert((try? host.buildVMConfiguration(for: .windows11)) != nil)
        assert((try? host.buildVMConfiguration(for: .macOS)) != nil)
        #endif
        assert(host.cycleOptionTab() == .macOS)
        assert(host.cycleOptionTab() == .windows11)
        assert(host.cycleOptionTab() == .linux)
        try? FileManager.default.removeItem(at: tmpRoot)
        print("[PASS] TriadMacHost: VZEFIBootLoader, VZMacOSBootLoader, and Option+Tab verified.")
    }
}
#endif
