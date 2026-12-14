# Robustness against Cubase updates

cubase-mcp drives undocumented Cubase internals, and any Cubase update can move or change them. Pinning
the plug-in to tested builds would not help: it would switch features off on every update, including the
many where nothing relevant changed. So the plug-in does not trust version numbers, slot numbers or addresses.
It **recognizes the code it needs** in whatever Cubase build is running:

1. **Find, don't assume.** Every internal method and function is located at run time by its code. A method
   that moved to another vtable slot is followed there.
2. **Never guess.** Something that cannot be found unambiguously is not called. Only the tools that need it
   fail, with a clear reason; everything else keeps working.
3. **Alternatives before failure.** Fragile paths get a second, more stable route (§5).
4. **Repair with tooling.** When code really changed, regenerating the fingerprint table from the new build
   takes minutes, not an RE session.

## 1. What we depend on (analysed: Cubase 16.0.5.174, macOS arm64)

| Layer | Examples | Count | How it is handled |
|---|---|---|---|
| Non-virtual functions, data addresses | FolderGroup createTrack, MMacroCommand ctor, command registration, AddTrack undo-name resource | 5 + 1 | found by code pattern anywhere in `__text`, must match exactly once (§3) |
| Primary vtable slots of internal classes | Binding::Value 29/30/36/37/50–52, VSTVolumeValue 116/118/120/121, UMenuValue 106/111, UCommandMenuItem 34 | 14 | found per object by fingerprint, shifts followed via anchors (§2) |
| Raw field offsets | plug-in parameter title/units (+0x90/+0xa8), MMacroCommand size | 3 | plausibility-checked; to be replaced (§5) |
| Slots of IID'd Steinberg interfaces | IProjectEdit, IProjectObject2, IMidiEvent, ITrack, IAutomation, IController, IValue2 | ~45 | fixed; Steinberg versions interfaces by IID, old IIDs keep their layout |
| RTTI class names, controller value names, IIDs/CIDs | MFolderTrack, `volume`, `readEnable`, PProjectEdit … | ~55 | fixed; very stable |
| Behaviour | performEdit needed for audio, readEnable = R button, folder-group creation path | — | only a render check shows it (§6) |

All numbers live in `source/cubase_abi.h`; nothing else hard-codes them.

## 2. Virtual methods: fingerprints and anchors

`scripts/gen_abi_fingerprints.py` reads a Cubase executable (RTTI, vtables; `scripts/abi_scan.py`) and writes
`source/abi_fingerprints.inc`:

- for every method cubase-mcp calls, the **normalized fingerprints** of its implementations in *all* classes
  derived from the declaring class (Binding::Value: 241 classes). Normalized means: the instructions up to the
  first `ret`, with PC-relative and call immediates masked (`adrp`, `add`/`ldr` on an adrp page, `b`, `bl`,
  `cbz`, `tbz`, `b.cond`, literal loads), so the same code at another address, or calling functions that
  moved, still matches;
- **anchors**: the slots around them whose fingerprints are unique within ±16 slots in every derived class
  (127 of 132 entries).

At run time (`source/abi_resolver.cpp`), the first call of a method on an object's vtable:

1. finds the nearest anchors below and above the method's analysed slot, and how far each has shifted;
2. confirms the method's own fingerprint at the slot the anchors predict. This also places methods whose code
   is trivial and shared (`setValue` and `endEdit` are a bare `ret` in many classes), which could not be told
   apart alone;
3. a method with a unique fingerprint is also found on its own within ±16 slots;
4. if the code at the predicted slot differs slightly (similarity ≥ 85 %, e.g. other register allocation) and
   at least two anchors agree on the position, it is accepted as *similar*;
5. otherwise it is *missing*: the call is refused with a clear error.

The result is cached per vtable. `cubase_status` lists every internal used so far: `exact`, `moved` (with
the new slot), `similar` or `missing`.

## 3. Non-virtual functions and data

The same table holds code patterns: the first instructions of each function, and for data the instructions
around the `adrp`/`add` pair that loads it. The resolver scans the main executable's `__text` for the
normalized pattern. It must occur exactly once, otherwise the feature is refused. For data, the address is
decoded from the `adrp`/`add` found. The analysed address is not used, so relinking (every build) does not
matter.

## 4. Build identity (informational)

`cubase_status` reports version, `LC_UUID` and architecture, and whether the fingerprints were generated from
this very build. Nothing is switched on or off by it. Bug reports name the build.

## 5. Alternatives for fragile paths

| Feature | Primary path | Alternative (to build) |
|---|---|---|
| Group channel | FolderGroup createTrack (non-virtual functions) | projectplugin JSON service `CreateTracks`, if it accepts group tracks |
| Plug-in parameter names | VstParamValue fields +0x90/+0xa8 (plausibility-checked; VstParamValue has no title accessor) | VST3 `IEditController::getParameterInfo` of the plug-in itself |
| Volume dB ↔ position | VSTVolumeValue 120/121 | own conversion from the measured fader curve (25856 = 0 dB …) |
| Undo label | AddTrack resource string | any located `String`, or no label |
| Binding setters | primary slots 29/37 + performEdit | IValue2 slot 6 setInt (does set + performEdit; interface vtable) |

## 6. Verification

- `tests/abi_test.cpp` (unit test, no Cubase): builds vtables from the real fingerprints and simulates
  updates. A method is inserted or removed (methods are found at their new slots, trivial ones via anchors).
  Code is replaced (refused). One instruction changes (accepted as similar). A function moves (found) or
  appears twice (refused). A data address is decoded.
- Live regression suite on a scratch project (to build, `tests/live_test.py`): every mutating tool, checked by
  its **audible** result with `analyze_audio` (mute → silence, −6 dB → −26 LUFS, pan, plug-in cut, bypass,
  send to a new group, automation, undo/redo), plus the `cubase_status` resolution table. Run it on each
  Cubase update, ideally on beta builds.

## 7. Crash containment

`runGuarded` turns SIGSEGV into an error. Calls only go to code that was positively recognized (§2, §3), so a
changed layout leads to "missing", not to a call into the wrong method.

## 8. Platforms

Fingerprints are per architecture: the Intel slice of Cubase needs its own table (same generator, x86-64
normalization). Windows needs an x64 back end for the scanner and resolver; table format and resolver logic stay.

## 9. Status and next steps

Done and verified live in Cubase 16.0.5.174: `cubase_abi.h`, fingerprint generator (checks offline that every
pattern occurs exactly once), run-time resolver for all class-tier methods and all non-virtual functions/data,
`cubase_status` report per method and class, resolver unit test. Patterns carry constraints (the vtable or
string they load), and identical copies (same instructions, same absolute targets, e.g. complete/base-object
constructors) count as one function.

| Next | Content |
|---|---|
| Live suite | `tests/live_test.py` as described in §6 |
| Interface slots | fingerprint the IID'd interface vtables too, so even those are confirmed, not assumed |
| Alternatives | the routes of §5, starting with parameter names via VST3 and groups via `CreateTracks` |
| Intel slice | x86-64 normalization in generator and resolver |
| — | Ask Steinberg for official access to the Project Plugin / project APIs |
