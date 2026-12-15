// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// The companion's state: polls the extension (read-only cubase_status, list_changes) and listens to its events
// (events/stream: edits by hand and by assistants refresh at once), keeps access.json, runs connection tests,
// comparisons, reverts and the demo. Every call goes through the same MCP endpoint assistants use.
import AppKit
import CompanionCore
import Foundation

@MainActor
final class AppModel: ObservableObject {
    let mcp = MCPClient(port: Int(ProcessInfo.processInfo.environment["CUBASE_MCP_PORT"] ?? "") ?? MCPClient.defaultPort)
    let store = ComparisonStore()
    let install = Installation()

    @Published var state: ConnectionState = .cubaseClosed
    @Published var status: JSON = [:]
    @Published var changeSets: [JSON] = []
    @Published var access: AccessFile?
    @Published var accessError: String?
    @Published var comparisons: [Comparison] = []
    @Published var busy: String?          // what is running now (render, revert, demo ...)
    @Published var message: String?      // the last result, for the user
    @Published var testResult: [String] = []
    @Published var release: Release?
    @Published var demoLog: [String] = []
    @Published var handEdits = HandEdits()   // the user's edits in Cubase, from the events
    @Published var eventsConnected = false

    private var streams: [EventStream] = []

    private var timer: Timer?
    private var lastPoll = Date.distantPast

    var projectName: String { (status["project"] as? JSON)?["name"] as? String ?? "" }
    var projectId: String { (status["project"] as? JSON)?["id"] as? String ?? "" }
    var cubaseVersion: String { (status["cubase"] as? JSON)?["version"] as? String ?? "" }
    var extensionVersion: String { status["version"] as? String ?? "" }
    var myMode: String { (status["access"] as? JSON)?["mode"] as? String ?? "" }
    var appVersion: String { Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "dev" }

    /** simulated: no polling, no files read (snapshots of every state, see Snapshots.swift) */
    init(simulated: Bool) {
        if simulated { return }
        loadAccess()
        comparisons = store.all()
        timer = Timer.scheduledTimer(withTimeInterval: 3, repeats: true) { [weak self] _ in
            Task { @MainActor in await self?.poll() }
        }
        Task { await poll() }
        // what changes the change history or what you hear: refresh at once instead of at the next poll
        for name in ["project.edited", "mixer.changed"] {
            let s = EventStream(port: mcp.port, name: name)
            s.start(onEvent: { [weak self] occ in
                Task { @MainActor in
                    guard let self else { return }
                    self.handEdits.ingest(occ)
                    await self.poll()
                }
            }, onConnected: { [weak self] up in
                Task { @MainActor in self?.eventsConnected = up }
            })
            streams.append(s)
        }
    }

    convenience init() { self.init(simulated: false) }

    static var cubaseRunning: Bool {
        NSWorkspace.shared.runningApplications.contains { isCubaseBundle($0.bundleIdentifier) }
    }

    func poll() async {
        lastPoll = Date()
        let running = Self.cubaseRunning
        do {
            let s = try await mcp.call("cubase_status", timeout: 5)
            status = s
            state = deriveState(Observation(cubaseRunning: running, status: s))
            if state.isReady || state == .noProject {
                changeSets = (try? await mcp.call("list_changes", ["limit": 20], timeout: 5))?["change_sets"] as? [JSON] ?? changeSets
                await advanceComparisons()
            }
        } catch let e as MCPError {
            status = [:]
            state = deriveState(Observation(cubaseRunning: running, error: e))
        } catch {
            state = deriveState(Observation(cubaseRunning: running, error: .protocolError("\(error)")))
        }
        if state != .ready { markProjectGone() }
    }

    func reconnect() { Task { await poll() } }

    // --- connection tests (read-only) ------------------------------------------------------------------------
    func testConnections() {
        busy = "Testing connections"
        testResult = []
        Task {
            var lines: [String] = []
            do {
                let names = try await mcp.toolNames()
                let s = try await mcp.call("cubase_status", timeout: 5)
                let inCubase = (s["cubase"] as? JSON)?["running_in_cubase"] as? Bool ?? false
                lines.append("HTTP \(mcp.url.absoluteString): \(names.count) tools, cubase_status \(inCubase ? "from Cubase" : "not from Cubase")")
            } catch {
                lines.append("HTTP \(mcp.url.absoluteString): \(error)")
            }
            let port = mcp.port
            let r = await Task.detached { StdioProbe.run(bridge: ClientSetup.bridgeURL, port: port) }.value
            lines.append(r.error.map { "stdio bridge: \($0)" } ?? "stdio bridge: \(r.tools) tools, cubase_status from Cubase")
            testResult = lines
            busy = nil
        }
    }

