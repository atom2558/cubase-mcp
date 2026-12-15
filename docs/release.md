# Releasing

Releases are built by GitHub Actions ([.github/workflows/release.yml](../.github/workflows/release.yml)) from a
version tag. Every push to `main` runs the same build, the tests that need no Cubase and the packaging
([ci.yml](../.github/workflows/ci.yml)); the files are attached to the run as an artifact.

## Steps

1. Run the checks that need Cubase, on the Mac with Cubase and an empty scratch project open:
   `python3 tests/live_test.py` and `python3 tests/protocol_test.py http://127.0.0.1:7720/mcp`.
2. Set the version in `project(CubaseMCP VERSION x.y.z)` in `CMakeLists.txt`. It is the only place: the
   extension, the bridge, `serverInfo`, the bundle's `Info.plist`, the `.mcpb` manifest and `server.json` take it
   from there.
3. Add a section `## [x.y.z] - date` to `CHANGELOG.md`; it becomes the release notes, followed by
   [release-install.md](release-install.md).
4. Regenerate `docs/tools.md` if tools changed (see the README).
5. Commit, then tag and push:

   ```bash
   git tag -a vx.y.z -m "Cubase MCP x.y.z"
   ```

   ```bash
   git push origin main vx.y.z
   ```

The workflow checks that the tag matches the version and that the changelog has the section, builds, runs the tests,
packages (`scripts/package_release.sh`), creates the GitHub release with the files, and then lists the version in
the [MCP Registry](https://registry.modelcontextprotocol.io) (job `mcp-registry`, authenticated by the
repository's GitHub OIDC token, no secret needed).

## Release files

| File | Built by | Used by |
|---|---|---|
| `CubaseMCP-macos-arm64.zip` | `package_release.sh` | `install.sh`, manual installs |
| `install.sh` | copy of `packaging/install.sh` | `curl … | bash` (always the latest release) |
| `cubase-mcp.mcpb` | `packaging/mcpb/manifest.json.in` + bridge | Claude Desktop and other MCPB clients |
| `server.json` | `packaging/server.json.in` + the `.mcpb` checksum | MCP Registry |
| `CubaseMCP-macos-arm64.pkg` | only with a Developer ID Installer certificate | installs for all users in `/Library` |
| `SHA256SUMS` | | `install.sh` verifies the zip against it |

The asset names carry no version, so `releases/latest/download/<name>` always points at the newest release.

## Signing and notarization

Without a Developer ID the files keep the ad-hoc signature of the build. That works with `install.sh`: `curl` does
not quarantine what it downloads. A zip downloaded with a browser and unpacked by hand is quarantined, and macOS
then refuses to load the plug-in until it is notarized.

With an Apple Developer account:

1. Create the certificates **Developer ID Application** (code) and, for the `.pkg`, **Developer ID Installer**
   (Xcode → Settings → Accounts → Manage Certificates, or developer.apple.com → Certificates).
2. Export both with their private keys from Keychain Access as one `.p12` file with a password.
3. Create an App Store Connect API key for notarization (App Store Connect → Users and Access → Integrations →
   Team Keys, role Developer) and download the `.p8` file.
4. Add the repository secrets (Settings → Secrets and variables → Actions):

   | Secret | Value |
   |---|---|
   | `MACOS_CERTIFICATE_P12` | `base64 -i certs.p12` |
   | `MACOS_CERTIFICATE_PASSWORD` | the `.p12` password |
   | `NOTARY_KEY_P8` | `base64 -i AuthKey_XXXX.p8` |
   | `NOTARY_KEY_ID` | the key id |
   | `NOTARY_ISSUER` | the issuer id (UUID above the key list) |

From then on the release workflow signs the bridge and the extension with the hardened runtime, notarizes them,
staples the ticket to the extension, and builds, signs and notarizes the `.pkg`.

To sign locally instead, with the certificates in the login keychain:

```bash
xcrun notarytool store-credentials cubase-mcp-notary --key AuthKey_XXXX.p8 --key-id KEYID --issuer ISSUER
```

```bash
CODESIGN_IDENTITY="Developer ID Application: NAME (TEAMID)" INSTALLER_IDENTITY="Developer ID Installer: NAME (TEAMID)" NOTARY_PROFILE=cubase-mcp-notary scripts/package_release.sh
```

Check a signed build:

```bash
spctl --assess --type install -vv dist/CubaseMCP-macos-arm64.pkg
```

```bash
codesign --verify --deep --strict -vv build/VST3/Release/CubaseMCP.vst3
```
