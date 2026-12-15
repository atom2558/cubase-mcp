// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// Events from the extension (docs/events.md): an events/stream subscription of the MCP Events extension
// (2026-07-28, SSE), reconnected with its cursor, and what the companion keeps of them: the user's own edits in
// Cubase, so Activity can say which change sets were changed by hand since.
import Foundation

/** One subscription to events/stream; delivers each event's occurrence ({eventId, name, timestamp, data}). */
public final class EventStream: @unchecked Sendable {
    public let name: String
    public let arguments: JSON
    private let port: Int
    private let clientName: String
    private let session: URLSession
    private var task: Task<Void, Never>?
    private var cursor: Any = NSNull() // null: from now

    public init(port: Int = MCPClient.defaultPort, clientName: String = "Cubase MCP companion", name: String, arguments: JSON = [:]) {
        self.port = port
        self.clientName = clientName
        self.name = name
        self.arguments = arguments
        let cfg = URLSessionConfiguration.ephemeral
        cfg.timeoutIntervalForRequest = 90        // heartbeats come every 15 s
        cfg.timeoutIntervalForResource = 24 * 3600 // the stream stays open
        cfg.connectionProxyDictionary = [:]
        session = URLSession(configuration: cfg)
    }

    /** Runs until stop(); reconnects after 2 s when the stream ends (Cubase restarted, paused, not reachable). */
    public func start(onEvent: @escaping @Sendable (JSON) -> Void, onConnected: (@Sendable (Bool) -> Void)? = nil) {
        task?.cancel()
        task = Task { [weak self] in
            while !Task.isCancelled {
                guard let self else { return }
                do {
                    try await self.once(onEvent: onEvent, onConnected: onConnected)
                } catch {}
                onConnected?(false)
                try? await Task.sleep(nanoseconds: 2_000_000_000)
            }
        }
    }

    public func stop() {
        task?.cancel()
        task = nil
    }

    private func once(onEvent: @escaping @Sendable (JSON) -> Void, onConnected: (@Sendable (Bool) -> Void)?) async throws {
        let version = "2026-07-28"
        let params: JSON = ["name": name, "arguments": arguments, "cursor": cursor, "heartbeatMs": 15000,
                            "_meta": ["io.modelcontextprotocol/protocolVersion": version,
                                      "io.modelcontextprotocol/clientInfo": ["name": clientName, "version": "1"]]]
        let body: JSON = ["jsonrpc": "2.0", "id": 1, "method": "events/stream", "params": params]
        var req = URLRequest(url: URL(string: "http://127.0.0.1:\(port)/mcp")!)
        req.httpMethod = "POST"
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.setValue("text/event-stream", forHTTPHeaderField: "Accept")
        req.setValue(version, forHTTPHeaderField: "MCP-Protocol-Version")
        req.setValue("events/stream", forHTTPHeaderField: "Mcp-Method")
        req.setValue(name, forHTTPHeaderField: "Mcp-Name")
        req.setValue(clientName, forHTTPHeaderField: "User-Agent")
        req.httpBody = try JSONSerialization.data(withJSONObject: body)
        let (bytes, response) = try await session.bytes(for: req)
        guard (response as? HTTPURLResponse)?.statusCode == 200 else { return }
        for try await line in bytes.lines {
            if Task.isCancelled { return }
            guard line.hasPrefix("data:"), let d = line.dropFirst(5).trimmingCharacters(in: .whitespaces).data(using: .utf8),
                  let msg = try? JSONSerialization.jsonObject(with: d) as? JSON else { continue }
            if msg["result"] != nil || msg["error"] != nil { return } // the server closed the subscription
            let p = msg["params"] as? JSON ?? [:]
            if let c = p["cursor"] as? String { cursor = c }
            switch msg["method"] as? String {
            case "notifications/events/active": onConnected?(true)
            case "notifications/events/event": onEvent(p)
            case "notifications/events/terminated": return
            default: break
            }
        }
    }
}

/** The user's own edits in Cubase (project.edited by the user, mixer.changed), newest last, per project. */
public struct HandEdits: Equatable {
    public struct Edit: Equatable {
        public let time: String
        public let summary: String
        public let project: String
        public let changeSets: [String] // change sets the edit may conflict with

        /** the time of day in this Mac's time zone (the event's timestamp is UTC) */
        public var localTime: String {
            let iso = ISO8601DateFormatter()
            iso.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
            guard let d = iso.date(from: time) else { return String(time.dropFirst(11).prefix(8)) }
            let f = DateFormatter()
            f.dateFormat = "HH:mm:ss"
            return f.string(from: d)
        }
    }

    public private(set) var edits: [Edit] = []
    public let keep: Int

    public init(keep: Int = 50) { self.keep = keep }

    /** Takes an event occurrence; true when it was the user's edit. */
    @discardableResult
    public mutating func ingest(_ occurrence: JSON) -> Bool {
        let name = occurrence["name"] as? String ?? ""
        let data = occurrence["data"] as? JSON ?? [:]
        guard name == "project.edited" || name == "mixer.changed", data["by"] as? String == "user" else { return false }
        let project = (data["project"] as? JSON)?["id"] as? String ?? ""
        edits.append(Edit(time: occurrence["timestamp"] as? String ?? "", summary: data["summary"] as? String ?? "",
                          project: project, changeSets: data["may_conflict_with"] as? [String] ?? []))
        if edits.count > keep { edits.removeFirst(edits.count - keep) }
        return true
    }

    /** The user's edits that touched what this change set changed. */
    public func touching(_ changeSet: String) -> [Edit] { edits.filter { $0.changeSets.contains(changeSet) } }

    /** The user's edits in one project, newest first. */
    public func recent(in project: String, limit: Int = 5) -> [Edit] {
        Array(edits.filter { project.isEmpty || $0.project == project }.reversed().prefix(limit))
    }
}
