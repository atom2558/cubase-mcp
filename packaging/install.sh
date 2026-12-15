#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Johann-Peter Hartmann
#
# Installs Cubase MCP for the current user:
#   - CubaseMCP.vst3     -> ~/Library/Audio/Plug-Ins/VST3/   (the extension Cubase loads)
#   - cubase-mcp-stdio   -> ~/Library/Application Support/cubase-mcp/bin/   (bridge for stdio clients)
#
#   curl -fsSL https://github.com/johannhartmann/cubase-mcp/releases/latest/download/install.sh | bash
#
# Options:
#   --version vX.Y.Z   install that release instead of the latest
#   --from FILE.zip    install from a downloaded CubaseMCP-macos-arm64.zip (checked against SHA256SUMS next to it,
#                      if present)
#   --uninstall        remove what this script installs
#   --rollback         go back to the version this script replaced last (again: forward); Cubase must be closed
# The version it replaces is kept in ~/Library/Application Support/cubase-mcp/previous for --rollback. While Cubase
# runs, nothing is replaced: quit Cubase first. The optional menu bar companion goes to ~/Applications.
# No admin rights, nothing outside your home folder; Cubase settings and projects are not touched.
set -euo pipefail

REPO="johannhartmann/cubase-mcp"
ASSET="CubaseMCP-macos-arm64.zip"
VST3_DIR="$HOME/Library/Audio/Plug-Ins/VST3"
SUPPORT_DIR="$HOME/Library/Application Support/cubase-mcp"
BIN_DIR="$SUPPORT_DIR/bin"
PREV_DIR="$SUPPORT_DIR/previous"
APP_DIR="$HOME/Applications"
SYSTEM_VST3="${CUBASE_MCP_SYSTEM_VST3:-/Library/Audio/Plug-Ins/VST3/CubaseMCP.vst3}" # the signed .pkg installs here
ROLLBACK=0
VERSION=""
FROM=""
UNINSTALL=0

say() { printf '%s\n' "$*"; }
die() { printf 'cubase-mcp install: %s\n' "$*" >&2; exit 1; }

while [ $# -gt 0 ]; do
    case "$1" in
        --version) VERSION="${2:-}"; shift 2 ;;
        --from) FROM="${2:-}"; shift 2 ;;
        --uninstall) UNINSTALL=1; shift ;;
        --rollback) ROLLBACK=1; shift ;;
        -h|--help)
            say "Installs Cubase MCP for the current user (no admin rights)."
            say "options: --version vX.Y.Z | --from CubaseMCP-macos-arm64.zip | --rollback | --uninstall"
            exit 0 ;;
        *) die "unknown option $1 (see --help)" ;;
    esac
done

[ "$(uname -s)" = "Darwin" ] || die "Cubase MCP runs on macOS only"
[ "$(uname -m)" = "arm64" ] || die "Cubase MCP needs a Mac with Apple silicon (arm64)"

trash() { # move to the Trash instead of deleting, so nothing is lost by accident
    local target="$1" name dest
    name="$(basename "$target")"
    dest="$HOME/.Trash/$name"
    [ -e "$dest" ] && dest="$HOME/.Trash/$name $(date +%Y%m%d-%H%M%S)"
    mv "$target" "$dest"
}

cubase_running() {
    case "${CUBASE_MCP_TEST_CUBASE_RUNNING:-}" in 1) return 0 ;; 0) return 1 ;; esac # for tests/installer_test.sh
    pgrep -qf "Cubase [0-9]+\.app/Contents/MacOS" 2>/dev/null
}

if [ "$UNINSTALL" = 1 ]; then
    [ -e "$VST3_DIR/CubaseMCP.vst3" ] && trash "$VST3_DIR/CubaseMCP.vst3" && say "Moved CubaseMCP.vst3 to the Trash."
    [ -e "$BIN_DIR/cubase-mcp-stdio" ] && trash "$BIN_DIR/cubase-mcp-stdio" && say "Moved cubase-mcp-stdio to the Trash."
    if [ -e "$APP_DIR/Cubase MCP.app" ]; then
        osascript -e 'tell application id "io.github.johannhartmann.cubase-mcp.companion" to quit' >/dev/null 2>&1 || true
        trash "$APP_DIR/Cubase MCP.app" && say "Moved Cubase MCP.app to the Trash."
    fi
    for f in CubaseMCP.vst3 cubase-mcp-stdio; do [ -e "$PREV_DIR/$f" ] && trash "$PREV_DIR/$f"; done
    rmdir "$PREV_DIR" "$BIN_DIR" 2>/dev/null || true
    say "Your settings (access.json) and comparisons stay in $SUPPORT_DIR."
    say "Cubase MCP is uninstalled. Remove it from your MCP clients too, for example: claude mcp remove cubase-mcp"
    cubase_running && say "Cubase is running: it unloads the extension at its next start."
    exit 0
