# cubase-mcp

Ein MCP-Server, der **in Cubase Pro 16 (macOS, Apple Silicon)** läuft und das offene Projekt live bearbeitet:
Spuren, MIDI-Parts und Noten lesen, schreiben und ändern, Abschnitte einfügen oder herausschneiden,
einen Bereich als Audiodatei exportieren und abhören. Der Arbeitsablauf ist
*Bereich editieren → abhören → ändern*. Jede Änderung ist genau ein benannter Undo-Schritt in Cubase.

Der Server ist ein VST3-Plug-in, das Cubase als **Erweiterung** (Project-Plug-in) lädt. Er benutzt
Cubases interne Projekt- und Edit-Schnittstellen, die per Reverse Engineering erschlossen wurden
(siehe [docs/cubase16-schnittstellen.md](docs/cubase16-schnittstellen.md)). Das ist keine
offizielle Steinberg-API: Mit jedem Cubase-Update können sich Vtable-Slots verschieben.
Getestet ist Cubase Pro 16.0.5.

## Tools

| Tool | Zweck |
|---|---|
| `project_overview` | Tempo- und Taktartkarte, alle Spuren (id, Name, Typ, Ordner) mit ihren Parts und deren Positionen |
| `get_notes` | Noten einer Spur, optional in einem Bereich: Tonhöhe (Zahl + Name, C3 = 60), Position, Start und Länge in Beats, Velocity, Kanal |
| `write_notes` | Noten schreiben. `mode: "replace"` schreibt einen Abschnitt neu. Fehlt ein Part, wird er über ganze Takte angelegt; ein direkt anschließender Part wird verlängert |
| `edit_notes` | Tonhöhe, Transposition, Velocity, Verschiebung oder Länge ändern; Noten löschen |
| `add_track` / `update_track` | Spur anlegen (midi, instrument, audio, folder, group), umbenennen, löschen |
| `edit_time` | Über alle Spuren: Zeit einfügen, herausschneiden (Lücke schließen), Bereich leeren |
| `undo` | Schritte rückgängig machen oder wiederholen |
| `export_mix` | Bereich als WAV/AIFF rendern, zum Abhören |
| `locators`, `transport` | Locatoren lesen und setzen, Wiedergabe steuern |
| `create_tracks` | Audiospuren mit WAV-Dateien an Positionen anlegen |
| `get_musical_track` | Tempo-, Taktart-, Tonart- und Akkord-Events lesen |
| `run_command`, `list_commands` | Beliebige Cubase-Befehle aus dem Tastaturbefehle-Katalog ausführen |
| `debug_inspect`, `raw_request` | Werkzeuge fürs Reverse Engineering |

Positionen werden als Taktnummer (`9`, `9.5`), als `"bar.beat.sixteenth.tick"` (`"5.3.1.0"`) oder in Sekunden
(`"12.5s"`) angegeben, Längen in Beats (1 = Viertel), Tonhöhen als `60` oder `"C3"`.

## Bauen

Voraussetzungen: CMake ≥ 3.25, Ninja, Xcode Command Line Tools.

```bash
git clone --recurse-submodules https://github.com/johannhartmann/cubase-mcp.git
```

```bash
cd cubase-mcp
```

```bash
XCODE_VERSION=16.0 cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DXCODE_VERSION=16.0
```

```bash
cmake --build build --target FlowMCPBridge
```

Ohne vollständiges Xcode findet das VST3-SDK keine Xcode-Version. Deshalb steht `XCODE_VERSION`
sowohl als Umgebungsvariable als auch als CMake-Variable da.

## Installieren

```bash
cp -R build/VST3/Release/FlowMCPBridge.vst3 ~/Library/Audio/Plug-Ins/VST3/
```

In Cubase das Plug-in einmalig als Erweiterung aktivieren. Danach lädt Cubase es bei jedem Start.
Der Server lauscht auf `http://127.0.0.1:7720/mcp`; der Port lässt sich mit `CUBASE_MCP_PORT` ändern.

In Claude Code eintragen:

```bash
claude mcp add --scope user --transport http cubase-mcp http://127.0.0.1:7720/mcp
```

Das Log steht unter `~/Library/Logs/CubaseMCP.log`.

## Aufbau

- `source/plugin.cpp`: VST3-/Project-Plug-in-Einstieg; startet den MCP-Server
- `source/mcp_server.cpp`: MCP über HTTP (JSON-RPC), Tool-Definitionen
- `source/project_api.cpp`: musikalische API auf Cubases internem Projektmodell (Tracks, Parts, Noten, Edit-Transaktionen, Tempo- und Taktartkarte)
- `source/host_bridge.cpp`: JSON-Requests an Cubases `projectplugin.bundle` (Export, Locatoren, Transport, …)
- `source/introspect.cpp`: geschützte Live-Inspektion von Host-Objekten (`debug_inspect`), Cubase-Befehle
- `docs/`: Reverse-Engineering-Notizen und Hilfsskripte (radare2/Python)
