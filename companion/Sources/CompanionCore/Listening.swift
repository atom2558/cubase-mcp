// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// A/B listening (issues #13, #14): loudness matching by playback gain, when a difference signal makes sense, and the
// record of one comparison (A before an edit, B after it, the change sets in between, the decision).
import Foundation

public struct Metrics: Codable, Equatable {
    public var lufs: Double?       // integrated; nil = silent or too short
    public var truePeak: Double?   // dBTP
    public var lra: Double?        // loudness range, LU
    public var correlation: Double?
    public var seconds: Double
    public var sampleRate: Double

    public init(lufs: Double?, truePeak: Double?, lra: Double? = nil, correlation: Double? = nil, seconds: Double, sampleRate: Double) {
        self.lufs = lufs
        self.truePeak = truePeak
        self.lra = lra
        self.correlation = correlation
        self.seconds = seconds
        self.sampleRate = sampleRate
    }

    /** from analyze_audio's structured result */
    public init(analysis a: JSON) {
        let loud = a["loudness"] as? JSON ?? [:]
        let silent = a["silent"] as? Bool ?? false
        lufs = silent ? nil : loud["integrated_lufs"] as? Double
        truePeak = silent ? nil : (a["level"] as? JSON)?["true_peak_dbtp"] as? Double
        lra = silent ? nil : loud["range_lu"] as? Double
        correlation = (a["stereo"] as? JSON)?["correlation"] as? Double
        seconds = a["length_s"] as? Double ?? 0
        sampleRate = a["sample_rate"] as? Double ?? 0
    }
}

public struct LevelMatch: Equatable {
    public var gainA: Double // dB applied while playing A (never above 0: matching never adds gain, so it cannot clip)
    public var gainB: Double
    public var matched: Bool
    public var note: String
}

/** The louder version is turned down to the quieter one. Silence or a missing measurement: no matching, said so. */
public func matchLevels(_ a: Metrics, _ b: Metrics, enabled: Bool = true) -> LevelMatch {
    guard enabled else { return LevelMatch(gainA: 0, gainB: 0, matched: false, note: "Level matching is off: you hear both as rendered.") }
    guard let la = a.lufs, let lb = b.lufs else {
        let which = a.lufs == nil && b.lufs == nil ? "Both are silent" : (a.lufs == nil ? "A is silent" : "B is silent")
        return LevelMatch(gainA: 0, gainB: 0, matched: false, note: "\(which): nothing to match, you hear both as rendered.")
    }
    let target = min(la, lb)
    let ga = (target - la * 1.0), gb = (target - lb)
    let diff = lb - la
    let note = abs(diff) < 0.05 ? "Both are equally loud (\(fmt(la)) LUFS)."
        : String(format: "B is %.1f dB %@ than A; the louder one is turned down while you listen. The files stay as they are.", abs(diff), diff > 0 ? "louder" : "quieter")
    return LevelMatch(gainA: ga, gainB: gb, matched: true, note: note)
}

private func fmt(_ v: Double) -> String { String(format: "%.1f", v) }

/** a B-minus-A signal only means something when both cover the same samples */
public func differenceAllowed(_ a: Metrics, _ b: Metrics) -> (Bool, String) {
    if a.sampleRate != b.sampleRate { return (false, "different sample rates") }
    if abs(a.seconds - b.seconds) > 0.002 { return (false, String(format: "different lengths (%.3f s and %.3f s)", a.seconds, b.seconds)) }
    return (true, "")
}

public func dbToGain(_ db: Double) -> Float { Float(pow(10.0, db / 20.0)) }

//------------------------------------------------------------------------
public struct Comparison: Codable, Identifiable, Equatable {
    public enum Status: String, Codable {
        case waitingForEdit // A is rendered; the assistant has not changed anything yet
        case readyToRenderB
        case ready          // A and B can be compared
        case bFailed
        case kept
        case reverted
        case partlyReverted
        case projectGone    // the project was closed: nothing can be rendered or reverted any more
    }

