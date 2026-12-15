#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Johann-Peter Hartmann
#
# install.sh in a throwaway home folder (issue #15): install, upgrade (the old version is kept), rollback and
# forward, deferral while Cubase runs, a second copy for all users, an interrupted download and a broken archive
# (nothing changes), uninstall; after each case the versions of extension, bridge, companion and MCP bundle.
#
#   tests/installer_test.sh <dist-dir>      (after scripts/package_release.sh)
set -uo pipefail
DIST="${1:-dist}"
FAIL=0
ok() { echo "ok   $*"; }
fail() { echo "FAIL $*"; FAIL=$((FAIL + 1)); }
check() { local name="$1"; shift; if "$@" >/dev/null 2>&1; then ok "$name"; else fail "$name"; fi; }

T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
H="$T/home"
mkdir -p "$H/.Trash"
export CUBASE_MCP_TEST_CUBASE_RUNNING=0 CUBASE_MCP_SYSTEM_VST3="$T/system/CubaseMCP.vst3"
INSTALL() { HOME="$H" bash "$DIST/install.sh" "$@"; }
VST3="$H/Library/Audio/Plug-Ins/VST3/CubaseMCP.vst3"
BRIDGE="$H/Library/Application Support/cubase-mcp/bin/cubase-mcp-stdio"
APP="$H/Applications/Cubase MCP.app"
PREV="$H/Library/Application Support/cubase-mcp/previous"
ver() { /usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$1/Contents/Info.plist" 2>/dev/null; }
ditto -x -k "$DIST/CubaseMCP-macos-arm64.zip" "$T/rel"
VERSION="$(ver "$T/rel/CubaseMCP.vst3")"

versions_are() { # extension bridge [companion]
    [ "$(ver "$VST3")" = "$1" ] && [ "$("$BRIDGE" --version)" = "$2" ] && { [ -z "${3:-}" ] || [ ! -d "$T/rel/Cubase MCP.app" ] || [ "$(ver "$APP")" = "$3" ]; }
}

# a fake newer release: the same files with version 9.9.9 (re-signed ad hoc; the bridge is a script that says 9.9.9)
mkdir -p "$T/new"
ditto "$T/rel" "$T/new"
/usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString 9.9.9" "$T/new/CubaseMCP.vst3/Contents/Info.plist"
codesign --force --sign - "$T/new/CubaseMCP.vst3" >/dev/null 2>&1
printf '#!/bin/sh\necho 9.9.9\n' >"$T/new/cubase-mcp-stdio"
chmod 755 "$T/new/cubase-mcp-stdio"
if [ -d "$T/new/Cubase MCP.app" ]; then
    /usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString 9.9.9" "$T/new/Cubase MCP.app/Contents/Info.plist"
    codesign --force --sign - "$T/new/Cubase MCP.app" >/dev/null 2>&1
fi
(cd "$T/new" && ditto -c -k --norsrc --noextattr . "$T/newer.zip")

check "install $VERSION" INSTALL --from "$DIST/CubaseMCP-macos-arm64.zip"
check "versions after install: extension, bridge, companion $VERSION" versions_are "$VERSION" "$VERSION" "$VERSION"
check "the MCP bundle has the same version" bash -c "unzip -p '$DIST/cubase-mcp.mcpb' manifest.json | grep -q '\"version\": *\"$VERSION\"'"

check "upgrade to 9.9.9" INSTALL --from "$T/newer.zip"
check "versions after upgrade: 9.9.9" versions_are 9.9.9 9.9.9 9.9.9
check "the replaced $VERSION is kept for rollback" test "$(ver "$PREV/CubaseMCP.vst3")" = "$VERSION"

check "rollback" INSTALL --rollback
check "versions after rollback: $VERSION" versions_are "$VERSION" "$VERSION"
check "rollback again goes forward" INSTALL --rollback
check "versions forward again: 9.9.9" versions_are 9.9.9 9.9.9

CUBASE_MCP_TEST_CUBASE_RUNNING=1 INSTALL --from "$DIST/CubaseMCP-macos-arm64.zip" >"$T/out" 2>&1
check "while Cubase runs the installer refuses" grep -q "quit it first" "$T/out"
check "... and changes nothing" versions_are 9.9.9 9.9.9
CUBASE_MCP_TEST_CUBASE_RUNNING=1 INSTALL --rollback >"$T/out" 2>&1
check "rollback while Cubase runs refuses and changes nothing" bash -c "grep -q 'quit it first' '$T/out' && test \"\$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' '$VST3/Contents/Info.plist')\" = 9.9.9"

mkdir -p "$T/system/CubaseMCP.vst3"
INSTALL --from "$DIST/CubaseMCP-macos-arm64.zip" >"$T/out" 2>&1
check "a copy for all users (the .pkg) blocks a second per-user copy" grep -q "installed for all users" "$T/out"
check "... and changes nothing" versions_are 9.9.9 9.9.9
rm -rf "$T/system"

mkdir -p "$T/partial"
head -c 1000 "$DIST/CubaseMCP-macos-arm64.zip" >"$T/partial/CubaseMCP-macos-arm64.zip"
cp "$DIST/SHA256SUMS" "$T/partial/"
INSTALL --from "$T/partial/CubaseMCP-macos-arm64.zip" >"$T/out" 2>&1
check "an interrupted download fails the checksum" grep -q "checksum mismatch" "$T/out"
check "... and changes nothing" versions_are 9.9.9 9.9.9

mkdir -p "$T/broken" && echo x >"$T/broken/readme.txt" && (cd "$T/broken" && ditto -c -k . "$T/broken.zip")
INSTALL --from "$T/broken.zip" >"$T/out" 2>&1
check "a broken archive is refused" grep -q "does not contain" "$T/out"
check "... and changes nothing" versions_are 9.9.9 9.9.9

check "uninstall" INSTALL --uninstall
check "nothing left in place (extension, bridge, companion, kept version)" bash -c "test ! -e '$VST3' && test ! -e '$BRIDGE' && test ! -e '$APP' && test ! -e '$PREV/CubaseMCP.vst3'"

echo "$FAIL failure(s)"
exit $((FAIL > 0))
