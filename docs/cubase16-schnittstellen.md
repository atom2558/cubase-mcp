# Cubase 16 – Schnittstellen für die Fernsteuerung (Reverse-Engineering-Notizen)

Stand: 2026-12-13 · Cubase Pro 16.0.5.174 (macOS, arm64-Slice) · Werkzeuge: radare2 + r2ghidra, eigene Python-Scanner

Ziel: Ein Agent soll in einem **offenen** Projekt fortlaufend einen Bereich bearbeiten, anhören und
ändern können. Er soll Spuren anlegen, WAV- und MIDI-Dateien ergänzen, schneiden, mischen und rendern –
**alles per MCP, ohne Dialoge und ohne UI-Automation**.

Adressen gelten für den arm64-Slice von `Cubase 16` (Basis 0x100000000) bzw. der jeweiligen Bundles (Basis 0).
Sie gelten nur für genau diese Build-Version.

---

## Übersicht und Bewertung

| # | Schnittstelle | Weg hinein | Kann | Bewertung |
|---|---|---|---|---|
| 1 | **Project-Plugin-API** (`IProjectPluginHost::request`) | eigenes VST3 der Klasse „Project Plugin Audio Class“ | Spuren anlegen (auch mit Audio-Clips aus Dateien), Mix exportieren, Transport, Locatoren, Musik-Spuren (Tempo/Tonart/Akkorde/Taktart) lesen | **Hauptkandidat** – offiziell, aber undokumentiert; dialogfrei |
| 2 | MIDI Remote API (NeoCP) | JS-Script in Cubase + virtuelle MIDI-Ports | Transport, Locatoren, Mixer, Plug-in-Parameter, 1.454 Key Commands | läuft; Grenzen siehe unten |
| 3 | Edit-Schnittstellen aus OmnivocalAgent (`IProjectEditHook`, `IEditStep`, `ISKIEditExecution`) | eigenes Component-Bundle | Events/Parts im Projekt schreiben (Omnivocal schreibt Noten/Lyrics) | stark, aber IIDs/VTables noch offen |
| 4 | ARA (`araservice.bundle`) | ARA-Plug-in | Audio/MIDI-Inhalte von Regionen lesen | lesend nützlich für Analyse |
| 5 | DAWproject-Filter | Datei-Import | ganzes Projekt erzeugen | nur One-Shot, öffnet neues Projekt |
| 6 | EuCon-Adapter (`euconadapter.bundle`) | Avid-EuCon-Netzwerkprotokoll | Mixer/Transport/Commands | proprietär; nur notiert |
| 7 | Frida/lldb (Entitlement `get-task-allow`) | Prozess-Attach | beliebige interne Funktionen aufrufen | Debug-/Notfallweg |

---

## 1. Project-Plugin-API (Cubase 16) – dialogfreie Projektbearbeitung

### Was es ist
Neu in Cubase 16: Plug-ins wie **Celemony Tonalic** und **Waves Illugen** stehen im „Flow Rack“ der rechten
Zone (`FlowRack`, `ProjectPluginDevice`, `ProjectPluginPrimer`) und greifen über eine JSON-Request-API auf
das Projekt zu. Steinberg hat diese API nicht veröffentlicht.

### Kette
```
eigenes VST3 (Kategorie "Project Plugin Audio Class")
   └─ bekommt IProjectPluginHost  (Cubase: Steinberg::ProjectPluginHost)
        └─ request(json, callback, &requestId)
             └─ QI → IProjectPluginService  (Components/projectplugin.bundle)
                  └─ parst JSON, verzweigt nach "command"
```

### Interfaces

