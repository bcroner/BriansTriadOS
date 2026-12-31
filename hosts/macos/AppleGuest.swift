import AppKit
import Virtualization

/// A guest run by Virtualization.framework: Linux, and macOS on Apple silicon.
@MainActor
final class AppleGuest: NSObject, Guest, VZVirtualMachineDelegate, VZVirtioSocketListenerDelegate {
    let os: GuestOS
    let view: NSView
    var onChange: () -> Void = {}
    private(set) var state = GuestState.stopped { didSet { onChange() } }
    private(set) var message = ""
    private let screen = VZVirtualMachineView()
    private let clipboard: ClipboardHub
    private var machine: VZVirtualMachine?
    private var agent: (connection: VZVirtioSocketConnection, stream: ClipboardStream)?
    private var progress: NSKeyValueObservation?
    private var startedAt = Date.distantPast

    init(_ os: GuestOS, clipboard: ClipboardHub) {
        self.os = os
        self.clipboard = clipboard
        view = screen
        super.init()
        screen.capturesSystemKeys = true
        screen.automaticallyReconfiguresDisplay = true
    }

    private func file(_ name: String) -> URL { Settings.folder(os).appendingPathComponent(name) }
    private func exists(_ url: URL) -> Bool { FileManager.default.fileExists(atPath: url.path) }
    var needsInstall: Bool { os == .macos && !exists(file("installed")) }

    // MARK: Power

    func start() {
        guard state == .stopped || state == .failed else { return }
        message = ""
        guard !needsInstall else {
            message = "macOS is not installed yet. Choose Install macOS from the Guest menu; it downloads about 15 GB from Apple."
            state = .stopped
            return
        }
        do {
            try Settings.provision()
            let configuration = try makeConfiguration()
            try configuration.validate()
            run(VZVirtualMachine(configuration: configuration))
        } catch { fail(error) }
    }

    private func run(_ vm: VZVirtualMachine) {
        adopt(vm)
        state = .starting
        vm.start { [weak self] result in
            MainActor.assumeIsolated {
                switch result {
                case .success:
                    self?.startedAt = Date()
                    self?.state = .running
                case .failure(let error): self?.fail(error)
                }
            }
        }
    }

    private func adopt(_ vm: VZVirtualMachine) {
        vm.delegate = self
        machine = vm
        screen.virtualMachine = vm
        if os == .macos, let socket = vm.socketDevices.first as? VZVirtioSocketDevice {
            let listener = VZVirtioSocketListener()
            listener.delegate = self
            socket.setSocketListener(listener, forPort: 7777)
        }
    }

    func stop() {
        guard state == .running, let machine else { return }
        do {
            try machine.requestStop()
            state = .stopping
        } catch { forceStop() }
    }

    func forceStop() {
        guard let machine, machine.canStop else { return }
        machine.stop { [weak self] error in
            MainActor.assumeIsolated { if let error { self?.fail(error) } else { self?.ended() } }
        }
    }

    private func ended() {
        dropAgent()
        screen.virtualMachine = nil
        machine = nil
        state = .stopped
    }
    private func fail(_ error: Error) {
        ended()
        let ns = error as NSError
        message = [ns.localizedDescription, ns.localizedFailureReason ?? ""].filter { !$0.isEmpty }.joined(separator: " ")
        state = .failed
    }

    nonisolated func guestDidStop(_ vm: VZVirtualMachine) {
        MainActor.assumeIsolated {
            // The firmware switches off when it finds nothing to boot; say so instead of just vanishing.
            if state == .running, Date().timeIntervalSince(startedAt) < 10 {
                message = "\(os.title) switched off right after starting, which usually means there is nothing to boot. Install it from an ARM64 ISO first."
            }
            ended()
        }
    }
    nonisolated func virtualMachine(_ vm: VZVirtualMachine, didStopWithError error: Error) { MainActor.assumeIsolated { fail(error) } }

    // MARK: Hardware