fi

version_of() { /usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$1/Contents/Info.plist" 2>/dev/null || echo '?'; }

if [ "$ROLLBACK" = 1 ]; then
    cubase_running && die "Cubase is running: quit it first (the extension can only be replaced while Cubase is closed). Nothing was changed."
    [ -d "$PREV_DIR/CubaseMCP.vst3" ] || die "no previous version is kept in $PREV_DIR"
    FROM_V="$(version_of "$VST3_DIR/CubaseMCP.vst3")"; TO_V="$(version_of "$PREV_DIR/CubaseMCP.vst3")"
    SWAP="$PREV_DIR/.swap-$$"; mkdir -p "$SWAP" "$VST3_DIR" "$BIN_DIR"
    for pair in "$VST3_DIR/CubaseMCP.vst3|$PREV_DIR/CubaseMCP.vst3" "$BIN_DIR/cubase-mcp-stdio|$PREV_DIR/cubase-mcp-stdio"; do
        cur="${pair%%|*}"; prev="${pair##*|}"
        [ -e "$cur" ] && mv "$cur" "$SWAP/"
        [ -e "$prev" ] && mv "$prev" "$cur"
        [ -e "$SWAP/$(basename "$cur")" ] && mv "$SWAP/$(basename "$cur")" "$prev"
    done
    rmdir "$SWAP"
    say "Rolled back from $FROM_V to $TO_V. --rollback again goes forward to $FROM_V."
    exit 0
fi

cubase_running && die "Cubase is running: quit it first, then run the installer again (the extension is replaced only while Cubase is closed). Nothing was changed."
if [ -e "$SYSTEM_VST3" ]; then
    die "Cubase MCP is installed for all users ($SYSTEM_VST3, from the .pkg installer). Update it with the .pkg, or remove that copy first (it needs an administrator); two copies would load the same extension twice. Nothing was changed."
fi

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

if [ -n "$FROM" ]; then
    [ -f "$FROM" ] || die "$FROM not found"
    cp "$FROM" "$WORK/$ASSET"
    SUMS="$(dirname "$FROM")/SHA256SUMS"
    [ -f "$SUMS" ] && cp "$SUMS" "$WORK/SHA256SUMS"
else
    if [ -n "$VERSION" ]; then
        case "$VERSION" in v*) ;; *) VERSION="v$VERSION" ;; esac
        BASE="https://github.com/$REPO/releases/download/$VERSION"
    else
        BASE="https://github.com/$REPO/releases/latest/download"
    fi
    say "Downloading Cubase MCP ${VERSION:-(latest)} ..."
    curl -fsSL --proto '=https' -o "$WORK/$ASSET" "$BASE/$ASSET" || die "download failed: $BASE/$ASSET"
    curl -fsSL --proto '=https' -o "$WORK/SHA256SUMS" "$BASE/SHA256SUMS" || die "download failed: $BASE/SHA256SUMS"
fi

if [ -f "$WORK/SHA256SUMS" ]; then
    expected="$(awk -v f="$ASSET" '$2 == f || $2 == "*"f {print $1}' "$WORK/SHA256SUMS")"
    [ -n "$expected" ] || die "SHA256SUMS lists no $ASSET"
    actual="$(shasum -a 256 "$WORK/$ASSET" | awk '{print $1}')"
    [ "$expected" = "$actual" ] || die "checksum mismatch for $ASSET (expected $expected, got $actual)"
    say "Checksum verified."
elif [ -z "$FROM" ]; then
    die "no SHA256SUMS to verify the download"
fi

