// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// What is installed where, the previous version kept by install.sh for a rollback, and the latest release
// (issue #15). Paths are relative to a home folder so tests can use a throwaway one.
import Foundation

public struct Installation {
    public let home: URL

    public init(home: URL = FileManager.default.homeDirectoryForCurrentUser) { self.home = home }

    public var userExtension: URL { home.appendingPathComponent("Library/Audio/Plug-Ins/VST3/CubaseMCP.vst3") }
    public var userBridge: URL { home.appendingPathComponent("Library/Application Support/cubase-mcp/bin/cubase-mcp-stdio") }
    public var previousFolder: URL { home.appendingPathComponent("Library/Application Support/cubase-mcp/previous") }
    public var previousExtension: URL { previousFolder.appendingPathComponent("CubaseMCP.vst3") }
    public var previousBridge: URL { previousFolder.appendingPathComponent("cubase-mcp-stdio") }
    /** the signed .pkg installs here (for all users) */
    public static let systemExtension = URL(fileURLWithPath: "/Library/Audio/Plug-Ins/VST3/CubaseMCP.vst3")

    public static func bundleVersion(_ bundle: URL) -> String? {
        let plist = bundle.appendingPathComponent("Contents/Info.plist")
        guard let d = NSDictionary(contentsOf: plist) else { return nil }
        return d["CFBundleShortVersionString"] as? String
    }

    public var extensionVersion: String? { Self.bundleVersion(userExtension) ?? Self.bundleVersion(Self.systemExtension) }
    public var previousVersion: String? { Self.bundleVersion(previousExtension) }

    /** both a per-user and a system copy: Cubase would find the same plug-in class twice */
    public func duplicate(systemPath: URL = Installation.systemExtension) -> Bool {
        let fm = FileManager.default
        return fm.fileExists(atPath: userExtension.path) && fm.fileExists(atPath: systemPath.path)
    }

    public enum RollbackError: Error, CustomStringConvertible {
        case cubaseRunning, nothingToRollBack, failed(String)
        public var description: String {
            switch self {
            case .cubaseRunning: return "Quit Cubase first: the extension can only be replaced while Cubase is closed."
            case .nothingToRollBack: return "No previous version is kept (install.sh keeps the one it replaces)."
            case let .failed(why): return "Rollback failed: \(why). The installed version was left as it was."
            }
        }
    }

    /** swaps the installed and the kept previous version (extension and bridge); running it again goes forward */
    public func rollback(cubaseRunning: Bool) throws -> (from: String?, to: String?) {
        if cubaseRunning { throw RollbackError.cubaseRunning }
        let fm = FileManager.default
        guard fm.fileExists(atPath: previousExtension.path) else { throw RollbackError.nothingToRollBack }
        let from = Self.bundleVersion(userExtension), to = Self.bundleVersion(previousExtension)
        let swap = previousFolder.appendingPathComponent(".swap-\(getpid())")
        do {
            try fm.createDirectory(at: swap, withIntermediateDirectories: true)
            try fm.createDirectory(at: userExtension.deletingLastPathComponent(), withIntermediateDirectories: true)
            try fm.createDirectory(at: userBridge.deletingLastPathComponent(), withIntermediateDirectories: true)
            for (cur, prev) in [(userExtension, previousExtension), (userBridge, previousBridge)] {
                let tmp = swap.appendingPathComponent(cur.lastPathComponent)
                let hadCur = fm.fileExists(atPath: cur.path)
                if hadCur { try fm.moveItem(at: cur, to: tmp) }
                if fm.fileExists(atPath: prev.path) { try fm.moveItem(at: prev, to: cur) }
                if hadCur { try fm.moveItem(at: tmp, to: prev) }
            }
            try? fm.removeItem(at: swap)
        } catch {
            throw RollbackError.failed(error.localizedDescription)
        }
        return (from, to)
    }
}

public struct Release {
    public var version: String
    public var notes: String
    public var url: URL
    public var assets: [String]

    /** from GitHub's /releases/latest answer */
    public init?(github j: JSON) {
        guard let tag = j["tag_name"] as? String, let u = (j["html_url"] as? String).flatMap(URL.init(string:)) else { return nil }
        version = tag.hasPrefix("v") ? String(tag.dropFirst()) : tag
        notes = j["body"] as? String ?? ""
        url = u
        assets = ((j["assets"] as? [JSON]) ?? []).compactMap { $0["name"] as? String }
    }

    public static let latestURL = URL(string: "https://api.github.com/repos/johannhartmann/cubase-mcp/releases/latest")!
}

/** numeric comparison of "1.2.10" style versions; true if a is newer than b */
public func isNewer(_ a: String, than b: String) -> Bool {
    let pa = a.split(separator: ".").map { Int($0) ?? 0 }, pb = b.split(separator: ".").map { Int($0) ?? 0 }
    for i in 0 ..< max(pa.count, pb.count) {
        let x = i < pa.count ? pa[i] : 0, y = i < pb.count ? pb[i] : 0
        if x != y { return x > y }
    }
    return false
}
