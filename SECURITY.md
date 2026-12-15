# Security

cubase-mcp runs inside Cubase and accepts requests on `127.0.0.1:7720` only. It rejects requests with a
non-local `Host` or `Origin` header, so web pages cannot reach it. It has no authentication: every program on the
Mac can edit the open project, as with other local MCP servers. What each client may do is set in
`access.json` (README, section Security), which no tool can write. Events tell every client that is not paused what
the user and other clients did in the open project (track names, change sets, client names). The debug tools that can call arbitrary code are off
unless enabled ([docs/architecture.md](docs/architecture.md#security)).

Please report vulnerabilities privately through
[GitHub's security advisories](https://github.com/johannhartmann/cubase-mcp/security/advisories/new), not in a public
issue. If that form is not available, open an issue that asks for a private contact, without details.
