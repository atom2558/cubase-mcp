// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// What the menu bar shows: one of five states, derived from what could be observed. Pure, so every state can be
// tested without Cubase.
import Foundation

public enum ConnectionState: Equatable {
    case cubaseClosed
    case extensionInactive // Cubase runs, nothing listens: the extension is not activated (or still loading)
    case connectionFailed(String)
    case noProject
    case ready

    public var title: String {
        switch self {
        case .cubaseClosed: return "Cubase is not running"
        case .extensionInactive: return "Extension not active"
        case .connectionFailed: return "Connection problem"
        case .noProject: return "No project open"
        case .ready: return "Ready"
        }
    }

    /** what to do, in one sentence */
    public var advice: String {
        switch self {
        case .cubaseClosed: return "Start Cubase. Assistants can connect as soon as a project is open."
        case .extensionInactive:
            return "Cubase is running but the extension does not answer. If Cubase is still starting, wait a moment; otherwise activate Cubase MCP (Setup shows how)."
        case let .connectionFailed(why): return "The extension answered with an error: \(why). Try Reconnect; if it stays, quit and restart Cubase."
        case .noProject: return "Open or create a project in Cubase."
        case .ready: return "Assistants can read and edit the open project."
        }
    }

    /** SF Symbol; the state is always written out next to it, never shown by color alone */
    public var symbol: String {
        switch self {
        case .cubaseClosed: return "moon.zzz"
        case .extensionInactive: return "puzzlepiece.extension"
        case .connectionFailed: return "exclamationmark.triangle"
        case .noProject: return "doc.badge.plus"
        case .ready: return "checkmark.circle"
        }
    }

    public var isReady: Bool { self == .ready }
}

public struct Observation {
    public var cubaseRunning: Bool
    public var status: JSON?    // cubase_status, if it answered
    public var error: MCPError? // why not

    public init(cubaseRunning: Bool, status: JSON? = nil, error: MCPError? = nil) {
        self.cubaseRunning = cubaseRunning
        self.status = status
        self.error = error
    }
}

public func deriveState(_ o: Observation) -> ConnectionState {
    if let status = o.status {
        let cubase = status["cubase"] as? JSON ?? [:]
        if cubase["running_in_cubase"] as? Bool != true {
            return .connectionFailed("the server on this port is not running inside Cubase (a test host?)")
        }
        let project = status["project"] as? JSON
        if let err = project?["error"] as? String { return .connectionFailed(err) }
        if project?["open"] as? Bool == false { return .noProject }
        return .ready
    }
    switch o.error {
    case .notReachable?: return o.cubaseRunning ? .extensionInactive : .cubaseClosed
    case let e?: return o.cubaseRunning ? .connectionFailed(e.description) : .cubaseClosed
    case nil: return o.cubaseRunning ? .extensionInactive : .cubaseClosed
    }
}

/** Cubase's bundle identifiers start with this ("com.steinberg.cubase16", ...) */
public func isCubaseBundle(_ id: String?) -> Bool {
    guard let id = id?.lowercased() else { return false }
    return id.hasPrefix("com.steinberg.cubase")
}
