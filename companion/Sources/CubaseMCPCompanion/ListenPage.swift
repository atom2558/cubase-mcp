// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// Listen (#13, #14): render A, let the assistant change something, render B, compare at matched loudness, then
// Keep or Revert. Also the demo song (#20).
import AppKit
import CompanionCore
import SwiftUI

struct ListenPage: View {
    @EnvironmentObject var model: AppModel
    @StateObject private var player = ABPlayer()
    @StateObject private var uiFrom = Box<String>("")
    @StateObject private var uiTo = Box<String>("")
    @StateObject private var uiTracks = Box<String>("")
    @StateObject private var uiSelected = Box<String?>(nil)
    @StateObject private var uiRevertLines = Box<[String]>([])
    @StateObject private var uiConfirmRevert = Box<Bool>(false)

    var current: Comparison? { model.comparisons.first { $0.id == uiSelected.v } ?? model.comparisons.first }

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack {
                TextField("From (bar, 9.1.1.0, marker:Chorus)", text: $uiFrom.v).frame(width: 150)
                TextField("To", text: $uiTo.v).frame(width: 90)
                TextField("Tracks (optional, comma)", text: $uiTracks.v)
            }
            .textFieldStyle(.roundedBorder)
            HStack {
                Button("Render A (before)") {
                    let t = uiTracks.v.split(separator: ",").map { $0.trimmingCharacters(in: .whitespaces) }.filter { !$0.isEmpty }
                    model.startComparison(from: uiFrom.v.isEmpty ? "marker:Chorus" : uiFrom.v, to: uiTo.v.isEmpty ? "marker:Chorus@end" : uiTo.v, tracks: t)
                }
                .disabled(!model.state.isReady || model.busy != nil)
                .help("Empty range: the cycle marker 'Chorus'. Renders are copied out of the render cache, so they stay while you compare.")
                Spacer()
                Button("Demo song…") { Task { await model.buildDemo() } }
                    .disabled(!model.state.isReady || model.busy != nil)
                    .help("Builds a 16-bar song with stock Cubase instruments in an empty project.")
            }
            if let c = current { ComparisonView(c: c, player: player, revertLines: $uiRevertLines.v, confirmRevert: $uiConfirmRevert.v) }
            if model.comparisons.count > 1 {
                Picker("Comparison", selection: Binding(get: { current?.id ?? "" }, set: { uiSelected.v = $0 })) {
                    ForEach(model.comparisons) { c in Text("\(c.projectName) \(c.from)–\(c.to) · \(c.status.rawValue)").tag(c.id) }
                }
            }
            ForEach(model.demoLog, id: \.self) { Text($0).font(.caption) }
            if model.comparisons.isEmpty && model.demoLog.isEmpty {
                VStack(alignment: .leading, spacing: 4) {
                    Text("Try with the demo song:").font(.subheadline)
                    ForEach(DemoSong.prompts, id: \.prompt) { p in
                        Text("“\(p.prompt)” – \(p.hear)").font(.caption).fixedSize(horizontal: false, vertical: true)
                    }
                }
            }
        }
        .onKeyPress("a") { player.select(.a); return .handled }
        .onKeyPress("b") { player.select(.b); return .handled }
        .onKeyPress("d") { player.select(.difference); return .handled }
        .onKeyPress(.space) { player.playing ? player.stop() : player.play(); return .handled }
        .onDisappear { player.stop() }
    }
}