| Interface | IID (FUID-Bytes) | Methoden (nach FUnknown) | Fundort |
|---|---|---|---|
| `IProjectPluginHost` | `575879F1-B270-48BF-821D-BE119CD3835F` | [3] `request(const char* const& json, IProjectPluginRequestCallback* cb, uint64& requestId)` → tresult · [4] Lookup per `requestId` (vermutlich cancel/isPending) | Cubase: VTable `0x1040f1478`, IID-Konstante `0x10397ba20` |
| `IProjectPluginHostErrors` | `0B1B5E11-DBFC-4029-BBC1-9C062B3F99CB` | [3] eine Methode (`0x10189ed2c`) | VTable `0x1040f14b0`, IID `0x10397ba30` |
| `IProjectPluginService` | `E20B81BA-5D39-4949-9C8E-E9693872DEF6` | [3] `request(json, …, status*)` (Eintritt `projectplugin` `0x9824` → `0x939c`) | projectplugin VTable `0x40400`, Objekt-Offset +0x30 |
| `IProjectPlugin` | `7352BE70-C2C6-4F31-96D1-5C588BBBBAE7` | [3] unbekannt, `void` (Cubases `AXtFlowPlugin`: leere Funktion) | IID-Init Cubase `0x101895de8`, QI-Aufruf `0x10189595c` |
| `IProjectPlugin2` | `1BCAC41C-0F03-46AE-A4A9-29B2AA9B925A` | [3] `int32 flag()` → Cubase speichert `flag != 0` pro Plug-in (`AXtFlowPlugin` liefert 1) | Aufruf `0x101895a28` |
| `IProjectPluginRequestCallback` | (keine QI, direkt aufgerufen) | [3] `started(uint64 id)` · [4] `finished(uint64 id, const char* const& json)` · [5] `failed(uint64 id)` | Lambda `0x10189f468` |

Mangled: `ZN9Steinberg17ProjectPluginHost7requestERKPKcPNS_29IProjectPluginRequestCallbackERy`.
Implementierung: Cubase `0x10189e56c` (QI auf `IProjectPluginService`, kopiert JSON, gibt `requestId` aus).

Klassenstruktur `ProjectPluginHost`: FObject an +0x00, `IProjectPluginHost` an +0x10, `IProjectPluginHostErrors` an +0x18.

Klassenstruktur `ProjectPluginComponent` (in projectplugin.bundle): `Directly<IActionHandler, IProjectNotification2,
IProjectStorageNotification, IProjectPluginService>`. QI bei `0x982c`.

### JSON-Protokoll (aus projectplugin.bundle)

Gemeinsame Felder: `payload_version` (Format per Regex `^\d{4}\.\d{2}\.\d{2}$`, z. B. `"2026.10.01"` – das
Build-Datum des Bundles lautet `2026.10.01`), `command`.

Antwortfelder: `response_name`, `response_status` (`Success` / `Failure`), `response_action`.

| `command` | Handler (projectplugin) | Felder (aus Strings und Parser) | Wirkung |
|---|---|---|---|
| `CreateTracks` | `0x3984` | `tracks[]`: `name`, `color` (`#rrggbbaa`), `select`, `type` (`Audio` / `MIDI` / `folder` / `folderGroup`), `clips[]`: `file_path`, `start_time`, `length`, `auto_convert` | legt Spuren an; **importiert Audio-Clips aus Dateien** (WAV/AIFF) direkt auf die neue Spur |
| `ExportMix` | `0x9d4c`-Familie | `file_type` (`Wave File` / `AIFF File`), `range`, `mode`, `start_time`, `duration`, `file_path` | **Mixdown rendern** → `file_name`, `file_length`, `sample_rate`. Damit lässt sich ohne Audio-Mitschnitt und ohne macOS-Freigabe anhören |
| `Transport` | `0x557c` | `action`: `Start` / `Stop` / `Record` / `Cycle` | Transport |
| `Locators` | `0x5924` | `left_locator_time`, `right_locator_time` (Einheit vermutlich `Seconds`) | Locatoren lesen/setzen |
| `GetMusicalTrack` | `0x913c` | `track`: `Tempo` / `Key Signature` / `Chord` / `Bar Signature`; Antwort `events[]` (`tempo`, `root`, `mask`, `bassNote`, `keyNote`, `numerator`, `denominator`) | Tempo, Tonart, Akkorde und Taktart lesen |

Request-Klassen (RTTI): `MixExportRequest`, `CreateTracksRequest`, `TransportRequest`, `LocatorsRequest`,
`GetMusicalTrackRequest`; der Parser liegt bei `0x11230`.

