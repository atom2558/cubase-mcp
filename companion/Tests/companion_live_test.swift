// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// The companion's workflows against a running Cubase (issues #13, #14, #20), the way the app runs them:
// build the demo song in an EMPTY scratch project, render A of the chorus, let an "assistant" (another client)
// make a MIDI edit and a channel EQ change, find its change sets, render B, compare, revert, render again and
// compare with A. Also the stdio connection test. Refuses to run unless the open project is empty.
//
//   scripts/build_companion.sh && build/companion/companion-live-test [bridge]
import CompanionCore
import Foundation

var failures = 0
final class EventBox: @unchecked Sendable {
    private let lock = NSLock()
    private var items: [JSON] = []
    func add(_ e: JSON) { lock.withLock { items.append(e) } }
    var all: [JSON] { lock.withLock { items } }
}

func check(_ ok: Bool, _ name: String, _ detail: @autoclosure () -> String = "") {
    if !ok { failures += 1 }
    let d = detail()
    print("\(ok ? "ok  " : "FAIL") \(name)\(d.isEmpty ? "" : ": \(d)")")
}

let app = MCPClient(clientName: "Cubase MCP companion (live test)")
let assistant = MCPClient(clientName: "companion-live-test assistant")
let bridge = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : ClientSetup.bridgeURL.path

