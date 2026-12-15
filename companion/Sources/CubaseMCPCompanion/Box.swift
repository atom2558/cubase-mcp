// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// View-local state without the @State macro (its plugin is not part of the Command Line Tools, which build this app).
import Foundation

final class Box<T>: ObservableObject {
    @Published var v: T
    init(_ v: T) { self.v = v }
}
