# Tool reference

Generated from `tools/list` of cubase-mcp 0.6.0 by `scripts/gen_tool_docs.py`. Do not edit by hand.

## Server instructions

> cubase-mcp edits the project that is open in Cubase, live. Typical loop: project_overview -> read with get_notes -> change with write_notes / edit_notes / edit_time -> export_mix the section and listen -> undo if it is worse. Positions are bars (1 = project start), "bar.beat.sixteenth.tick" strings or "<seconds>s"; note starts and lengths are in beats (quarter notes); pitches are MIDI numbers or names with C3 = 60. Every edit is one named undo step in Cubase. Ids (trk_, prt_, note_) stay valid while the objects exist; re-read after undo.

## Conventions

- **Positions**: bar number (`1` = project start, `9.5` = middle of bar 9), `"bar.beat.sixteenth.tick"` (`"5.3.1.0"`, 120 ticks per sixteenth) or seconds (`"12.5s"`). Positions in results use the `bar.beat.sixteenth.tick` form.
- **Durations** of notes and ranges are in beats (quarter notes).
- **Pitches** are MIDI numbers or names, C3 = 60 (Cubase convention).
- **Results** come as `structuredContent` and as JSON text. Failures are tool results with `isError: true`.
- **Hints**: `read-only` tools change nothing; `destructive` tools can remove material (always undoable in Cubase).

## Overview