struct ComparisonView: View {
    @EnvironmentObject var model: AppModel
    let c: Comparison
    @ObservedObject var player: ABPlayer
    @Binding var revertLines: [String]
    @Binding var confirmRevert: Bool
    @StateObject private var uiLoadedFor = Box<String>("")

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text("\(c.projectName): \(c.from) – \(c.to)\(c.tracks.isEmpty ? "" : " · " + c.tracks.joined(separator: ", "))").bold()
            Text(statusText).font(.callout).fixedSize(horizontal: false, vertical: true)
            if !c.changeSetNames.isEmpty {
                Text("Changes since A (already applied in Cubase): " + c.changeSetNames.joined(separator: ", ")).font(.caption)
            }
            if let m = c.message { Text(m).font(.caption).foregroundStyle(.secondary) }
            if c.status == .readyToRenderB || c.status == .bFailed || (c.status == .ready && c.message != nil) {
                Button("Render B (after)") { model.renderB(c.id) }.disabled(model.busy != nil)
            }
            if c.status == .ready || c.status == .kept || c.status == .reverted || c.status == .partlyReverted, let b = c.bFile {
                MetricsTable(a: c.aMetrics, b: c.bMetrics)
                Waveforms(player: player)
                HStack {
                    Button(player.playing ? "Stop" : "Play") { player.playing ? player.stop() : player.play() }.keyboardShortcut(.space, modifiers: [])
                    Picker("Hear", selection: Binding(get: { player.side }, set: { player.select($0) })) {
                        Text("A").tag(ABPlayer.Side.a)
                        Text("B").tag(ABPlayer.Side.b)
                        Text("B − A").tag(ABPlayer.Side.difference)
                    }
                    .pickerStyle(.segmented).frame(width: 170)
                    Toggle("Match loudness", isOn: $player.matching).toggleStyle(.checkbox)
                }
                Text((player.match?.note ?? "") + (player.differenceNote.isEmpty ? "" : " No B − A: \(player.differenceNote)."))
                    .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                if let e = player.error { Text(e).font(.callout) }
                Text("Keys: A, B, D (difference), Space (play/stop). Both play in sync; switching does not restart.").font(.caption2).foregroundStyle(.secondary)
                    .onAppear { load(b) }
                    .onChange(of: c.bFile) { _, nb in if let nb { load(nb) } }
                if c.status == .ready {
                    HStack {
                        Button("Keep B") { model.keep(c.id) }
                        Button("Revert to A…") { confirmRevert = true }
                            .confirmationDialog("Take back \(c.changeSetNames.joined(separator: ", "))?", isPresented: $confirmRevert) {
                                Button("Revert") { Task { revertLines = await model.revertComparison(c.id) } }
                            } message: {
                                Text("Edits made by hand since stay. Values changed again since are left alone and listed as conflicts.")
                            }
                        Spacer()
                        Button("Save B as…") { save(b) }
                    }
                }
                ForEach(revertLines, id: \.self) { Text($0).font(.caption) }
            }
            HStack {
                Spacer()
                Button("Delete comparison") { player.stop(); model.deleteComparison(c.id) }.controlSize(.small)
                    .help("Moves this comparison's copies of the renders to the Trash. The project is not touched.")
            }
        }
    }

    var statusText: String {
        switch c.status {
        case .waitingForEdit: return "A is rendered. Ask your assistant for the change now."
        case .readyToRenderB: return "Changes arrived. Render B to compare."
        case .ready: return "Compare A and B, then keep B or go back to A."
        case .bFailed: return "B failed to render."
        case .kept: return "Kept B."
        case .reverted: return "Reverted to A."
        case .partlyReverted: return "Partly reverted."
        case .projectGone: return "The project was closed."
        }
    }

    func load(_ b: String) {
        guard uiLoadedFor.v != c.id + b else { return }
        uiLoadedFor.v = c.id + b
        player.load(a: c.aFile, b: b, metricsA: c.aMetrics, metricsB: c.bMetrics)
    }

    func save(_ path: String) {
        let panel = NSSavePanel()
        panel.nameFieldStringValue = "\(c.projectName) \(c.from)-\(c.to) B.wav"
        if panel.runModal() == .OK, let url = panel.url {
            try? FileManager.default.copyItem(at: URL(fileURLWithPath: path), to: url)
        }
    }
}

struct MetricsTable: View {
    let a: Metrics?
    let b: Metrics?
    func f(_ v: Double?, _ unit: String) -> String { v.map { String(format: "%.1f %@", $0, unit) } ?? "–" }
    var body: some View {
        Grid(alignment: .leading, horizontalSpacing: 14, verticalSpacing: 2) {
            GridRow { Text(""); Text("A").bold(); Text("B").bold() }
            GridRow { Text("Loudness"); Text(f(a?.lufs, "LUFS")); Text(f(b?.lufs, "LUFS")) }
            GridRow { Text("True peak"); Text(f(a?.truePeak, "dBTP")); Text(f(b?.truePeak, "dBTP")) }
            GridRow { Text("Range"); Text(f(a?.lra, "LU")); Text(f(b?.lra, "LU")) }
            GridRow { Text("Correlation"); Text(a?.correlation.map { String(format: "%.2f", $0) } ?? "–"); Text(b?.correlation.map { String(format: "%.2f", $0) } ?? "–") }
        }
        .font(.caption)
        .accessibilityElement(children: .contain)
    }
}

struct Waveforms: View {
    @ObservedObject var player: ABPlayer
    var body: some View {
        VStack(spacing: 2) {
            wave(player.peaksA, label: "A", active: player.side == .a)
            wave(player.peaksB, label: "B", active: player.side == .b)
        }
        .frame(height: 64)
        .overlay(alignment: .leading) {
            GeometryReader { g in
                Rectangle().fill(Color.primary).frame(width: 1)
                    .offset(x: player.length > 0 ? g.size.width * player.position / player.length : 0)
            }
            .accessibilityHidden(true)
        }
        .accessibilityElement()
        .accessibilityLabel("Waveforms of A and B, playing \(player.side.rawValue)")
    }

    func wave(_ peaks: [Float], label: String, active: Bool) -> some View {
        Canvas { ctx, size in
            guard !peaks.isEmpty else { return }
            let w = size.width / CGFloat(peaks.count)
            for (i, p) in peaks.enumerated() {
                let h = max(1, CGFloat(p) * size.height)
                ctx.fill(Path(CGRect(x: CGFloat(i) * w, y: (size.height - h) / 2, width: max(1, w - 0.5), height: h)),
                         with: .color(active ? .accentColor : .secondary.opacity(0.5)))
            }
        }
        .overlay(alignment: .topLeading) { Text(label).font(.caption2.bold()).padding(2) }
    }
}