    // --- access.json -----------------------------------------------------------------------------------------
    func loadAccess() {
        do {
            access = try AccessFile.load() ?? AccessFile()
            accessError = nil
        } catch {
            accessError = "access.json cannot be read (\(error)). Clients may only read until it is fixed; Reset writes a new one."
        }
    }

    func updateAccess(_ change: (inout AccessFile) -> Void) {
        var a = access ?? AccessFile()
        change(&a)
        a.ensureCompanion()
        do {
            try a.save()
            access = a
            accessError = nil
            Task { await poll() }
        } catch {
            accessError = "Could not save access.json: \(error)"
        }
    }

    func resetAccess() {
        var a = AccessFile()
        a.ensureCompanion()
        try? a.save()
        loadAccess()
    }

    /** clients seen in the change history and in access.json, for the client list */
    var knownClients: [String] {
        var names = Set(changeSets.compactMap { $0["client"] as? String }.map { $0.lowercased() })
        for c in access?.clients ?? [] { names.insert(c.name) }
        names.remove(AccessFile.companionClient)
        return names.sorted()
    }

    // --- revert ----------------------------------------------------------------------------------------------
    func revertPlan(_ ids: [String]) async -> [(String, JSON)] {
        var plans: [(String, JSON)] = []
        for id in ids.reversed() { // newest first
            if let p = try? await mcp.call("revert_changes", ["change_set": id]) { plans.append((id, p)) }
        }
        return plans
    }

    /** applies the plans newest first; returns a summary line per set */
    func revert(_ ids: [String]) async -> (lines: [String], complete: Bool) {
        busy = "Reverting"
        defer { busy = nil }
        var lines: [String] = []
        var complete = true
        for id in ids.reversed() {
            do {
                let r = try await mcp.call("revert_changes", ["change_set": id, "confirm": true], timeout: 120)
                for item in r["plan"] as? [JSON] ?? [] {
                    let st = item["status"] as? String ?? ""
                    let why = (item["why"] as? String).map { " – \($0)" } ?? ""
                    lines.append("\(st == "done" ? "✓" : "•") \(item["change"] as? String ?? ""): \(st)\(why)")
                }
                complete = complete && (r["complete"] as? Bool ?? false)
            } catch {
                lines.append("✗ \(id): \(error)")
                complete = false
            }
        }
        await poll()
        return (lines, complete)
    }

    // --- comparisons (A before, B after) ---------------------------------------------------------------------
    func startComparison(from: String, to: String, tracks: [String]) {
        guard state.isReady else { message = state.advice; return }
        busy = "Rendering A"
        Task {
            defer { busy = nil }
            do {
                let id = "cmp-" + String(Int(Date().timeIntervalSince1970 * 1000))
                let started = Date()
                var args: JSON = ["from": from, "to": to]
                if !tracks.isEmpty { args["tracks"] = tracks }
                let r = try await mcp.call("export_mix", args, timeout: 900)
                guard let file = r["file"] as? String else { throw MCPError.protocolError("export_mix returned no file") }
                let kept = try store.keep(render: file, as: "A", in: id)
                var c = Comparison(id: id, created: started, projectId: projectId, projectName: projectName,
                                   from: r["from"] as? String ?? from, to: r["to"] as? String ?? to, tracks: tracks, aFile: kept)
                c.aMetrics = Metrics(analysis: try await mcp.call("analyze_audio", ["file": kept, "timeline": "none"], timeout: 120))
                try store.save(c)
                comparisons = store.all()
                message = "A is rendered. Now ask your assistant for the change; B can be rendered once it has changed something."
            } catch {
                message = "A could not be rendered: \(error)"
            }
        }
    }

    /** waiting comparisons pick up the change sets made since A */
    private func advanceComparisons() async {
        var changed = false
        for var c in comparisons where [.waitingForEdit, .readyToRenderB, .ready].contains(c.status) && c.projectId == projectId {
            let since = Comparison.changesSince(changeSets, project: c.projectId, aTime: c.created)
            if since.map(\.id) != c.changeSets {
                c.changeSets = since.map(\.id)
                c.changeSetNames = since.map(\.name)
                if c.status == .waitingForEdit && !since.isEmpty { c.status = .readyToRenderB }
                if c.status == .ready { c.message = "More changes since B was rendered: render B again to hear them." }
                try? store.save(c)
                changed = true
            }
        }
        if changed { comparisons = store.all() }
    }

