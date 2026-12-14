// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// Main-thread access while Cubase runs a modal loop (an audio export), and the export's progress dialog.
#pragma once

#include <functional>
#include <vector>

namespace CubaseMcp::MacUI {

/** Runs fn on the main thread from a run loop timer in the common modes, which also fire while Cubase's export
 *  pumps its progress dialog (the main dispatch queue does not run then). Waits up to timeoutMs; false if fn did
 *  not run in time (it is then never run). */
bool runOnMainAnyMode (const std::function<void ()>& fn, int timeoutMs);

/** Numbers of the visible windows of the application (main thread only). Empty without AppKit. */
std::vector<long> visibleWindows ();

/** Presses the button of the dialog that opened since 'before' was taken, if exactly one new visible window has
 *  exactly one button in its accessibility tree: Cubase's export progress dialog and its cancel button. The
 *  button's title is not looked at, so it works in every language. Main thread only. Returns true if pressed. */
bool pressSoleButtonOfNewWindow (const std::vector<long>& before);

} // namespace CubaseMcp::MacUI
