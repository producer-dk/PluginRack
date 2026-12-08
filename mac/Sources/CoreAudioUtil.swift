import CoreAudio
import Foundation

let rackProductName = Bundle.main.object(forInfoDictionaryKey: "CFBundleDisplayName") as? String ?? "dk PLUG-IN-RACK"

struct CAError: Error, CustomStringConvertible {
    let what: String
    let status: OSStatus
    var description: String { "\(what) failed (OSStatus \(status))" }
}

@inline(__always)
func check(_ status: OSStatus, _ what: String) throws {
    if status != noErr { throw CAError(what: what, status: status) }
}

func addr(_ sel: AudioObjectPropertySelector,
          _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal) -> AudioObjectPropertyAddress {
    AudioObjectPropertyAddress(mSelector: sel, mScope: scope, mElement: kAudioObjectPropertyElementMain)
}

func getScalar<T>(_ obj: AudioObjectID, _ sel: AudioObjectPropertySelector,
                  _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal, _ initial: T) throws -> T {
    var a = addr(sel, scope)
    var size = UInt32(MemoryLayout<T>.size)
    var v = initial
    try check(AudioObjectGetPropertyData(obj, &a, 0, nil, &size, &v), "get property \(sel)")
    return v
}

func getString(_ obj: AudioObjectID, _ sel: AudioObjectPropertySelector) -> String? {
    var a = addr(sel)
    var size = UInt32(MemoryLayout<Unmanaged<CFString>?>.size)
    var v: Unmanaged<CFString>?
    guard AudioObjectGetPropertyData(obj, &a, 0, nil, &size, &v) == noErr, let v else { return nil }
    return v.takeRetainedValue() as String
}

struct OutputDevice: Identifiable, Hashable {
    let id: AudioObjectID
    let uid: String
    let name: String
}

enum CA {
    static func defaultOutputDevice() throws -> AudioObjectID {
        try getScalar(AudioObjectID(kAudioObjectSystemObject), kAudioHardwarePropertyDefaultOutputDevice,
                      kAudioObjectPropertyScopeGlobal, AudioObjectID(0))
    }

    static func setDefaultOutputDevice(_ dev: AudioObjectID) throws {
        var a = addr(kAudioHardwarePropertyDefaultOutputDevice)
        var v = dev
        try check(AudioObjectSetPropertyData(AudioObjectID(kAudioObjectSystemObject), &a, 0, nil,
                                             UInt32(MemoryLayout<AudioObjectID>.size), &v), "set default output device")
    }

    /// Calls `handler` on the main queue whenever the system property changes.
    static func observeSystem(_ sel: AudioObjectPropertySelector, _ handler: @escaping () -> Void) {
        var a = addr(sel)
        AudioObjectAddPropertyListenerBlock(AudioObjectID(kAudioObjectSystemObject), &a, DispatchQueue.main) { _, _ in handler() }
    }

    static func outputChannelCount(_ dev: AudioObjectID) -> Int {
        channelCount(dev, kAudioObjectPropertyScopeOutput)
    }

    static func inputChannelCount(_ dev: AudioObjectID) -> Int {
        channelCount(dev, kAudioObjectPropertyScopeInput)
    }

    static func channelCount(_ dev: AudioObjectID, _ scope: AudioObjectPropertyScope) -> Int {
        var a = addr(kAudioDevicePropertyStreamConfiguration, scope)
        var size: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(dev, &a, 0, nil, &size) == noErr, size > 0 else { return 0 }
        let raw = UnsafeMutableRawPointer.allocate(byteCount: Int(size), alignment: 16)
        defer { raw.deallocate() }
        guard AudioObjectGetPropertyData(dev, &a, 0, nil, &size, raw) == noErr else { return 0 }
        let abl = UnsafeMutableAudioBufferListPointer(raw.assumingMemoryBound(to: AudioBufferList.self))
        return abl.reduce(0) { $0 + Int($1.mNumberChannels) }
    }

    static func outputDevices() -> [OutputDevice] {
        var a = addr(kAudioHardwarePropertyDevices)
        var size: UInt32 = 0
        let sys = AudioObjectID(kAudioObjectSystemObject)
        guard AudioObjectGetPropertyDataSize(sys, &a, 0, nil, &size) == noErr else { return [] }
        var ids = [AudioObjectID](repeating: 0, count: Int(size) / MemoryLayout<AudioObjectID>.size)
        guard AudioObjectGetPropertyData(sys, &a, 0, nil, &size, &ids) == noErr else { return [] }
        return ids.compactMap { id in
            guard outputChannelCount(id) > 0,
                  let uid = getString(id, kAudioDevicePropertyDeviceUID),
                  let name = getString(id, kAudioObjectPropertyName) else { return nil }
            if uid.hasPrefix("com.pluginrack.") { return nil }
            return OutputDevice(id: id, uid: uid, name: name)
        }
    }

    static func ownProcessObject() throws -> AudioObjectID {
        var a = addr(kAudioHardwarePropertyTranslatePIDToProcessObject)
        var pid = ProcessInfo.processInfo.processIdentifier
        var obj = AudioObjectID(0)
        var size = UInt32(MemoryLayout<AudioObjectID>.size)
        try check(AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &a,
                                             UInt32(MemoryLayout<pid_t>.size), &pid, &size, &obj),
                  "translate PID to process object")
        return obj
    }
}