### Erkennung des Plug-ins durch Cubase
- VST3-Klassenkategorie: **`"Project Plugin Audio Class"`** (Cubase-String). Analog dazu heißt die Kategorie für normale Effekte `"Audio Module Class"`.
- In Projekten wird das Plug-in unter `ProjectPluginName`, `ProjectPluginFuid` und `ProjectPluginChannel` gespeichert.
- Die UI kennt `AddFlow` und `PlugMenu`; ein neues Plug-in wird also im Flow Rack über „+“ hinzugefügt. Einmal hinzugefügt, wird es mit dem Projekt bzw. der Vorlage gespeichert.

### Host-Zugang
`ProjectPluginHost` ist ein globales Singleton (Static-Init bei `0x1018a01ac`, direkt neben „VstHostContextInit“). Der Request wird asynchron über eine Lambda abgearbeitet: Cubase ruft `IProjectPluginService::request` auf und danach den Callback. Annahme, die noch in Cubase zu prüfen ist: Das Plug-in erhält den Host per `queryInterface` auf den Kontext aus `IPluginBase::initialize`.

### Umsetzung
`cubase-flow-mcp/` enthält das VST3-Plug-in „Flow MCP Bridge“ (Kategorie „Project Plugin Audio Class“) mit eingebautem MCP-Server (Streamable HTTP) auf `http://127.0.0.1:7720/mcp`. Log: `~/Library/Logs/CubaseFlowMCP.log`.

### Offene Punkte
1. Bekommt das Plug-in den Host über den `initialize`-Kontext? Sonst müssen weitere Wege untersucht werden.
2. Genaue Werte für `range`, `mode` und Zeitformate (Sekunden vs. PPQ).

---

## 2. MIDI Remote API (über NeoCP)

- ES5-Scripte (Duktape) in `~/Documents/Steinberg/Cubase/MIDI Remote/Driver Scripts/Local/`.
- NeoCP-Bridge: SysEx-JSON über die virtuellen Ports „NeoCP to Cubase“ / „NeoCP from Cubase“. Gebunden sind 3.537 Controls und 1.454 Key Commands. Dazu kommt DirectAccess (Objektbaum von Mixer, Insert-Plugins und Transport).
- **Getestet:**
  - Funktioniert: Transport, Cycle, Metronom, Cursor, Locatoren (nach Fix für das deutsche Format „Takte+Zählzeiten“), Tempo.
  - Grenze: **Alle „Add Track“-Befehle öffnen den modalen Dialog „Spur hinzufügen“, auch „MIDI“.**
  - Blockade: Solange ein Dialog offen ist, wird keine neue Bridge-Verbindung angenommen. Werden die virtuellen Ports dabei neu angelegt, ist die Verbindung bis zum Neustart von Cubase tot. Die Ports müssen deshalb dauerhaft offen bleiben (Daemon).
- Kein Zugriff auf Parts und Events: kein Schneiden, keine MIDI-Noten. Dafür bleiben nur die Key Commands (Split, Glue, Quantize …) auf die jeweils aktuelle Auswahl.

## 3. Edit-Schnittstellen (aus Yamaha OmnivocalAgent)

`/Library/Application Support/Steinberg/Components/OmnivocalAgent.bundle` schreibt live Noten und Lyrics in Parts und nutzt dafür
`IProjectEditHook`, `IEditStep` und `ISKIEditExecution`. Aus den Static-Initializern sind 27 FUIDs extrahiert. Diese drei kommen nur in
Cubase und Omnivocal vor (Cluster bei Cubase-Datei-Offset ~0x39ffxxx) und sind damit die wahrscheinlichen Edit-Interfaces:
`127806AF-826D-4B67-BB4E-6A0748E32BC3`, `EDB0D1BA-2E32-48D9-822B-3DC0696428C9`, `280D584E-88EF-43EC-908F-7C22AE6994FB`.
Damit ließe sich das Schneiden und Ändern von Events umsetzen, also das, was die Project-Plugin-API nicht kann.

## 4. Weitere Komponenten (Interface-Inventar)

