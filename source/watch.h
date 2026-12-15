// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// Cubase watcher: turns what happens in Cubase into events (see watch.cpp, events.h).
#pragma once

namespace CubaseMcp::Watch {

/** Starts the watcher thread (once the host context is registered). */
void start ();
/** Stops it and removes the change notification of the open project. */
void stop ();

} // namespace CubaseMcp::Watch
