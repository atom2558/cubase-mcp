# Robustness against Cubase updates — strategy

cubase-mcp drives undocumented Cubase internals. Any Cubase update can move or change them. The goal is not
"never break" (impossible without an official API) but:

1. **Never guess.** On an unknown build, no call goes to an address or slot that has not been re-confirmed.
2. **Fail per feature, not per plug-in.** A changed internal disables only the tools that need it, with a clear
   reason in `cubase_status` and in the tool error.
3. **Repair in hours, not days.** A new Cubase build gets a new profile from tooling, not from a manual RE session.

## 1. What we depend on today (Cubase 16.0.5, macOS arm64)

Ordered from most to least fragile:

| Layer | Examples | Count | Breaks when |
|---|---|---|---|
| Static function / data addresses | FolderGroup createTrack 0x100a5fa40, MMacroCommand ctor, command registration, resource string 0x104b46f60 | 5 functions + 1 datum | every build (any relink); already signature-checked |
| Raw field offsets | plug-in parameter title/units at Binding value +0x90/+0xa8, `operator new(0x48)` for the macro | 3 | class layout changes |
| Primary vtable slots of internal classes | Binding::Value 29/30/36/37/49–52, VSTVolumeValue 116/118/120/121, VstEffectTypeValue 106/111, UCommandMenuItem 34 | ~20 | a base class gains or loses a virtual method (minor updates possible) |
| Slots of Steinberg COM-style interfaces (with IID) | IProjectEdit 4/5/6/11/12, IProjectObject2 10/11/20–28, IMidiEvent, ITrack 6/7, IAutomation, IController 4, IValue2 | ~45 | rarely: Steinberg versions interfaces by IID (`IProject4`), old IIDs keep their layout |
| RTTI class names | MFolderTrack, MDeviceTrackEvent, GroupChannel, VSTVolumeValue, `Steinberg::ITrack` base lookup … | ~20 | class renames (rare) |
| Controller value names | `volume`, `mute`, `readEnable`, `inserts:slot<n>:effectType`, `sends:…` | ~15 | rare; the names are also used by remote control / project files |
| IIDs / CIDs | IHostClasses, PProjectEdit, MMidiNote, MParamEvent … | ~20 | practically never |
| Behaviour | setter + performEdit needed for audio, readEnable = R button, folder-group creation path | — | silently: everything "works" but is inaudible |

The last row is the dangerous one: a value can read back correctly and still do nothing. Only a render check
catches it (see §6).

## 2. Build identity

At load time, read the Cubase main image's `LC_UUID` and `CFBundleShortVersionString` and use the UUID as the
key for everything below. `cubase_status` reports version, UUID and whether the build is *verified*,
*located* or *unknown*. Log it, so every bug report names the build.

## 3. A dependency manifest instead of scattered constants

Replace the constants in `project_api.cpp` (Slot, MixSlot, FxSlot, AutoSlot, InternalFn, offsets) with one
manifest: each entry has an id (`binding.performEdit`), its kind (static fn, vtable slot, offset, class name …),
how to locate it, how to verify it, and the features that need it (`set_mixer`, `set_send`, …).
Code asks the manifest (`dep("binding.performEdit")`) and gets either a confirmed value or an exception that
disables the feature. This gives us one place to see what a Cubase update broke, and the feature gating of §5
for free.

## 4. Locate instead of hard-coding

A **profile** maps the manifest ids to concrete values for one build (UUID). Profiles come from three sources,
tried in order:

