// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// Synchronized A/B playback (issue #13): both renders play at the same time in one engine, looped from the same
// start; switching only changes which one is audible, so there is no drift and no restart. Level matching is a
// playback gain; the files are never changed. A third player holds B minus A for aligned material.
import AVFoundation
import CompanionCore
import Foundation

@MainActor
final class ABPlayer: ObservableObject {
    enum Side: String { case a = "A", b = "B", difference = "B − A" }

    @Published var side: Side = .a
    @Published var playing = false
    @Published var position: Double = 0 // seconds into the loop
    @Published var length: Double = 0
    @Published var error: String?
    @Published var match: LevelMatch?
    @Published var matching = true { didSet { applyGains() } }
    @Published var differenceNote = ""
    @Published var peaksA: [Float] = []
    @Published var peaksB: [Float] = []

    private let engine = AVAudioEngine()
    private let nodes = [AVAudioPlayerNode(), AVAudioPlayerNode(), AVAudioPlayerNode()]
    private var buffers: [AVAudioPCMBuffer?] = [nil, nil, nil]
    private var metricsA: Metrics?
    private var metricsB: Metrics?
    private var timer: Timer?
    private var configObserver: NSObjectProtocol?

    init() {
        for n in nodes { engine.attach(n) }
        // a device change (headphones in or out) stops the engine: reconnect and carry on from the start
        configObserver = NotificationCenter.default.addObserver(forName: .AVAudioEngineConfigurationChange, object: engine, queue: .main) { [weak self] _ in
            Task { @MainActor in
                guard let self else { return }
                let was = self.playing
                self.stop()
                self.connect()
                if was { self.play() }
            }
        }
    }

    func load(a: String, b: String, metricsA: Metrics?, metricsB: Metrics?) {
        stop()
        error = nil
        self.metricsA = metricsA
        self.metricsB = metricsB
        for path in [a, b] where !FileManager.default.fileExists(atPath: path) {
            error = "The render \(path) is missing. Render it again."
            return
        }
        do {
            let fa = try AVAudioFile(forReading: URL(fileURLWithPath: a))
            let fb = try AVAudioFile(forReading: URL(fileURLWithPath: b))
            guard let ba = Self.read(fa), let bb = Self.read(fb) else { error = "The renders could not be read."; return }
            buffers = [ba, bb, nil]
            length = Double(max(ba.frameLength, bb.frameLength)) / ba.format.sampleRate
            peaksA = Self.peaks(ba)
            peaksB = Self.peaks(bb)
            let ma = metricsA ?? Metrics(lufs: nil, truePeak: nil, seconds: Double(ba.frameLength) / ba.format.sampleRate, sampleRate: ba.format.sampleRate)
            let mb = metricsB ?? Metrics(lufs: nil, truePeak: nil, seconds: Double(bb.frameLength) / bb.format.sampleRate, sampleRate: bb.format.sampleRate)
            let (ok, why) = differenceAllowed(ma, mb)
            if ok && ba.format == bb.format, let d = Self.difference(ba, bb) {
                buffers[2] = d
                differenceNote = ""
            } else {
                differenceNote = ok ? "different formats" : why
            }
            connect()
            applyGains()
        } catch {
            self.error = "The renders could not be opened: \(error.localizedDescription)"
        }
    }

    private func connect() {
        guard let fmt = buffers[0]?.format else { return }
        for (i, n) in nodes.enumerated() {
            engine.disconnectNodeOutput(n)
            engine.connect(n, to: engine.mainMixerNode, format: buffers[i]?.format ?? fmt)
        }
    }

    private func applyGains() {
        match = (metricsA != nil && metricsB != nil) ? matchLevels(metricsA!, metricsB!, enabled: matching) : nil
        let ga = dbToGain(match?.gainA ?? 0), gb = dbToGain(match?.gainB ?? 0)
        nodes[0].volume = side == .a ? ga : 0
        nodes[1].volume = side == .b ? gb : 0
        nodes[2].volume = side == .difference ? 1 : 0
    }

    func select(_ s: Side) {
        if s == .difference && buffers[2] == nil { return }
        side = s
        applyGains()
    }

    func toggle() { select(side == .a ? .b : .a) }

    func play() {
        guard buffers[0] != nil, buffers[1] != nil else { return }
        do {
            if !engine.isRunning { try engine.start() }
        } catch {
            self.error = "No audio output: \(error.localizedDescription)"
            return
        }
        // all three start at the same host time, looped: switching never re-syncs
        let start = AVAudioTime(hostTime: mach_absolute_time() + AVAudioTime.hostTime(forSeconds: 0.1))
        for (i, n) in nodes.enumerated() {
            if let b = buffers[i] {
                n.scheduleBuffer(b, at: nil, options: [.loops])
                n.play(at: start)
            }
        }
        playing = true
        applyGains()
        timer = Timer.scheduledTimer(withTimeInterval: 0.05, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.tick() }
        }
    }

    func stop() {
        for n in nodes { n.stop() }
        timer?.invalidate()
        timer = nil
        playing = false
        position = 0
    }

    private func tick() {
        guard let t = nodes[0].lastRenderTime, let p = nodes[0].playerTime(forNodeTime: t), length > 0 else { return }
        position = (Double(p.sampleTime) / p.sampleRate).truncatingRemainder(dividingBy: length)
    }

    static func read(_ f: AVAudioFile) -> AVAudioPCMBuffer? {
        guard let b = AVAudioPCMBuffer(pcmFormat: f.processingFormat, frameCapacity: AVAudioFrameCount(f.length)) else { return nil }
        do { try f.read(into: b) } catch { return nil }
        return b
    }

    static func difference(_ a: AVAudioPCMBuffer, _ b: AVAudioPCMBuffer) -> AVAudioPCMBuffer? {
        guard let d = AVAudioPCMBuffer(pcmFormat: a.format, frameCapacity: min(a.frameLength, b.frameLength)),
              let ca = a.floatChannelData, let cb = b.floatChannelData, let cd = d.floatChannelData else { return nil }
        d.frameLength = min(a.frameLength, b.frameLength)
        for ch in 0 ..< Int(a.format.channelCount) {
            for i in 0 ..< Int(d.frameLength) { cd[ch][i] = cb[ch][i] - ca[ch][i] }
        }
        return d
    }

    /** peak per column for the waveform */
    static func peaks(_ b: AVAudioPCMBuffer, columns: Int = 400) -> [Float] {
        guard let c = b.floatChannelData, b.frameLength > 0 else { return [] }
        let n = Int(b.frameLength), step = max(1, n / columns)
        return stride(from: 0, to: n, by: step).map { start in
            var m: Float = 0
            for ch in 0 ..< Int(b.format.channelCount) {
                for i in start ..< min(n, start + step) { m = max(m, abs(c[ch][i])) }
            }
            return m
        }
    }
}