    func makeConfiguration() throws -> VZVirtualMachineConfiguration {
        let c = VZVirtualMachineConfiguration()
        c.cpuCount = min(max(Settings.cpus(os), VZVirtualMachineConfiguration.minimumAllowedCPUCount), VZVirtualMachineConfiguration.maximumAllowedCPUCount)
        c.memorySize = min(max(Settings.memory(os), VZVirtualMachineConfiguration.minimumAllowedMemorySize), VZVirtualMachineConfiguration.maximumAllowedMemorySize)

        let network = VZVirtioNetworkDeviceConfiguration()
        network.attachment = VZNATNetworkDeviceAttachment()
        network.macAddress = try stableMACAddress()
        c.networkDevices = [network]
        c.entropyDevices = [VZVirtioEntropyDeviceConfiguration()]
        c.memoryBalloonDevices = [VZVirtioTraditionalMemoryBalloonDeviceConfiguration()]
        c.keyboards = [VZUSBKeyboardConfiguration()]
        c.pointingDevices = [VZUSBScreenCoordinatePointingDeviceConfiguration()]
        let sound = VZVirtioSoundDeviceConfiguration()
        let output = VZVirtioSoundDeviceOutputStreamConfiguration()
        output.sink = VZHostAudioOutputStreamSink()
        sound.streams = [output]
        c.audioDevices = [sound]

        let disk = try VZDiskImageStorageDeviceAttachment(url: Settings.disk(os), readOnly: false, cachingMode: .cached, synchronizationMode: .fsync)
        c.storageDevices = [VZVirtioBlockDeviceConfiguration(attachment: disk)]

        let tag = os == .macos ? VZVirtioFileSystemDeviceConfiguration.macOSGuestAutomountTag : "triad_home"
        let share = VZVirtioFileSystemDeviceConfiguration(tag: tag)
        share.share = VZSingleDirectoryShare(directory: VZSharedDirectory(url: Settings.shared, readOnly: false))
        c.directorySharingDevices = [share]

        switch os {
        case .linux: try addLinux(to: c)
        case .macos: try addMac(to: c)
        case .win11: throw GuestError("Windows does not run on Virtualization.framework")
        }
        return c
    }

    private func addLinux(to c: VZVirtualMachineConfiguration) throws {
        let platform = VZGenericPlatformConfiguration()
        let id = file("machine-id")
        if let data = try? Data(contentsOf: id), let saved = VZGenericMachineIdentifier(dataRepresentation: data) {
            platform.machineIdentifier = saved
        } else {
            try platform.machineIdentifier.dataRepresentation.write(to: id)
        }
        c.platform = platform

        let loader = VZEFIBootLoader()
        let vars = file("efi-variables")
        loader.variableStore = exists(vars) ? VZEFIVariableStore(url: vars) : try VZEFIVariableStore(creatingVariableStoreAt: vars)
        c.bootLoader = loader

        // An empty disk does not boot, so the firmware falls through to the installer.
        let iso = Settings.get("linux.install_iso")
        if !iso.isEmpty {
            guard FileManager.default.isReadableFile(atPath: iso) else { throw GuestError("Installer not found: \(iso)") }
            c.storageDevices.append(VZUSBMassStorageDeviceConfiguration(attachment: try VZDiskImageStorageDeviceAttachment(url: URL(fileURLWithPath: iso), readOnly: true)))
        }

        let gpu = VZVirtioGraphicsDeviceConfiguration()
        gpu.scanouts = [VZVirtioGraphicsScanoutConfiguration(widthInPixels: 1920, heightInPixels: 1200)]
        c.graphicsDevices = [gpu]

        let console = VZVirtioConsoleDeviceConfiguration()
        let port = VZVirtioConsolePortConfiguration()
        port.name = VZSpiceAgentPortAttachment.spiceAgentPortName
        let spice = VZSpiceAgentPortAttachment()
        spice.sharesClipboard = true
        port.attachment = spice
        console.ports[0] = port
        c.consoleDevices = [console]
    }

    private func addMac(to c: VZVirtualMachineConfiguration) throws {
        #if arch(arm64)
        guard let model = (try? Data(contentsOf: file("hardware-model"))).flatMap(VZMacHardwareModel.init(dataRepresentation:)), model.isSupported,
              let id = (try? Data(contentsOf: file("machine-id"))).flatMap(VZMacMachineIdentifier.init(dataRepresentation:))
        else { throw GuestError("This macOS guest is incomplete or made for a different Mac. Choose Install macOS to set it up again.") }
        let platform = VZMacPlatformConfiguration()
        platform.hardwareModel = model
        platform.machineIdentifier = id
        platform.auxiliaryStorage = VZMacAuxiliaryStorage(url: file("auxiliary-storage"))
        c.platform = platform
        c.bootLoader = VZMacOSBootLoader()
        let gpu = VZMacGraphicsDeviceConfiguration()
        gpu.displays = [VZMacGraphicsDisplayConfiguration(widthInPixels: 2560, heightInPixels: 1600, pixelsPerInch: 144)]
        c.graphicsDevices = [gpu]
        c.keyboards = [VZMacKeyboardConfiguration()]
        c.pointingDevices = [VZMacTrackpadConfiguration(), VZUSBScreenCoordinatePointingDeviceConfiguration()]
        c.socketDevices = [VZVirtioSocketDeviceConfiguration()]
        #else
        throw GuestError("macOS guests need a Mac with Apple silicon.")
        #endif
    }

    /// Kept between starts so the guest keeps its address on the local network.
    private func stableMACAddress() throws -> VZMACAddress {
        let f = file("mac-address")
        if let s = try? String(contentsOf: f, encoding: .utf8), let a = VZMACAddress(string: s) { return a }
        let a = VZMACAddress.randomLocallyAdministered()
        try a.string.write(to: f, atomically: true, encoding: .utf8)
        return a
    }

    // MARK: Installing macOS

