import json, sys, urllib.request
PORT = 7720
def tool(name, args, timeout=60):
    req = {"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":name,"arguments":args}}
    r = json.load(urllib.request.urlopen(urllib.request.Request(f"http://127.0.0.1:{PORT}/mcp", json.dumps(req).encode()), timeout=timeout))["result"]
    t = r["content"][0]["text"]
    try: return json.loads(t)
    except Exception: return {"raw": t}
def I(**kw): return tool("debug_inspect", kw)
def bases(h):
    d = I(action="describe", handle=h)
    return d.get("class"), sorted(set(b["name"] for b in d.get("bases", []))), d
if __name__ == "__main__":
    print(json.dumps(tool(sys.argv[1], json.loads(sys.argv[2])), indent=1)[:int(sys.argv[3]) if len(sys.argv)>3 else 4000])
