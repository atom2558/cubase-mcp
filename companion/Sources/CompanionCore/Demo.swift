// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// The demo song (issue #20): an original 16-bar piece built in an empty project through the same MCP tools an
// assistant uses, so there is no project file to ship and "reset" is: new empty project, build again. Only stock
// Cubase Pro instruments; the notes are written here and are part of this repository (Apache-2.0).
import Foundation

public enum DemoSong {
    public static let prefix = "Demo "
    public static let tempo = 96.0

    /** A minor: Am F C G, 4 bars each section; Intro 1-5, Verse 5-9, Chorus 9-17 */
    static let chords: [[Int]] = [[45, 48, 52], [41, 45, 48], [48, 52, 55], [43, 47, 50]]
    static let roots: [Int] = [33, 29, 36, 31]

    public struct Step {
        public var tool: String
        public var args: JSON
        public var what: String
        public var optional = false // an instrument that is not installed does not stop the demo
    }

    public static func steps() -> [Step] {
        var s: [Step] = []
        s.append(Step(tool: "set_tempo", args: ["bpm": tempo], what: "Tempo \(Int(tempo)) BPM"))
        // a stock sound per track, found by list_presets at run time ("#preset": list_presets, then load_preset)
        for (name, plugin, query) in [("Drums", "Groove Agent SE", "Pop"), ("Bass", "HALion Sonic", "Bass"), ("Keys", "HALion Sonic", "Piano")] {
            s.append(Step(tool: "add_track", args: ["type": "instrument", "name": prefix + name], what: "\(name) track"))
            s.append(Step(tool: "#preset", args: ["track": prefix + name, "plugin": plugin, "query": query], what: "\(name) sound from \(plugin)", optional: true))
        }
        // drums: kick on 1 and 3, snare on 2 and 4, eighth hi-hats; from the verse on
        var drums: [JSON] = []
        for bar in 0 ..< 12 {
            for e in 0 ..< 8 {
                let at = Double(bar * 4) + Double(e) * 0.5
                drums.append(["pitch": 42, "start": at, "length": 0.25, "velocity": e % 2 == 0 ? 90 : 70])
                if e == 0 || e == 4 { drums.append(["pitch": 36, "start": at, "length": 0.25, "velocity": 110]) }
                if e == 2 || e == 6 { drums.append(["pitch": 38, "start": at, "length": 0.25, "velocity": 100]) }
            }
        }
        s.append(Step(tool: "write_notes", args: ["track": prefix + "Drums", "start": 5, "notes": drums], what: "Drum groove (bars 5-17)"))
        // bass: root eighths with the fifth before each change
        var bass: [JSON] = []
        for bar in 0 ..< 12 {
            let r = roots[bar % 4]
            for e in 0 ..< 8 {
                let p = e == 7 ? r + 7 : r
                bass.append(["pitch": p, "start": Double(bar * 4) + Double(e) * 0.5, "length": 0.45, "velocity": e % 2 == 0 ? 100 : 80])
            }
        }
        s.append(Step(tool: "write_notes", args: ["track": prefix + "Bass", "start": 5, "notes": bass], what: "Bass line (bars 5-17)"))
        // keys: whole-bar chords from the start
        var keys: [JSON] = []
        for bar in 0 ..< 16 {
            for p in chords[bar % 4] { keys.append(["pitch": p + 12, "start": Double(bar * 4), "length": 4, "velocity": bar < 4 ? 70 : 85]) }
        }
        s.append(Step(tool: "write_notes", args: ["track": prefix + "Keys", "start": 1, "notes": keys], what: "Chords Am F C G (bars 1-17)"))
        s.append(Step(tool: "write_markers", args: ["add": [
            ["name": "Intro", "pos": 1, "end": 5], ["name": "Verse", "pos": 5, "end": 9], ["name": "Chorus", "pos": 9, "end": 17]]],
            what: "Sections Intro, Verse, Chorus"))
        s.append(Step(tool: "locators", args: ["left": 9, "right": 17], what: "Locators on the chorus"))
        return s
    }

    /** prompts to try with it, each with what should be heard and how to take it back */
    /** runs the steps through a client; returns one line per step. An optional step that fails is reported, not fatal. */
    public static func build(with mcp: MCPClient, progress: (String) -> Void = { _ in }) async throws -> [String] {
        var log: [String] = []
        for step in steps() {
            progress(step.what)
            do {
                if step.tool == "#preset" {
                    let found = try await mcp.call("list_presets", ["plugin": step.args["plugin"]!, "query": step.args["query"]!, "limit": 1])
                    guard let preset = (found["presets"] as? [JSON])?.first?["preset"] as? String else {
                        throw MCPError.tool("no \(step.args["query"]!) preset of \(step.args["plugin"]!) found")
                    }
                    _ = try await mcp.call("load_preset", ["track": step.args["track"]!, "preset": preset], timeout: 120)
                } else {
                    _ = try await mcp.call(step.tool, step.args, timeout: 120)
                }
                log.append("✓ " + step.what)
            } catch {
                if !step.optional { throw error }
                log.append("– \(step.what): \(error) (the demo plays without it)")
            }
        }
        return log
    }

    public static let prompts: [(prompt: String, hear: String, back: String)] = [
        ("Make the chorus punchier: more kick, a bit less keys.", "Chorus kick louder, keys softer; intro and verse unchanged.", "Revert in Activity, or revert_changes."),
        ("Let the bass follow the drum groove.", "Bass notes move onto the hi-hat timing (here: straight, so little changes).", "One undo step."),
        ("Which chords are in the chorus? Put a marker on each bar.", "Markers Am, F, C, G on bars 9-12.", "One undo step per marker call."),
        ("Double the verse.", "Verse repeats; the chorus starts four bars later.", "Undo steps listed in the result."),
    ]
}