| Bundle | Interessante Interfaces | Nutzen |
|---|---|---|
| `araservice` | `IARAContentAccess`, `IARAAudioReader`, `IARAPlaybackRegion` … | Audio- und Noteninhalte lesen |
| `hostchannelaccess` | `IMixerGainPropertyNotification`, `IProjectNotification` | Mixer-Änderungen beobachten |
| `euconadapter` | `IPlugController`, `IParameter`, `IDirectFeedBack` | EuCon-Fernsteuerung |
| `linkservice` | `ITransportStartResolver`, `ITimerCallback` | Ableton Link / Transport |
| `mediaservice` | nng-IPC `ipc:///tmp/smtg_media_services_command` / `_response`, `IServiceRegistry` | MediaBay-Dienstprozess; kein Projektzugriff erkennbar |
| `stemseparation`, `audio2chords` | `IAudioStreamAccessor`, `IActionHandler` | KI-Analysewerkzeuge, Muster für Audiozugriff |
| `webview` | `IWebView`, `IWebViewScripting` | UI-Hosting für Plug-ins (vermutlich nutzen Tonalic/Illugen dies) |
| `Filters/dawproject.bundle` | DAWproject-Import/-Export | Projekt-Snapshot lesen oder schreiben |

Das Interface `IActionHandler` (IID `7A43C28E-BAC2-48D1-B72D-1AA220FEBF10`, wahrscheinlich) und ein Notification-Interface
(`D361D332-604A-4DF7-83B1-7B91A35184DB`) implementieren fast alle Komponenten. Darüber kommen Key Commands bzw. Aktionen in Komponenten an.

## 5. Sonstiges

- Cubase-Entitlements: `get-task-allow` und `disable-library-validation`. Frida und lldb können sich anhängen, und eigene unsignierte Bundles werden geladen.
- Yamaha `ysusb_aadm_extension` blockierte am 13.12. den Main-Thread (USB-Geräteliste, wiederkehrender Timer). Das hat mit der Fernsteuerung nichts zu tun.

---

## Werkzeuge (in diesem Ordner bzw. im Scratchpad der Sitzung)
- `re/iids2.py` – FUIDs aus `__mod_init_func`-Initializern (Muster adrp/add → `ldr q` → `stur q,[x,8]`)
- `re/xref.py` – ADRP+ADD/LDR-Querverweise auf Adressen in großen Binaries, ohne r2-Vollanalyse
- `re/strrefs.py` – Strings, die in einem Codebereich referenziert werden
- VTables von Cubase: Zeiger in `__DATA_CONST.__const` liegen unverschlüsselt vor (keine Chained-Fixup-Kodierung im arm64-Slice).

## Live verifiziert (2026-12-13, Cubase 16.0.5, Flow MCP Bridge als „Erweiterung“)

Cubase übergibt `IProjectPluginHost` über den `initialize`-Kontext des Plugins. Alle Zeiten sind in Sekunden. `payload_version` lautet "2026.10.01".

| Befehl | Funktionierende Payload | Antwort / Hinweis |
|---|---|---|
| CreateTracks | `{"tracks":[{"type":"MIDI","name":"X"}]}` | Kein Dialog. `type`: Audio/MIDI/folder/folderGroup |
| CreateTracks + Clip | `{"tracks":[{"type":"Audio","name":"X","clips":[{"type":"Audio","file_path":"/abs.wav","start_time":8.0,"length":1.0,"name":"Sine"}]}]}` | Ohne `type` im Clip schlägt der Befehl fehl. `start_time` muss eine Zahl sein (ein String ergibt 0). Ohne `length` entsteht ein Event der Länge 0; deshalb setzt die Bridge `length` automatisch aus dem WAV/AIFF-Header. `auto_convert` lässt die Anfrage scheitern. |
| Locators | `{"action":"Get"}` / `{"action":"Set","left_locator_time":7,"right_locator_time":10}` | Pflichtfeld `action`. Die Antwort auf Set enthält die alten Werte, daher danach Get aufrufen. |
| Transport | `{"action":"Start\|Stop\|Record\|Cycle","state":true}` | Pflichtfelder `action` und `state` (bool) |
| GetMusicalTrack | `{"type":"Tempo","range":{"mode":"Seconds","start_time":0,"duration":30}}` | Pflichtfeld ist `type`, nicht `track`. `range.mode`: Locators/Seconds. Die Antwort `track[].events[]` enthält `tempo` und `start_time`. |
| ExportMix | `{"file_type":"WAV","range":{"mode":"Seconds","start_time":7,"duration":3}}` | `file_type` ist "WAV" oder "AIFF" (nicht "Wave File"). Das Ziel ist fest: `<Projekt>/MixDown/audiopreview.wav`; existiert die Datei schon, nummeriert Cubase weiter (`audiopreview-01.wav` usw.), die Antwort enthält `file_path` und `file_length`. Ein `file_path` in der Anfrage wird ignoriert. |

