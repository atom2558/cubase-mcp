// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// Cubase watcher: turns what happens in Cubase into events (see watch.cpp, events.h).
#pragma once

namespace CubaseMcp::Watch {

/** Starts the watcher thread (once the host context is registered). */
void start ();
/** Stops it and removes the change notification of the open project. */
void stop ();
/** How many times the project's undo history changed without a tool changing it (a hand edit, an undo in Cubase),
    counted from Cubase's change notifications, also when the content ends up as it was (an edit and its undo).
    withPending: also a notification not yet taken by the watcher (read right before deciding on an undo). */
unsigned long long handEdits (bool withPending);

} // namespace CubaseMcp::Watch
