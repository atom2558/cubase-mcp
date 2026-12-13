#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Protocol tests for the cubase-mcp endpoint (Streamable HTTP, JSON responses).

Runs against cubase-mcp-testhost (no Cubase needed) or the real extension:
    build/bin/Release/cubase-mcp-testhost 7799 &
    python3 tests/protocol_test.py http://127.0.0.1:7799/mcp
Only the Python standard library is used.
"""
import http.client
import json
import sys
import urllib.parse

URL = sys.argv[1] if len(sys.argv) > 1 else "http://127.0.0.1:7799/mcp"
u = urllib.parse.urlparse(URL)
failures = 0


def request(method, body=None, headers=None, path=None):
    c = http.client.HTTPConnection(u.hostname, u.port, timeout=30)
    h = {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"}
    h.update(headers or {})
    data = json.dumps(body) if isinstance(body, (dict, list)) else body
    c.request(method, path or u.path, body=data, headers=h)
    r = c.getresponse()
    raw = r.read().decode()
    try:
        payload = json.loads(raw) if raw else None
    except ValueError:
        payload = raw
    return r.status, payload


def rpc(method, params=None, id=1, **kw):
    msg = {"jsonrpc": "2.0", "id": id, "method": method}
    if params is not None:
        msg["params"] = params
    return request("POST", msg, **kw)


def check(name, cond, detail=""):
    global failures
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else f"  -> {detail}"))
    failures += 0 if cond else 1


# --- lifecycle ---------------------------------------------------------------
st, r = rpc("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "protocol_test", "version": "1"}})
check("initialize 200", st == 200, st)
res = r.get("result", {}) if isinstance(r, dict) else {}
check("initialize negotiates the asked version", res.get("protocolVersion") == "2025-06-18", res)
check("serverInfo name cubase-mcp", res.get("serverInfo", {}).get("name") == "cubase-mcp", res)
check("tools capability", "tools" in res.get("capabilities", {}), res)
check("instructions present", bool(res.get("instructions")), res)

st, r = rpc("initialize", {"protocolVersion": "1999-01-01", "capabilities": {}, "clientInfo": {"name": "t", "version": "1"}})
check("unknown version -> server offers a supported one", r["result"]["protocolVersion"] in ("2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"), r)

st, r = request("POST", {"jsonrpc": "2.0", "method": "notifications/initialized"})
check("notification -> 202 without body", st == 202 and r is None, (st, r))

st, r = rpc("ping")
check("ping", st == 200 and r.get("result") == {}, r)

# --- tools ---------------------------------------------------------------------
st, r = rpc("tools/list", headers={"MCP-Protocol-Version": "2025-06-18"})
tools = r["result"]["tools"]
names = [t["name"] for t in tools]
print("     tools:", ", ".join(names))
for want in ["project_overview", "get_notes", "write_notes", "edit_notes", "add_track", "update_track", "edit_time",
             "undo", "export_mix", "locators", "transport", "import_audio", "run_command", "list_commands"]:
    check(f"tool {want} listed", want in names, names)
check("debug tools hidden by default", "debug_inspect" not in names and "raw_request" not in names, names)
for t in tools:
    s = t.get("inputSchema", {})
    check(f"{t['name']}: object schema, description, annotations",
          s.get("type") == "object" and isinstance(s.get("properties"), dict) and t.get("description") and "readOnlyHint" in t.get("annotations", {}), t)

st, r = rpc("tools/call", {"name": "no_such_tool", "arguments": {}})
check("unknown tool -> JSON-RPC error -32602", r.get("error", {}).get("code") == -32602, r)

st, r = rpc("tools/call", {"name": "cubase_status", "arguments": {}})
res = r.get("result", {})
check("cubase_status returns structuredContent", isinstance(res.get("structuredContent"), dict) and not res.get("isError"), r)
check("cubase_status also returns text", res.get("content", [{}])[0].get("type") == "text", r)

st, r = rpc("tools/call", {"name": "get_notes", "arguments": {"track": "__no_such_track__"}})
res = r.get("result", {})
check("tool failure -> isError result (not a protocol error)", res.get("isError") is True and "error" not in r, r)

st, r = rpc("tools/call", {"name": "write_notes", "arguments": {"track": 1, "start": "x.y", "notes": []}})
check("bad arguments -> isError result", r.get("result", {}).get("isError") is True, r)

st, r = rpc("tools/call", {"name": "cubase_status", "arguments": "nope"})
check("non-object arguments -> isError", r.get("result", {}).get("isError") is True, r)

# --- JSON-RPC errors -----------------------------------------------------------
st, r = rpc("does/not/exist")
check("unknown method -> -32601", r.get("error", {}).get("code") == -32601, r)
st, r = request("POST", "{not json")
check("parse error -> 400 / -32700", st == 400 and r.get("error", {}).get("code") == -32700, (st, r))
st, r = request("POST", {"id": 1, "method": "ping"})
check("missing jsonrpc -> -32600", r.get("error", {}).get("code") == -32600, r)
st, r = request("POST", [{"jsonrpc": "2.0", "id": 1, "method": "ping"}, {"jsonrpc": "2.0", "method": "notifications/initialized"}])
check("batch: responses for requests only", st == 200 and isinstance(r, list) and len(r) == 1, (st, r))

# --- HTTP ----------------------------------------------------------------------
st, _ = request("GET")
check("GET -> 405 (no SSE stream)", st == 405, st)
st, _ = request("DELETE")
check("DELETE -> 405 (no sessions)", st == 405, st)
st, _ = rpc("ping", path="/other")
check("other path -> 404", st == 404, st)
st, _ = rpc("ping", headers={"Content-Type": "text/plain"})
check("wrong Content-Type -> 415", st == 415, st)
st, _ = rpc("ping", headers={"MCP-Protocol-Version": "1999-01-01"})
check("unsupported MCP-Protocol-Version header -> 400", st == 400, st)

# --- DNS rebinding protection --------------------------------------------------
st, _ = rpc("ping", headers={"Origin": "https://evil.example"})
check("foreign Origin -> 403", st == 403, st)
st, _ = rpc("ping", headers={"Origin": "null"})
check("Origin null -> 403", st == 403, st)
st, _ = rpc("ping", headers={"Host": f"evil.example:{u.port}"})
check("foreign Host -> 403", st == 403, st)
st, _ = rpc("ping", headers={"Origin": f"http://localhost:{u.port}"})
check("local Origin allowed", st == 200, st)

# --- chunked request body --------------------------------------------------------
c = http.client.HTTPConnection(u.hostname, u.port, timeout=10)
body = json.dumps({"jsonrpc": "2.0", "id": 7, "method": "ping"}).encode()
c.putrequest("POST", u.path)
c.putheader("Content-Type", "application/json")
c.putheader("Transfer-Encoding", "chunked")
c.endheaders()
for part in (body[:10], body[10:]):
    c.send(b"%x\r\n%s\r\n" % (len(part), part))
c.send(b"0\r\n\r\n")
resp = c.getresponse()
check("chunked request body", resp.status == 200 and json.loads(resp.read())["id"] == 7, resp.status)

print(f"\n{failures} failure(s)")
sys.exit(1 if failures else 0)