Geprüfte Schleife: Audiospur mit Sinus-Clip bei 8 s anlegen → ExportMix 7–10 s → die Analyse zeigt Signal nur in 8–9 s (RMS 0,17).

## Interne Projekt-API (live per `debug_inspect` erschlossen, Plugin v0.3.0)

**Zugang:** Der `initialize`-Kontext des Plugins ist ein `Steinberg::InterfaceProvider`. Per QI auf `EEC89683-80DB-4336-9177-273E138A763B` liefert er
`IHostClasses` (`UPluginContext`). Dessen einzige Methode (Slot 3) ist `tresult createInstance(const TUID cid, FUnknown** obj)` und schlägt in einer
globalen Hash-Tabelle 253 Host-Klassen nach (Liste: `docs/re/hostclasses_named.txt`). **Die Klassen-IDs sind die Interface-IIDs**, d. h. createInstance(IProjectEdit::iid)
liefert ein `PProjectEdit`.

Wichtige Host-Klassen (cid = IID):
| cid | Klasse | Schnittstellen |
|---|---|---|
| `3D7C2813-8ABF-4AAE-A23A-11BF37214C36` | MProject | IProjectInformation; Primär-Slot 5 → aktives Projekt (`MRoot`, IProject4 an +152, IProjectObject2 an +40) |
| `3F322518-90F4-462A-B9E9-535C454C265E` / `7199C83A-…` | PProjectEdit | IProjectEdit/2 (+16), IProjectTrackEdit (+24) |
| `127806AF-826D-4B67-BB4E-6A0748E32BC3` | MMidiPartEvent | neuer MIDI-Part (IMidiPart, IProjectObject) |
| `838CF1B8-1800-4443-8CA7-96B53B9E1238` | MMidiNote | neue Note (IMidiEvent +64, IMidiNoteEvent +152) |
| `6B73C0E8-5531-44F3-A9BB-4038949E9F95` / `21FFE452-…` | MAudioPartEvent / MAudioEvent | Audio-Part / -Event |
| `762F3F61-11D1-4115-92F9-7AC6F239460F` | GCommandManager | ICommandManager, IActionDispatcher, IActionManager2 |
| `C0227FE4-0BEB-4AF2-950C-1B813D20E779` | SelectionProvider | ISelectionProvider |
| `F60C1ECE-52B5-4461-85DB-1206491EFE72` | PProjectUtilities | IProjectUtilities |
| `D9014178-1B1A-4C99-961F-84B8035F8E09` | PTrackCreator | ITrackCreator, IProjectEditHook |

**IIDs:** liegen in Cubase als globale `FUID`-Objekte (werden beim Start befüllt) und lassen sich live lesen; die Liste ist nach Header-Namen sortiert
(`docs/re/iid_names.txt`), z. B. IProjectIterator `C89D44AF-5B7D-4DA6-AA89-C5D7869EA86B`, IProjectContext `506DDF3C-719D-4A51-838C-6843002C2BEC`,
IProjectObject `7A6F999F-…`, IProjectObject2 `744BD8D2-…`, ITrack `2FC820EB-…`, IMidiEvent `280D584E-…`, IMidiNoteEvent `EDB0D1BA-…`.