    public var id: String
    public var created: Date
    public var projectId: String
    public var projectName: String
    public var from: String
    public var to: String
    public var tracks: [String]
    public var aFile: String
    public var aMetrics: Metrics?
    public var bFile: String?
    public var bMetrics: Metrics?
    public var changeSets: [String] // ids, oldest first: everything changed between A and B
    public var changeSetNames: [String]
    public var status: Status
    public var message: String?

    public init(id: String, created: Date, projectId: String, projectName: String, from: String, to: String, tracks: [String], aFile: String) {
        self.id = id
        self.created = created
        self.projectId = projectId
        self.projectName = projectName
        self.from = from
        self.to = to
        self.tracks = tracks
        self.aFile = aFile
        changeSets = []
        changeSetNames = []
        status = .waitingForEdit
    }

    /** the change sets made after A in A's project, by anyone but the companion, oldest first */
    public static func changesSince(_ sets: [JSON], project: String, aTime: Date, companion: String = AccessFile.companionClient) -> [(id: String, name: String)] {
        let f = DateFormatter()
        f.locale = Locale(identifier: "en_US_POSIX")
        f.dateFormat = "yyyy-MM-dd'T'HH:mm:ss"
        // the extension prints whole seconds: a set in the same second as A counts (A is rendered before the edit)
        let floor = Date(timeIntervalSince1970: aTime.timeIntervalSince1970.rounded(.down))
        return sets.compactMap { s -> (Date, String, String)? in
            guard let id = s["change_set"] as? String, let started = (s["started"] as? String).flatMap(f.date(from:)),
                  started >= floor, (s["project"] as? String ?? project) == project,
                  !((s["client"] as? String ?? "").lowercased().hasPrefix(companion)),
                  !["reverted"].contains(s["status"] as? String ?? "") else { return nil }
            return (started, id, s["name"] as? String ?? id)
        }
        .sorted { ($0.0, Int($0.1.dropFirst(3)) ?? 0) < ($1.0, Int($1.1.dropFirst(3)) ?? 0) }
        .map { ($0.1, $0.2) }
    }
}

/** comparisons live in ~/Library/Application Support/cubase-mcp/comparisons/<id>/ (renders copied out of the
 *  rolling render cache, so they are not removed while compared; record.json survives a restart) */
public struct ComparisonStore {
    public let root: URL

    public init(root: URL = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Library/Application Support/cubase-mcp/comparisons")) {
        self.root = root
    }

    public func folder(_ id: String) -> URL { root.appendingPathComponent(id, isDirectory: true) }

    public func save(_ c: Comparison) throws {
        try FileManager.default.createDirectory(at: folder(c.id), withIntermediateDirectories: true)
        let enc = JSONEncoder()
        enc.dateEncodingStrategy = .deferredToDate // exact: ISO 8601 drops fractions, 1970-based loses bits
        enc.outputFormatting = [.prettyPrinted, .sortedKeys]
        try enc.encode(c).write(to: folder(c.id).appendingPathComponent("record.json"), options: .atomic)
    }

    public func all() -> [Comparison] {
        let dec = JSONDecoder()
        dec.dateDecodingStrategy = .deferredToDate
        let dirs = (try? FileManager.default.contentsOfDirectory(at: root, includingPropertiesForKeys: nil)) ?? []
        return dirs.compactMap { try? dec.decode(Comparison.self, from: Data(contentsOf: $0.appendingPathComponent("record.json"))) }
            .sorted { $0.created > $1.created }
    }

    /** copies a render into the comparison's folder (the render cache keeps only the newest 50) */
    public func keep(render: String, as name: String, in id: String) throws -> String {
        let dest = folder(id).appendingPathComponent(name + "." + (render as NSString).pathExtension)
        try FileManager.default.createDirectory(at: folder(id), withIntermediateDirectories: true)
        if FileManager.default.fileExists(atPath: dest.path) { try FileManager.default.removeItem(at: dest) }
        try FileManager.default.copyItem(at: URL(fileURLWithPath: render), to: dest)
        return dest.path
    }

    /** removes one comparison's own folder (its copies and record), to the Trash */
    public func remove(_ id: String) throws {
        var trashed: NSURL?
        try FileManager.default.trashItem(at: folder(id), resultingItemURL: &trashed)
    }
}