    func installMacOS() {
        #if arch(arm64)
        guard os == .macos, state == .stopped || state == .failed else { return }
        message = "Looking up the latest macOS…"
        state = .installing(0)
        Task {
            do { try await performInstall() } catch { fail(error) }
        }
        #endif
    }

    #if arch(arm64)
    private func performInstall() async throws {
        try Settings.provision()
        let latest = try await VZMacOSRestoreImage.latestSupported
        let ipsw = file("restore-\(latest.buildVersion).ipsw")
        if !exists(ipsw) {
            message = "Downloading macOS \(latest.operatingSystemVersion.majorVersion).\(latest.operatingSystemVersion.minorVersion) from Apple"
            try await Downloader().run(latest.url, to: ipsw) { [weak self] f in
                DispatchQueue.main.async { self?.state = .installing(f) }
            }
        }
        let image = try await VZMacOSRestoreImage.image(from: ipsw)
        guard let needs = image.mostFeaturefulSupportedConfiguration else { throw GuestError("This Mac cannot run that macOS version as a guest.") }

        // Only now, with everything in hand, replace whatever an earlier attempt left.
        try? FileManager.default.removeItem(at: file("installed"))
        try needs.hardwareModel.dataRepresentation.write(to: file("hardware-model"))
        try VZMacMachineIdentifier().dataRepresentation.write(to: file("machine-id"))
        _ = try VZMacAuxiliaryStorage(creatingStorageAt: file("auxiliary-storage"), hardwareModel: needs.hardwareModel, options: .allowOverwrite)
        let c = try makeConfiguration()
        c.cpuCount = max(c.cpuCount, needs.minimumSupportedCPUCount)
        c.memorySize = max(c.memorySize, needs.minimumSupportedMemorySize)
        try c.validate()

        message = "Installing macOS"
        state = .installing(0)
        let vm = VZVirtualMachine(configuration: c)
        adopt(vm)
        let installer = VZMacOSInstaller(virtualMachine: vm, restoringFromImageAt: ipsw)
        progress = installer.progress.observe(\.fractionCompleted) { [weak self] p, _ in
            let f = p.fractionCompleted
            DispatchQueue.main.async { if case .installing = self?.state { self?.state = .installing(f) } }
        }
        defer { progress = nil }
        try await withCheckedThrowingContinuation { (k: CheckedContinuation<Void, Error>) in
            installer.install { k.resume(with: $0) }
        }
        try Data().write(to: file("installed"))
        try? FileManager.default.removeItem(at: ipsw)
        message = ""
        if machine != nil { state = .running } // the installer leaves the new system booted
    }
    #endif

    // MARK: Clipboard agent in the macOS guest

    nonisolated func listener(_ l: VZVirtioSocketListener, shouldAcceptNewConnection connection: VZVirtioSocketConnection, from device: VZVirtioSocketDevice) -> Bool {
        MainActor.assumeIsolated {
            dropAgent()
            let stream = ClipboardStream(fd: connection.fileDescriptor) { [weak self] in
                MainActor.assumeIsolated {
                    guard let self, self.agent?.connection === connection else { return }
                    self.dropAgent()
                }
            }
            agent = (connection, stream)
            clipboard.attach(os, send: { stream.send($0) }, take: { stream.take() })
            return true
        }
    }
    private func dropAgent() {
        guard let a = agent else { return }
        agent = nil
        clipboard.detach(os)
        a.stream.close()
        a.connection.close()
    }
}

private final class Downloader: NSObject, URLSessionDownloadDelegate {
    private var report: (Double) -> Void = { _ in }
    private var target = URL(fileURLWithPath: "/")
    private var done: CheckedContinuation<Void, Error>?
    private var moveError: Error?

    func run(_ url: URL, to target: URL, report: @escaping (Double) -> Void) async throws {
        self.report = report
        self.target = target
        let session = URLSession(configuration: .default, delegate: self, delegateQueue: nil)
        defer { session.finishTasksAndInvalidate() }
        try await withCheckedThrowingContinuation { (k: CheckedContinuation<Void, Error>) in
            done = k
            session.downloadTask(with: url).resume()
        }
    }
    func urlSession(_ s: URLSession, downloadTask t: URLSessionDownloadTask, didWriteData: Int64, totalBytesWritten w: Int64, totalBytesExpectedToWrite e: Int64) {
        if e > 0 { report(Double(w) / Double(e)) }
    }
    func urlSession(_ s: URLSession, downloadTask t: URLSessionDownloadTask, didFinishDownloadingTo location: URL) {
        do {
            if let http = t.response as? HTTPURLResponse, http.statusCode != 200 { throw GuestError("Apple's server answered \(http.statusCode)") }
            try FileManager.default.moveItem(at: location, to: target)
        } catch { moveError = error }
    }
    func urlSession(_ s: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
        if let e = error ?? moveError { done?.resume(throwing: e) } else { done?.resume() }
        done = nil
    }
}