**IProjectEdit** (transaktional, Undo): 3 `setMode(int)` (Feld +0x10; Modus 2 = direkt ohne Undo), 4 `commit(…)`, 5 `insert(MEditContext*, MEvent*)`,
6 `(ctx, ctx, event)` verschieben/entfernen, 7/8 `(MEditContext*, MTrackEvent*)` Spur in MTrackList, 9 `(MRoot*, double, double, out)`,
11/12 `(MRoot*, [start,end], flag)` projektweite Bereichs-Operation über `MRoot`-Primärslot 177 (Traverse mit Visitor), 13 `addStep(IEditStep*)`.
**IMidiEvent** (an MMidiNote +64): 4/5 get/set Kanal (+0x20), 8 get Wert1 (double +0x28 → 0..127 = Tonhöhe), 9 set Wert1 `(MContext*, int, IProjectEdit*)`,
10/11 get/set Wert2 (+0xa8, Velocity). Setter mit `edit==nullptr` oder Modus 2 schreiben direkt.
**IProjectObject**: 3 `getObject("track"|"part"|…)` (Elternobjekt eines Typs), 5 `clone(mode)`, 7/8 Attribut-Getter über String-Schlüssel,
20/22/24/26 Zeit-Getter `(MContext*) → double` in vier Einheiten, 29 Elternobjekt.
**IProject**: 3/4 get/set Länge (s), 7 Samplerate, 9 Pfad, 11 Pool, 12 Marker-, 13 Tempo-, 14 Signaturspur.

### Cubase-Befehle (Key Commands) live ausführen — verifiziert
`GCommandManager` (cid `762F3F61-11D1-4115-92F9-7AC6F239460F`) ist ein App-Singleton (Creator 0x102c18b80 gibt `*0x104b585d0 + 0x18` zurück = `IActionManager2`-Subobjekt).
- `IActionManager2` Slot 7 `dispatch(const char* category, const char* name)` → 0 ausgeführt, 1 nicht ausgeführt (deaktiviert/unbekannt), 4 Fehler.
- Slot 8 `isDisabled(category, name)` → 0 = aktiviert.
- Primär-Slot 30 `findCommand(category, name)` → Command-Objekt oder null.
- Namen = englische interne Namen aus `~/Library/Preferences/Cubase 16/Key Commands.xml` (68 Kategorien, ~2250 Befehle), z. B. `Transport/Start`, `Transport/Stop`, `Transport/To Left Locator`, `Edit/Undo`, `Edit/Split at Cursor`, `Edit/Split Loop`, `Edit/Delete`, `MIDI/Quantize`.
Live getestet (2026-12-13): Transport/Start (Play leuchtet), Transport/Stop, To Left Locator → jeweils 0.
MCP-Tools ab v0.4.0: `run_command {category, name, check_only}`, `list_commands {filter, limit}`.

### Projektbaum lesen (statisch dekodiert, Live-Test ausstehend)
- **MProject ist ein Singleton** (global `0x104b352f8`). createInstance liefert eine Referenz auf das IProjectInformation-Interface (+16).
  **Achtung:** Slots 4/5 der *Primär*-Vtable sind die Destruktoren. Ein Aufruf löscht das Singleton und Cubase stürzt ab (passiert am 2026-12-13).
  Seit v0.4.1 verweigert `debug_inspect` die Primär-Slots 2/4/5 ohne `force`.
- **IProjectInformation** (an MProject +16): 3 Zähler (+0x5c), **4 `getActiveProject()` → IProject4** (MRoot +0x98), 5 zweites Projekt (+0xd0), 6/7 add/removeListener.
- **IProjectObject Slot 28 `getChildren()` → IProjectIterator** (ruft Primär-Slot 77 `newAccessor(0)` auf; das Ergebnis gehört dem Aufrufer, mit release freigeben).
- **IProjectIterator** (MAccessor +0x10): 3 `next()` → IProjectObject, 4 `isDone()`, 5 `first()`, 6 `last()`, 7 Primär 0x148, 8 `current()` → IProjectObject.
- IProjectObject 3 → Primär 0x390. Typprüfung über Primär-Slot 8 (0x40) `isTypeOf(const char*, bool)`, z. B. "MTrackEvent", "MEvent", "MRoot".
- IProject4 16 `trackOf(event)`, 19/20 add/removeListener.

## Editieren über das interne Modell (v0.5.0), live verifiziert