ditto -x -k "$WORK/$ASSET" "$WORK/x"
[ -d "$WORK/x/CubaseMCP.vst3" ] || die "$ASSET does not contain CubaseMCP.vst3"
[ -f "$WORK/x/cubase-mcp-stdio" ] || die "$ASSET does not contain cubase-mcp-stdio"
# A zip downloaded with a browser is quarantined; the copies installed here come from the verified archive.
xattr -dr com.apple.quarantine "$WORK/x" 2>/dev/null || true
codesign --verify --deep --strict "$WORK/x/CubaseMCP.vst3" 2>/dev/null || die "the code signature of CubaseMCP.vst3 is broken"
NEW_VERSION="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$WORK/x/CubaseMCP.vst3/Contents/Info.plist" 2>/dev/null || echo '?')"

mkdir -p "$VST3_DIR" "$BIN_DIR"
if [ -e "$VST3_DIR/CubaseMCP.vst3" ]; then
    OLD_VERSION="$(version_of "$VST3_DIR/CubaseMCP.vst3")"
    # keep the replaced version for --rollback; the one kept before goes to the Trash
    mkdir -p "$PREV_DIR"
    [ -e "$PREV_DIR/CubaseMCP.vst3" ] && trash "$PREV_DIR/CubaseMCP.vst3"
    [ -e "$PREV_DIR/cubase-mcp-stdio" ] && trash "$PREV_DIR/cubase-mcp-stdio"
    mv "$VST3_DIR/CubaseMCP.vst3" "$PREV_DIR/CubaseMCP.vst3"
    [ -e "$BIN_DIR/cubase-mcp-stdio" ] && mv "$BIN_DIR/cubase-mcp-stdio" "$PREV_DIR/cubase-mcp-stdio"
    say "Replacing CubaseMCP.vst3 ${OLD_VERSION} (kept for --rollback)."
fi
if [ -e "$VST3_DIR/FlowMCPBridge.vst3" ]; then
    say "Moving FlowMCPBridge.vst3 (versions before 0.6.0, same plug-in class) to the Trash."
    trash "$VST3_DIR/FlowMCPBridge.vst3"
fi
ditto "$WORK/x/CubaseMCP.vst3" "$VST3_DIR/CubaseMCP.vst3"
ditto "$WORK/x/cubase-mcp-stdio" "$BIN_DIR/cubase-mcp-stdio"
chmod 755 "$BIN_DIR/cubase-mcp-stdio"
if [ -d "$WORK/x/Cubase MCP.app" ]; then
    mkdir -p "$APP_DIR"
    if [ -e "$APP_DIR/Cubase MCP.app" ]; then
        osascript -e 'tell application id "io.github.johannhartmann.cubase-mcp.companion" to quit' >/dev/null 2>&1 || true
        trash "$APP_DIR/Cubase MCP.app"
    fi
    ditto "$WORK/x/Cubase MCP.app" "$APP_DIR/Cubase MCP.app"
    APP_NOTE="  Companion: $APP_DIR/Cubase MCP.app (optional menu bar app: setup, access, activity, A/B listening)"
fi

BRIDGE="$BIN_DIR/cubase-mcp-stdio"
cat <<EOF

Cubase MCP $NEW_VERSION is installed.
  Extension: $VST3_DIR/CubaseMCP.vst3
  Bridge:    $BRIDGE
${APP_NOTE:-}

Next steps
  1. $(cubase_running && echo "Restart Cubase (it is running now)." || echo "Start Cubase Pro 16.")
     The first time: open the right zone and activate "Cubase MCP" among the Project Plug-ins.
     Cubase loads it at every start from then on.
  2. Connect your MCP client to http://127.0.0.1:7720/mcp

     Claude Code:
       claude mcp add --scope user --transport http cubase-mcp http://127.0.0.1:7720/mcp

     Claude Desktop: install cubase-mcp.mcpb from the release page (double-click), or add to
     ~/Library/Application Support/Claude/claude_desktop_config.json:
       "mcpServers": { "cubase-mcp": { "command": "$BRIDGE" } }

     Other clients: Streamable HTTP at the URL above, or the bridge as a stdio command.

Uninstall: curl -fsSL https://github.com/$REPO/releases/latest/download/install.sh | bash -s -- --uninstall
EOF
