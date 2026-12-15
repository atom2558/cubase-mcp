// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// ~/Library/Application Support/cubase-mcp/access.json, the file the extension reads before every call (see the
// README, Security). The companion is the user's own editor for it; keys it does not know are kept.
import Foundation

public enum AccessMode: String, CaseIterable, Identifiable {
    case paused, observe, assist, full
    public var id: String { rawValue }

    public var label: String {
        switch self {
        case .paused: return "Paused"
        case .observe: return "Observe"
        case .assist: return "Assist"
        case .full: return "Full control"
        }
    }

    public var explanation: String {
        switch self {
        case .paused: return "Nothing, not even reading."
        case .observe: return "Read the project, render and analyze. No changes."
        case .assist: return "Changes that can be taken back. Cubase commands, recording and discarding plug-in settings only if you allow them."
        case .full: return "Everything."
        }
    }
}

public enum Consent: String, CaseIterable, Identifiable {
    case runCommand = "run_command", record, discard
    public var id: String { rawValue }
    public var label: String {
        switch self {
        case .runCommand: return "Run any Cubase command"
        case .record: return "Start recording"
        case .discard: return "Throw plug-in settings away (replace or remove a plug-in)"
        }
    }
}

public struct AccessFile {
    public var raw: JSON

    /** the name the companion calls the extension with; it keeps itself in assist so Revert works under observe */
    public static let companionClient = "cubase mcp companion"

    public init(raw: JSON = [:]) { self.raw = raw }

    public static var defaultURL: URL {
        FileManager.default.homeDirectoryForCurrentUser
            .appendingPathComponent("Library/Application Support/cubase-mcp/access.json")
    }

    /** a missing file is the extension's default (full); a broken one is reported, never overwritten silently */
    public static func load(from url: URL = defaultURL) throws -> AccessFile? {
        guard FileManager.default.fileExists(atPath: url.path) else { return nil }
        let data = try Data(contentsOf: url)
        guard let obj = try JSONSerialization.jsonObject(with: data) as? JSON else {
            throw MCPError.protocolError("access.json is not a JSON object")
        }
        return AccessFile(raw: obj)
    }

    public func save(to url: URL = defaultURL) throws {
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        let data = try JSONSerialization.data(withJSONObject: raw, options: [.prettyPrinted, .sortedKeys])
        try data.write(to: url, options: .atomic) // the extension never sees half a file
    }

    public var paused: Bool {
        get { raw["paused"] as? Bool ?? false }
        set { raw["paused"] = newValue }
    }

    public var defaultMode: AccessMode {
        get { AccessMode(rawValue: raw["default"] as? String ?? "full") ?? .observe }
        set { raw["default"] = newValue.rawValue }
    }

    public var clients: [(name: String, mode: AccessMode)] {
        let c = raw["clients"] as? [String: Any] ?? [:]
        return c.compactMap { k, v in (v as? String).map { (k, AccessMode(rawValue: $0) ?? .observe) } }
            .sorted { $0.name < $1.name }
    }

    public mutating func setClient(_ name: String, _ mode: AccessMode?) {
        var c = raw["clients"] as? [String: Any] ?? [:]
        let key = name.lowercased().trimmingCharacters(in: .whitespaces)
        guard !key.isEmpty else { return }
        c[key] = mode?.rawValue
        raw["clients"] = c
    }

    public var allowed: Set<Consent> {
        get { Set((raw["allow"] as? [String] ?? []).compactMap(Consent.init(rawValue:))) }
        set {
            let unknown = (raw["allow"] as? [String] ?? []).filter { Consent(rawValue: $0) == nil }
            raw["allow"] = (newValue.map(\.rawValue) + unknown).sorted()
        }
    }

    /** the mode a client gets: as the extension decides it (paused wins, longest name prefix, else the default) */
    public func mode(for client: String) -> AccessMode {
        if paused { return .paused }
        let l = client.lowercased()
        let match = clients.filter { l.hasPrefix($0.name) }.max { $0.name.count < $1.name.count }
        return match?.mode ?? defaultMode
    }

    /** before the first change through the companion: Revert and comparisons keep working under observe */
    public mutating func ensureCompanion() {
        if (raw["clients"] as? [String: Any])?[Self.companionClient] == nil {
            setClient(Self.companionClient, .assist)
        }
    }
}