func main() async {
    do {
        let status = try await app.call("cubase_status")
        guard (status["cubase"] as? JSON)?["running_in_cubase"] as? Bool == true else { print("not running in Cubase"); exit(2) }
        let project = status["project"] as? JSON ?? [:]
        let overview = try await app.call("project_overview")
        let content = (overview["tracks"] as? [JSON] ?? []).filter { ["midi", "instrument", "audio"].contains($0["type"] as? String ?? "") }
        guard project["open"] as? Bool == true, content.isEmpty else {
            print("needs an empty scratch project open (found \(content.count) tracks with content): nothing was changed"); exit(2)
        }
        check(deriveState(Observation(cubaseRunning: true, status: status)) == .ready, "state: ready with a project")
        let tempoBefore = ((try await app.call("project_summary"))["tempo"] as? JSON)?["items"] as? [JSON]
        let bpmBefore = tempoBefore?.first?["bpm"] as? Double ?? 120

        // demo song
        let log = try await DemoSong.build(with: app)
        check(log.allSatisfy { $0.hasPrefix("✓") }, "demo song built (all steps, sounds included)", log.filter { !$0.hasPrefix("✓") }.joined(separator: "; "))
        let summary = try await app.call("project_summary")
        let sections = (((summary["sections"] as? JSON)?["list"] as? JSON)?["items"] as? [JSON]) ?? []
        check(sections.compactMap { $0["name"] as? String } == ["Intro", "Verse", "Chorus"], "demo sections", "\(sections.compactMap { $0["name"] as? String })")
        let harmony = try await app.call("analyze_harmony", ["tracks": ["Demo Keys"], "from": 9, "to": 13])
        let chords = (harmony["chords"] as? [JSON] ?? []).compactMap { $0["chord"] as? String }
        check(chords == ["Am", "F", "C", "G"], "demo harmony is Am F C G", "\(chords)")

        // A: the chorus as it is
        let started = Date()
        let store = ComparisonStore(root: FileManager.default.temporaryDirectory.appendingPathComponent("companion-live-\(getpid())"))
        let ra = try await app.call("export_mix", ["from": "marker:Chorus", "to": "marker:Chorus@end"], timeout: 600)
        let aFile = try store.keep(render: ra["file"] as! String, as: "A", in: "cmp")
        let mA = Metrics(analysis: try await app.call("analyze_audio", ["file": aFile, "timeline": "none"]))
        check(mA.lufs != nil, "A is audible", "\(mA.lufs.map { String($0) } ?? "silent")")
        // the same chorus again, unchanged: how much renders of these instruments differ by themselves
        // (sample round robins and humanizing in Groove Agent and HALion)
        let ra2 = try await app.call("export_mix", ["from": "marker:Chorus", "to": "marker:Chorus@end"], timeout: 600)
        let mA2 = Metrics(analysis: try await app.call("analyze_audio", ["file": ra2["file"] as! String, "timeline": "none"]))
        let jitter = abs((mA2.lufs ?? 0) - (mA.lufs ?? 0))
        print(String(format: "     renders of the unchanged chorus differ by %.2f dB", jitter))

        // the companion listens: the assistant's edit arrives as an event, at once
        let heard = EventBox()
        let stream = EventStream(clientName: "Cubase MCP companion (live test)", name: "project.edited")
        stream.start(onEvent: { heard.add($0) })
        try await Task.sleep(nanoseconds: 1_000_000_000)

        // the assistant: one named change set with a MIDI edit and a channel EQ change
        _ = try await assistant.call("begin_changes", ["name": "Punchier chorus"])
        let keys = try await assistant.call("get_notes", ["track": "Demo Keys", "from": "marker:Chorus", "to": "marker:Chorus@end"])
        let ids = ((keys["parts"] as? [JSON]) ?? []).flatMap { ($0["notes"] as? [JSON]) ?? [] }.compactMap { $0["id"] as? String }
        _ = try await assistant.call("edit_notes", ["changes": ids.map { ["id": $0, "velocity": 127] as JSON }])
        _ = try await assistant.call("set_channel_eq", ["track": "Demo Keys", "bands": [["band": 2, "on": true, "freq_hz": 1000, "gain_db": 9]]])
        _ = try await assistant.call("end_changes")
        for _ in 0 ..< 20 where heard.all.isEmpty { try await Task.sleep(nanoseconds: 250_000_000) }
        stream.stop()
        let byAssistant = heard.all.filter { ($0["data"] as? JSON)?["by"] as? String == "client" }
        let byUser = heard.all.filter { ($0["data"] as? JSON)?["by"] as? String == "user" }
        check(!byAssistant.isEmpty && byUser.isEmpty, "events/stream: the assistant's edits arrive, none taken for the user's",
              "\(heard.all.compactMap { ($0["data"] as? JSON)?["summary"] as? String })")
        let sets = (try await app.call("list_changes", ["limit": 10]))["change_sets"] as? [JSON] ?? []
        let since = Comparison.changesSince(sets, project: project["id"] as? String ?? "", aTime: started)
        check(since.map(\.name) == ["Punchier chorus"], "the comparison finds the assistant's change set (not the demo's or the renders)", "\(since.map(\.name))")

        // B
        let rb = try await app.call("export_mix", ["from": "marker:Chorus", "to": "marker:Chorus@end"], timeout: 600)
        let bFile = try store.keep(render: rb["file"] as! String, as: "B", in: "cmp")
        let mB = Metrics(analysis: try await app.call("analyze_audio", ["file": bFile, "timeline": "none"]))
        let match = matchLevels(mA, mB)
        check((mB.lufs ?? -99) > (mA.lufs ?? 0) + 0.5 && match.matched && match.gainB < 0 && match.gainA == 0, "B is louder; matching turns B down", match.note)
        check(differenceAllowed(mA, mB).0, "A and B are aligned (difference playback possible)")

        // revert: plan first (nothing changes), then apply
        let id = since[0].id
        let plan = try await app.call("revert_changes", ["change_set": id])
        check(plan["applied"] as? Bool == false, "revert plan changes nothing")
        let done = try await app.call("revert_changes", ["change_set": id, "confirm": true], timeout: 120)
        check(done["complete"] as? Bool == true, "revert complete", "\((done["plan"] as? [JSON] ?? []).map { "\($0["change"] ?? ""): \($0["status"] ?? "")" })")
        let rc = try await app.call("export_mix", ["from": "marker:Chorus", "to": "marker:Chorus@end"], timeout: 600)
        let mC = Metrics(analysis: try await app.call("analyze_audio", ["file": rc["file"] as! String, "timeline": "none"]))
        let tol = max(0.2, 2 * jitter + 0.1)
        let back = abs((mC.lufs ?? 0) - (mA.lufs ?? 99))
        check(back <= tol && back < abs((mB.lufs ?? 0) - (mA.lufs ?? 0)), "after the revert the chorus sounds like A again (within the render-to-render difference)",
              String(format: "A %.2f, A again %.2f, B %.2f, after %.2f LUFS (tolerance %.2f)", mA.lufs ?? 0, mA2.lufs ?? 0, mB.lufs ?? 0, mC.lufs ?? 0, tol))
        let notesBack = try await app.call("get_notes", ["track": "Demo Keys", "from": "marker:Chorus", "to": "marker:Chorus@end"])
        let vel = Set(((notesBack["parts"] as? [JSON]) ?? []).flatMap { ($0["notes"] as? [JSON]) ?? [] }.compactMap { $0["velocity"] as? Int })
        check(vel == [85], "the chorus chords have their velocity back (85)", "\(vel)")
        let eq = try await app.call("get_channel_strip", ["track": "Demo Keys", "params": false])
        let band2 = ((eq["eq"] as? JSON)?["bands"] as? [JSON])?.first { $0["band"] as? Int == 2 }
        check(band2?["on"] as? Bool != true, "the EQ band is back off", "\(band2 ?? [:])")
        try? FileManager.default.removeItem(at: store.root)

        // stdio connection test
        let probe = StdioProbe.run(bridge: URL(fileURLWithPath: bridge), port: app.port)
        check(probe.error == nil && probe.tools > 30 && probe.running, "stdio test: tools and cubase_status through the bridge", probe.error ?? "\(probe.tools) tools")

        // clean up the demo (tracks and markers)
        let ov = try await app.call("project_overview")
        for t in (ov["tracks"] as? [JSON] ?? []) where (t["name"] as? String ?? "").hasPrefix(DemoSong.prefix) {
            _ = try await app.call("update_track", ["track": t["id"]!, "delete": true])
        }
        let m = try await app.call("get_markers")
        let markerIds = ((m["markers"] as? [JSON]) ?? []).filter { ["Intro", "Verse", "Chorus"].contains($0["name"] as? String ?? "") }.compactMap { $0["id"] as? String }
        if !markerIds.isEmpty { _ = try await app.call("write_markers", ["delete": markerIds]) }
        _ = try await app.call("set_tempo", ["bpm": bpmBefore]) // the demo set 96 BPM
    } catch {
        check(false, "unexpected error", "\(error)")
    }
    print("\(failures) failure(s)")
    exit(failures == 0 ? 0 : 1)
}

Task { await main() }
RunLoop.main.run()