| Tool | Title | Hints |
|---|---|---|
| [`project_overview`](#project_overview) | Project overview | read-only, idempotent |
| [`get_notes`](#get_notes) | Read MIDI notes | read-only, idempotent |
| [`get_chords_and_keys`](#get_chords_and_keys) | Read chord and key tracks | read-only, idempotent |
| [`write_notes`](#write_notes) | Write MIDI notes | destructive |
| [`edit_notes`](#edit_notes) | Edit or delete MIDI notes | destructive |
| [`add_track`](#add_track) | Add a track |  |
| [`update_track`](#update_track) | Rename or delete a track | destructive |
| [`edit_time`](#edit_time) | Insert, delete or clear time | destructive |
| [`import_audio`](#import_audio) | Import audio files |  |
| [`undo`](#undo) | Undo or redo |  |
| [`export_mix`](#export_mix) | Render audio to listen |  |
| [`analyze_audio`](#analyze_audio) | Measure how it sounds |  |
| [`locators`](#locators) | Get or set the locators | idempotent |
| [`transport`](#transport) | Transport |  |
| [`run_command`](#run_command) | Run a Cubase command | destructive |
| [`list_commands`](#list_commands) | Search Cubase commands | read-only, idempotent |
| [`cubase_status`](#cubase_status) | Connection status | read-only, idempotent |
| [`debug_inspect`](#debug_inspect) | Inspect host objects (debug) | destructive |
| [`raw_request`](#raw_request) | Raw project plug-in request (debug) | destructive |

## project_overview

**Project overview**

The open project at a glance: tempo map, time signatures and every track (id, index, name, type, folder) with its parts (id, start/end position, note count). Call this first; the ids are used by the other tools.

No parameters.

## get_notes

**Read MIDI notes**

MIDI notes of a track, optionally only those starting in [from, to). Per note: id, pitch (number and name, C3 = 60), pos (bar.beat.sixteenth.tick), start (beats after 'from', or after the project start), length (beats, 1 = quarter note), velocity, channel. Notes are grouped by part.

| Parameter | Type | Required | Description |
|---|---|---|---|
| `from` | number or string |  | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |
| `to` | number or string |  | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |
| `track` | string or integer | yes | Track id from project_overview ("trk_..."), 1-based index, or exact track name |

## get_chords_and_keys

**Read chord and key tracks**

Events of the chord track and the key signature track, optionally in [from, to).

| Parameter | Type | Required | Description |
|---|---|---|---|
| `from` | number or string |  | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |
| `to` | number or string |  | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |

## write_notes

**Write MIDI notes**

Write notes onto a MIDI or instrument track. Note start is given in beats after 'start' (0, 0.5, 1.25 ...) or as an absolute 'pos'; length in beats. The notes go into the part under 'start' or the part ending exactly there (which is extended); otherwise a new part spanning whole bars is created. mode 'replace' first removes the notes that start in [start, start + length) - use it to rewrite a section in place. One undo step (two when a part is created).

| Parameter | Type | Required | Description |
|---|---|---|---|
| `length` | number |  | Length of the range in beats (default: up to the end of the last note) |
| `mode` | `add` \| `replace` |  | add (default) or replace |
| `notes` | array of objects | yes |  |
| `notes[].channel` | integer |  | 1-16 (default 1) |
| `notes[].length` | number |  | Beats (default 1) |
| `notes[].pitch` | integer or string | yes | MIDI note number or name: 60 = "C3", "F#2", "Bb4" |
| `notes[].pos` | number or string |  | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |
| `notes[].start` | number |  | Beats after the range start (default 0) |
| `notes[].velocity` | integer |  | 1-127 (default 100) |
| `start` | number or string | yes | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |
| `track` | string or integer | yes | Track id from project_overview ("trk_..."), 1-based index, or exact track name |

## edit_notes

**Edit or delete MIDI notes**

Change or delete existing notes by id (from get_notes) in one undo step. Per change: pitch or transpose (semitones), velocity, move (beats, +/-) or pos (absolute), length (beats). Notes whose pitch or timing change are replaced and get new ids, returned in replaced_ids.

| Parameter | Type | Required | Description |
|---|---|---|---|
| `changes` | array of objects |  |  |
| `changes[].id` | string | yes | Note id |
| `changes[].length` | number |  | Beats |
| `changes[].move` | number |  | Beats, +/- |
| `changes[].pitch` | integer or string |  | MIDI note number or name: 60 = "C3", "F#2", "Bb4" |
| `changes[].pos` | number or string |  | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |
| `changes[].transpose` | integer |  | Semitones, +/- |
| `changes[].velocity` | integer |  | 1-127 |
| `delete` | array of string |  | Ids of notes to delete |

## add_track

**Add a track**

Add an empty track at the end of the track list (one undo step).

| Parameter | Type | Required | Description |
|---|---|---|---|
| `name` | string |  | Track name |
| `type` | `midi` \| `instrument` \| `audio` \| `folder` \| `group` |  | default midi |

## update_track

**Rename or delete a track**

Rename a track, or delete it together with all its parts (delete: true). One undo step.

| Parameter | Type | Required | Description |
|---|---|---|---|
| `delete` | boolean |  | Delete the track |
| `name` | string |  | New name |
| `track` | string or integer | yes | Track id from project_overview ("trk_..."), 1-based index, or exact track name |

## edit_time

**Insert, delete or clear time**

Arrange sections across all tracks in one undo step. insert: insert empty time in [from, to) and move everything after it back. delete: cut [from, to) out and close the gap. clear: remove the content of [from, to) and keep the gap; parts crossing the borders are split.

| Parameter | Type | Required | Description |
|---|---|---|---|
| `action` | `insert` \| `delete` \| `clear` | yes | What to do |
| `from` | number or string | yes | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |
| `to` | number or string | yes | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |

## import_audio

**Import audio files**

Create a new audio track with audio files (WAV/AIFF) placed at project positions.

| Parameter | Type | Required | Description |
|---|---|---|---|
| `files` | array of objects | yes |  |
| `files[].name` | string |  | Event name |
| `files[].path` | string | yes | Absolute path of a WAV or AIFF file |
| `files[].pos` | number or string |  | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |
| `track_name` | string |  | Name of the new audio track |

## undo

**Undo or redo**

Undo the last edit steps in Cubase (or redo them with redo: true), e.g. to go back after listening.

| Parameter | Type | Required | Description |
|---|---|---|---|
| `redo` | boolean |  | Redo instead of undo |
| `steps` | integer |  | Number of steps, default 1 |

## export_mix

**Render audio to listen**

Render the project mix of [from, to) (default: between the locators) to an audio file and return its path, so the result can be listened to. Cubase writes to the project's MixDown folder (audiopreview.wav, numbered -01, -02 ... when the file exists).

| Parameter | Type | Required | Description |
|---|---|---|---|
| `format` | `wav` \| `aiff` |  | default wav |
| `from` | number or string |  | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |
| `to` | number or string |  | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |

## analyze_audio

**Measure how it sounds**

Measure a rendered section so changes can be judged by numbers: loudness (integrated LUFS, short-term and momentary maximum, loudness range), peak and true peak, RMS, crest factor, clipping, stereo correlation and width, level per frequency band (sub, bass, low_mid, mid, high_mid, presence, brilliance) and a loudness timeline per bar, plus plain-language notes (silence, clipping, phase problems). Without 'file' it first renders [from, to) of the mix (default: between the locators), like export_mix. With 'compare_to' (an earlier render of the same range) it adds the changes: loudness, peaks, bands, stereo, per-bar change_lu, and difference_db, the level of what changed relative to the earlier render (identical: true if nothing did). Typical loop: analyze_audio -> edit -> analyze_audio with compare_to = the previous file.

| Parameter | Type | Required | Description |
|---|---|---|---|
| `compare_to` | string |  | Earlier render (file path) to compare with, e.g. the 'file' of a previous analyze_audio |
| `file` | string |  | Audio file to measure (WAV or AIFF). Default: render the mix of [from, to) now |
| `from` | number or string |  | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |
| `timeline` | `bars` \| `even` \| `none` |  | Loudness timeline per bar (default when the project range is known), in even pieces, or none |
| `to` | number or string |  | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |

## locators

**Get or set the locators**

Get the left and right locators, or set them when both 'left' and 'right' are given.

| Parameter | Type | Required | Description |
|---|---|---|---|
| `left` | number or string |  | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |
| `right` | number or string |  | Project position: bar number (1 = project start, 9.5 = middle of bar 9), "bar.beat.sixteenth.tick" such as "5.3.1.0" (120 ticks per sixteenth), or seconds such as "12.5s" |

## transport

**Transport**

Start or stop playback, switch recording or cycle on or off.

| Parameter | Type | Required | Description |
|---|---|---|---|
| `action` | `play` \| `stop` \| `record` \| `cycle` | yes | What to do |
| `state` | boolean |  | For record/cycle: on (default) or off |

## run_command

**Run a Cubase command**

Execute any Cubase command from the Key Commands catalogue (English internal names, see list_commands), e.g. {category: 'Edit', name: 'Split At Cursor'} or {category: 'MIDI', name: 'Quantize'}. Commands act on the current selection and cursor like the menu item. Commands that open dialogs wait for the user. check_only reports whether the command is currently available without running it.

| Parameter | Type | Required | Description |
|---|---|---|---|
| `category` | string | yes | Command category |
| `check_only` | boolean |  | Only check |
| `name` | string | yes | Command name |

## list_commands

**Search Cubase commands**

Search the Key Commands catalogue (category + name) for run_command.

| Parameter | Type | Required | Description |
|---|---|---|---|
| `filter` | string |  | Case-insensitive substring, e.g. 'split' or 'quantize' |
| `limit` | integer |  | Default 100 |

## cubase_status

**Connection status**

Version of the extension and whether it is connected to Cubase.

No parameters.

## debug_inspect

**Inspect host objects (debug)**

Reverse-engineering aid: inspect live Cubase objects. action describe(handle) | qi(handle, iids[]) | vtable(handle, first, count) | call(handle, slot, args[], ret) | call(function, handle|'none', args[], ret) | adopt(address) | read(address, size). Roots: context, host, plugin, handler. call args: numbers, '#N', 'str:..', 'str16:..', 'buf:N', 'f:1.0'; ret: u64|i32|double|obj|void. Calls are guarded against crashes but can corrupt Cubase's state.

| Parameter | Type | Required | Description |
|---|---|---|---|
| `action` | `describe` \| `qi` \| `vtable` \| `call` \| `adopt` \| `read` | yes |  |
| `address` | string |  |  |
| `args` | array |  |  |
| `count` | integer |  |  |
| `first` | integer |  |  |
| `force` | boolean |  | Allow release/destructor slots |
| `function` | string |  | Static (unslid) code address in the Cubase executable; this = handle (or 'none') |
| `handle` | string |  |  |
| `iids` | array of string |  |  |
| `ret` | string |  |  |
| `size` | integer |  |  |
| `slot` | integer |  |  |

## raw_request

**Raw project plug-in request (debug)**

Send a raw JSON request to Cubase's project plug-in service (command: CreateTracks | ExportMix | Transport | Locators | GetMusicalTrack). payload_version is added automatically.

| Parameter | Type | Required | Description |
|---|---|---|---|
| `payload` | object | yes |  |
| `timeout_s` | number |  | Default 60 |