**Korrekturen zu den Abschnitten oben:**
- `IProjectIterator` Slot 8 ist `at(index)`, nicht „current“. Die richtige Schleife ist `first(); while ((o = next())) …`.
- `IMidiEvent` 6/7 ist die **Tonhöhe** (u16 bei +0x22; der Setter schreibt direkt, ohne Undo). 8/9 ist die **Velocity** (int, mit edit undo-fähig).
- `CreateTracks` (projectplugin) kennt als Spurtypen nur audio/folder/folderGroup. "MIDI" ist dort ein *Clip*-Typ und erzeugt Audiospuren.

**Verifizierte Rezepte** (ctx = `IProject4.slot16(event|null)`, edit = createInstance `PProjectEdit`):

| Operation | Ablauf |
|---|---|
| Spur anlegen | `IProject4.slot17("midi"/"audio"/"instrument"/"folder"/"group")` → optional `IProjectObject.slot11(rootCtx, u16name, null)` → `edit.insert(rootCtx, trk)` → `edit.commit(project, label)` |
| Spur umbenennen | `IProjectObject.slot11(ctx, const char16_t*, edit)`; lesen mit Slot 10 (UTF-16; **nur bei Spuren** gültig, bei Parts Müll) |
| MIDI-Part | createInstance `MMidiPartEvent` → `IMidiPart.slot7(null, part)` (initContent, **vor** dem Setzen der Zeiten; geht auch vor dem Insert) → setStart/setEnd (21/25, Sekunden, edit=null) → `edit.insert(trackCtx, part)` |
| Note | createInstance `MMidiNote` (liefert IMidiEvent) → slot7 pitch, slot9 velocity → IProjectObject setStart/setEnd → `edit.insert(partCtx, note)` |
| Löschen | `edit.slot6(ctx, obj)` entfernt Note/Part (Spur: ctx mit MTrackList-Container); undo-fähig |
| Zeit einfügen | `edit.slot11(project, from_s, to_s)`: alles danach rückt nach hinten (verifiziert: Part 2 s → 4 s) |
| Zeit löschen / leeren | `edit.slot12(project, flag, from_s, to_s)`: flag 1 schließt die Lücke (MDeleteTimeAction, verifiziert), flag 0 leert den Bereich (MDeleteRangeAction) |
| Undo | `run_command Edit/Undo`; jede `commit`-Transaktion ist ein Undo-Schritt |

**MCP-Tools darauf (project_api.cpp)**, musikalisch adressiert, Positionen in Takten/„bar.beat.16th.tick“, Längen in Beats, Tonhöhe als Name (C3 = 60). Tempo- und Taktartkarte kommen aus GetMusicalTrack:
`project_overview`, `get_notes`, `write_notes` (add/replace), `edit_notes`, `add_track`, `update_track`, `edit_time` (insert/delete/clear), `undo`.
Rohe Vtable-Aufrufe bleiben nur im Debug-Tool `debug_inspect`.

**Korrektur IProjectInformation (MProject):** Slot 3 = Anzahl offener Projekte, Slot 4 = `getProject(int index)` (nicht „getActiveProject()“; ohne Index kommt Müll oder null), Slot 5 = **aktives Projekt** (Feld +0xe0 → MRoot+0x98).

**Lebensdauer des Request-Callbacks (Absturz 2026-12-13 17:35):** `ProjectPluginHost` gibt das `IProjectPluginRequestCallback` erst *nach* `requestFinished` frei (Destruktor des Request-Datensatzes, 0x10189f96c ruft `release`). Der Callback braucht deshalb echte Referenzzählung mit `delete` bei 0. Vorher gehörte er einem `shared_ptr` und war beim `release` schon freigegeben → SIGSEGV. Behoben in v0.5.2.

**Status v0.5.2 (live verifiziert 2026-12-13):** Alle musikalischen Tools sind getestet:
- `project_overview`, `get_notes`
- `write_notes`: add, replace, automatischer Part, Verlängerung eines direkt anschließenden Parts
- `edit_notes`: velocity, transpose, move, length, delete
- `add_track`, `update_track`: rename, delete
- `edit_time`: insert, delete, clear. clear teilt Parts an den Bereichsgrenzen und entfernt Noten, die im Bereich beginnen.
- `undo`/`redo`

Stabilität: 138 Aufrufe in Folge ohne Fehler; ein Aufruf dauert etwa 15 ms.