1. **Shipped profile** for known builds (tested, §6). Fast path, no scanning.
2. **Runtime locator** for unknown builds, run once and cached on disk:
   - *Static functions*: find them by anchors that survive relinking, not by address. The anchors we already
     used manually: unique strings (`"FolderGroupTrack"`, `"AddTrack"`), typeinfo names (the createTrack
     lambda's `…FolderGroup8Services11createTrack…`), the `__func` vtable that references them, and its unique
     caller. Then compare a *normalized* fingerprint of the function (instruction stream with `adrp/add/bl`
     immediates masked) with the known one.
   - *Vtable slots*: find the class's vtable through its RTTI name, then look for the slot whose target
     function has the known normalized fingerprint. If the base class gained a method, the function moved to
     another slot but keeps its body: the locator finds it at the new index.
   - *Offsets*: no locator; replace them (§7).
3. **Not found** → the dependency is *missing*, its features are disabled. No fallback guessing.

If a fingerprint matches only approximately (function body changed), the dependency is *changed*: disabled
until someone re-analyses it. This is the "never guess" rule from the RE work, made mechanical.

The same locators run **offline** as a script (Python + r2, on top of `docs/re/xref.py`, `fstart2.py`,
`dec.py`) against a new Cubase binary and write a profile file. That is how a profile for a new build gets made
before users even install it.

## 5. Feature gating and alternatives

Each tool lists its dependencies. On start-up the plug-in resolves them and:

- hides or marks tools whose dependencies are missing (`tools/list` description: "unavailable in Cubase
  16.0.7: <reason>"), and returns that reason if called anyway;
- keeps every other tool working.

For fragile features, keep an **alternative path** ready, ordered by stability (and per the project rule
"first an alternative, then disable"):

| Feature | Primary path | Alternative |
|---|---|---|
| Group channel | FolderGroup createTrack (static fns) | projectplugin JSON service `CreateTracks`, if it accepts group tracks (to check) |
| Plug-in parameter names | Binding value +0x90/+0xa8 | VST3 `IEditController::getParameterInfo` of the plug-in itself (public, stable API) |
| Volume dB ↔ position | VSTVolumeValue 120/121 | own conversion from the measured fader curve (25856 = 0 dB …) |
| Undo label | resource string 0x104b46f60 | own `String` built through a located constructor, or no label |

## 6. Verification: a live regression suite

The test host cannot reach Cubase internals, so the real test is in Cubase. Turn what we did by hand into a
script (`tests/live_test.py`):

- opens/creates a scratch project (never the user's), imports the −20 LUFS sine,
- runs every mutating tool and checks the **audible** result with `analyze_audio`: mute → silence, −6 dB →
  −26 LUFS, pan, plug-in cut, bypass, send to a new group, automation curve, undo/redo,
- prints a table per manifest id: ok / changed / missing.

A build becomes *verified* (its profile is shipped) only after this suite passes. Run it on each Cubase update,
ideally on beta builds (Steinberg beta programme).

## 7. Reduce the fragile surface

Move dependencies up the table in §1 wherever possible:

- **Offsets → public API**: parameter title/units through the plug-in's own VST3 controller.
- **Static functions → interfaces**: search the IHostClasses list (253 classes) for a command or service that
  creates group channels via an IID'ed interface; the folder-group path stays as fallback.
- **Primary Binding slots → IValue2** (subobject with its own, more stable vtable) where an equivalent exists:
  IValue2 6 setInt already does set + performEdit.
- **JSON service first**: whatever the official projectplugin service (`CreateTracks`, `ExportMix`,
  `Locators`, `Transport`) covers is the most stable path; it is what Tonalic/Illugen rely on.

## 8. Crash containment

`runGuarded` turns SIGSEGV into an error, but a bad call can still corrupt state before it faults. So:

- on an *unknown* or *located* (not verified) build, start in **safe mode**: read-only tools plus edits that
  use only IID interfaces; fragile features need an explicit `cubase_status {"enable_unverified": true}` or a
  passing self-test;
- before the first fragile call per session, trigger Cubase's own project backup/auto-save (`File/Save` is not
  acceptable without asking; an auto-save command or "Save New Version" only with the user's consent).

## 9. Platforms

The manifest and the locators are platform-neutral; profiles are per platform and build. A Windows port then
means: new fingerprints (x64 instead of arm64) and a Windows locator back end, the manifest and gating stay.

## 10. Order of work

| Phase | Content | Effort |
|---|---|---|
| 1 | Build identity + `cubase_status` report; manifest with the current constants; per-feature gating; parameter names via VST3 API | 1–2 days |
| 2 | Live regression suite (`tests/live_test.py`) on a scratch project | 1 day |
| 3 | Offline profile generator (strings, RTTI, normalized fingerprints) from the existing RE scripts | 2–3 days |
| 4 | Runtime locator using the same fingerprints, cached per UUID; safe mode for unverified builds | 2–3 days |
| 5 | Replace fragile paths (§7) where an interface exists; check JSON `CreateTracks` for groups | open |
| — | Ask Steinberg for official access to the Project Plugin / project APIs | parallel |

Phases 1–2 already give the most important property: an update can no longer break things silently, and we
know within minutes what broke.