    private func markProjectGone() {
        guard state == .noProject || state == .cubaseClosed else { return }
        var changed = false
        for var c in comparisons where [.waitingForEdit, .readyToRenderB].contains(c.status) {
            c.status = .projectGone
            c.message = "The project was closed. The renders stay; nothing can be rendered or reverted for it any more."
            try? store.save(c)
            changed = true
        }
        if changed { comparisons = store.all() }
    }

    func renderB(_ id: String) {
        guard var c = comparisons.first(where: { $0.id == id }) else { return }
        guard projectId == c.projectId else { message = "Another project is open: B must come from \(c.projectName)."; return }
        busy = "Rendering B"
        Task {
            defer { busy = nil }
            do {
                var args: JSON = ["from": c.from, "to": c.to]
                if !c.tracks.isEmpty { args["tracks"] = c.tracks }
                let r = try await mcp.call("export_mix", args, timeout: 900)
                guard let file = r["file"] as? String else { throw MCPError.protocolError("export_mix returned no file") }
                c.bFile = try store.keep(render: file, as: "B", in: c.id)
                c.bMetrics = Metrics(analysis: try await mcp.call("analyze_audio", ["file": c.bFile!, "timeline": "none"], timeout: 120))
                c.status = .ready
                c.message = nil
            } catch {
                c.status = .bFailed
                c.message = "B could not be rendered: \(error). The edits are still applied; render again or revert."
            }
            try? store.save(c)
            comparisons = store.all()
        }
    }

    func keep(_ id: String) {
        guard var c = comparisons.first(where: { $0.id == id }) else { return }
        c.status = .kept
        c.message = "Kept: the project stays as it is now."
        try? store.save(c)
        comparisons = store.all()
    }

    func revertComparison(_ id: String) async -> [String] {
        guard var c = comparisons.first(where: { $0.id == id }) else { return [] }
        guard projectId == c.projectId else { return ["Another project is open: open \(c.projectName) to revert."] }
        let (lines, complete) = await revert(c.changeSets)
        c.status = complete ? .reverted : .partlyReverted
        c.message = complete ? "Reverted: the project is back where A was rendered." : "Partly reverted: see what was skipped and why."
        try? store.save(c)
        comparisons = store.all()
        return lines
    }

    func deleteComparison(_ id: String) {
        try? store.remove(id)
        comparisons = store.all()
    }

    // --- updates (#15): only when the user asks; nothing is contacted on its own ------------------------------
    func checkForUpdates() {
        busy = "Checking for updates"
        Task {
            defer { busy = nil }
            do {
                var req = URLRequest(url: Release.latestURL)
                req.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
                let (data, _) = try await URLSession.shared.data(for: req)
                guard let j = try JSONSerialization.jsonObject(with: data) as? JSON, let r = Release(github: j) else {
                    throw MCPError.protocolError("no release information")
                }
                release = r
            } catch {
                message = "Could not check for updates: \(error)"
            }
        }
    }

    func rollback() {
        do {
            let (from, to) = try install.rollback(cubaseRunning: Self.cubaseRunning)
            message = "Rolled back from \(from ?? "?") to \(to ?? "?"). Start Cubase to load it; Rollback again goes forward."
        } catch {
            message = "\(error)"
        }
    }

    // --- demo (#20) ------------------------------------------------------------------------------------------
    func buildDemo() async {
        guard state.isReady else { message = state.advice; return }
        let overview = (try? await mcp.call("project_overview")) ?? [:]
        let content = (overview["tracks"] as? [JSON] ?? []).filter { ["midi", "instrument", "audio"].contains($0["type"] as? String ?? "") }
        if !content.isEmpty {
            message = "Open a new empty project first (File > New Project > Empty): the demo adds its tracks to the open project."
            return
        }
        busy = "Building the demo"
        demoLog = []
        Task {
            defer { busy = nil }
            do {
                demoLog = try await DemoSong.build(with: mcp) { [weak self] step in
                    Task { @MainActor in self?.busy = step }
                }
                message = "The demo is ready: press Play in Cubase (the locators are on the chorus)."
            } catch {
                message = "The demo stopped: \(error)"
            }
            await poll()
        }
    }
}
