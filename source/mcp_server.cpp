// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Johann-Peter Hartmann
// MCP server: Streamable HTTP transport (JSON responses, no SSE) on 127.0.0.1, JSON-RPC 2.0 dispatch.
#include "mcp_server.h"
#include "host_bridge.h"
#include "tools.h"
#include "version.h"

#include "nlohmann/json.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>

using json = nlohmann::json;

namespace CubaseMcp {

// newest first; the first entry is offered when the client asks for a version we do not know
static const char* kProtocolVersions[] = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};
static constexpr size_t kMaxBody = 16u << 20;

static int gPort = kDefaultPort;

static bool supportedVersion (const std::string& v)
{
	return std::any_of (std::begin (kProtocolVersions), std::end (kProtocolVersions), [&] (const char* s) { return v == s; });
}

//------------------------------------------------------------------------
// JSON-RPC
//------------------------------------------------------------------------
static json rpcResult (const json& id, json result) { return {{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move (result)}}; }
static json rpcError (const json& id, int code, const std::string& msg)
{
	return {{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", msg}}}};
}

/** returns null for notifications and responses (nothing to send back) */
static json handleMessage (const json& msg)
{
	if (!msg.is_object () || msg.value ("jsonrpc", "") != "2.0")
		return rpcError (nullptr, -32600, "invalid request");
	if (!msg.contains ("method"))
		return nullptr; // a response to a server request; we send none
	const json id = msg.contains ("id") ? msg["id"] : json ();
	if (!msg["method"].is_string ())
		return rpcError (id, -32600, "invalid request");
	const std::string method = msg["method"];
	const json params = msg.contains ("params") && msg["params"].is_object () ? msg["params"] : json::object ();
	if (!msg.contains ("id"))
		return nullptr; // notification (notifications/initialized, notifications/cancelled, ...)

	if (method == "initialize")
	{
		std::string asked = params.value ("protocolVersion", "");
		auto client = params.value ("clientInfo", json::object ());
		log ("initialize from %s %s, protocol %s", client.value ("name", "?").c_str (), client.value ("version", "").c_str (), asked.c_str ());
		return rpcResult (id, {{"protocolVersion", supportedVersion (asked) ? asked : kProtocolVersions[0]},
		                       {"capabilities", {{"tools", {{"listChanged", false}}}}},
		                       {"serverInfo", {{"name", "cubase-mcp"}, {"title", "Cubase MCP"}, {"version", CUBASE_MCP_VERSION_STR}}},
		                       {"instructions", Tools::instructions ()}});
	}
	if (method == "ping")
		return rpcResult (id, json::object ());
	if (method == "tools/list")
		return rpcResult (id, {{"tools", Tools::list ()}});
	if (method == "tools/call")
	{
		if (!params.contains ("name") || !params["name"].is_string ())
			return rpcError (id, -32602, "missing tool name");
		std::string name = params["name"];
		auto r = Tools::call (name, params.value ("arguments", json::object ()));
		if (!r.known)
			return rpcError (id, -32602, "unknown tool: " + name);
		json result = {{"content", json::array ({{{"type", "text"}, {"text", r.text}}})}, {"isError", r.isError}};
		if (!r.isError)
			result["structuredContent"] = r.structured;
		return rpcResult (id, result);
	}
	return rpcError (id, -32601, "method not found: " + method);
}

//------------------------------------------------------------------------
// HTTP
//------------------------------------------------------------------------
struct HttpRequest
{
	std::string method, path;
	std::map<std::string, std::string> headers; // lower-case names
	std::string body;
	std::string header (const char* k) const
	{
		auto it = headers.find (k);
		return it == headers.end () ? std::string () : it->second;
	}
};

static bool recvMore (int fd, std::string& buf)
{
	char tmp[16384];
	ssize_t n = recv (fd, tmp, sizeof (tmp), 0);
	if (n <= 0)
		return false;
	buf.append (tmp, (size_t)n);
	return true;
}

static std::string trim (std::string s)
{
	while (!s.empty () && isspace ((unsigned char)s.back ()))
		s.pop_back ();
	size_t i = 0;
	while (i < s.size () && isspace ((unsigned char)s[i]))
		++i;
	return s.substr (i);
}

/** 0 = ok, otherwise an HTTP status to answer with */
static int readRequest (int fd, HttpRequest& req)
{
	std::string buf;
	size_t headerEnd;
	while ((headerEnd = buf.find ("\r\n\r\n")) == std::string::npos)
	{
		if (buf.size () > 64 * 1024)
			return 431;
		if (!recvMore (fd, buf))
			return -1;
	}
	std::istringstream hs (buf.substr (0, headerEnd));
	std::string line;
	std::getline (hs, line);
	std::istringstream rl (line);
	rl >> req.method >> req.path;
	while (std::getline (hs, line))
	{
		auto colon = line.find (':');
		if (colon == std::string::npos)
			continue;
		std::string key = line.substr (0, colon);
		std::transform (key.begin (), key.end (), key.begin (), [] (unsigned char c) { return (char)tolower (c); });
		req.headers[key] = trim (line.substr (colon + 1));
	}
	std::string rest = buf.substr (headerEnd + 4);
	std::string te = req.header ("transfer-encoding");
	std::transform (te.begin (), te.end (), te.begin (), [] (unsigned char c) { return (char)tolower (c); });
	if (te.find ("chunked") != std::string::npos)
	{
		size_t pos = 0;
		for (;;)
		{
			size_t eol;
			while ((eol = rest.find ("\r\n", pos)) == std::string::npos)
				if (!recvMore (fd, rest))
					return 400;
			size_t len = strtoul (rest.c_str () + pos, nullptr, 16);
			pos = eol + 2;
			if (len == 0)
				break;
			if (req.body.size () + len > kMaxBody)
				return 413;
			while (rest.size () < pos + len + 2)
				if (!recvMore (fd, rest))
					return 400;
			req.body.append (rest, pos, len);
			pos += len + 2;
		}
		return 0;
	}
	size_t contentLength = strtoul (req.header ("content-length").c_str (), nullptr, 10);
	if (contentLength > kMaxBody)
		return 413;
	while (rest.size () < contentLength)
		if (!recvMore (fd, rest))
			return 400;
	req.body = rest.substr (0, contentLength);
	return 0;
}

static const char* reason (int status)
{
	switch (status)
	{
		case 200: return "OK";
		case 202: return "Accepted";
		case 400: return "Bad Request";
		case 403: return "Forbidden";
		case 404: return "Not Found";
		case 405: return "Method Not Allowed";
		case 413: return "Payload Too Large";
		case 415: return "Unsupported Media Type";
		case 431: return "Request Header Fields Too Large";
		default: return "Error";
	}
}

static void sendResponse (int fd, int status, const std::string& contentType = {}, const std::string& body = {},
                          const std::string& extraHeaders = {})
{
	std::ostringstream os;
	os << "HTTP/1.1 " << status << " " << reason (status) << "\r\n";
	if (!contentType.empty ())
		os << "Content-Type: " << contentType << "\r\n";
	os << extraHeaders << "Cache-Control: no-store\r\nContent-Length: " << body.size () << "\r\nConnection: close\r\n\r\n" << body;
	std::string s = os.str ();
	for (size_t off = 0; off < s.size ();)
	{
		ssize_t n = send (fd, s.data () + off, s.size () - off, 0);
		if (n <= 0)
			break;
		off += (size_t)n;
	}
}

static void sendJsonError (int fd, int status, int code, const std::string& msg)
{
	sendResponse (fd, status, "application/json", rpcError (nullptr, code, msg).dump ());
}

/** host part of "host:port", "[::1]:port" or an origin URL */
static std::string hostOf (std::string s)
{
	auto scheme = s.find ("://");
	if (scheme != std::string::npos)
		s = s.substr (scheme + 3);
	s = s.substr (0, s.find ('/'));
	if (!s.empty () && s[0] == '[')
		return s.substr (0, s.find (']') + 1);
	return s.substr (0, s.find (':'));
}

static bool isLocalHost (const std::string& h) { return h == "127.0.0.1" || h == "localhost" || h == "[::1]"; }

static void handleConnection (int fd)
{
	timeval tv {30, 0};
	setsockopt (fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof (tv));
	HttpRequest req;
	int st = readRequest (fd, req);
	if (st != 0)
	{
		if (st > 0)
			sendResponse (fd, st);
		close (fd);
		return;
	}
	std::string path = req.path.substr (0, req.path.find ('?'));
	// DNS rebinding protection: only local hosts and local (or no) browser origins
	std::string origin = req.header ("origin");
	if (!isLocalHost (hostOf (req.header ("host"))) || (!origin.empty () && origin != "null" && !isLocalHost (hostOf (origin))) ||
	    origin == "null")
	{
		log ("rejected request: host '%s', origin '%s'", req.header ("host").c_str (), origin.c_str ());
		sendResponse (fd, 403, "text/plain", "forbidden");
	}
	else if (path != "/mcp")
		sendResponse (fd, 404, "text/plain", "not found; the MCP endpoint is /mcp");
	else if (req.method != "POST")
		sendResponse (fd, 405, "text/plain", "this server answers POST requests with JSON (no SSE stream, no sessions)", "Allow: POST\r\n");
	else if (!req.header ("mcp-protocol-version").empty () && !supportedVersion (req.header ("mcp-protocol-version")))
		sendJsonError (fd, 400, -32600, "unsupported MCP-Protocol-Version " + req.header ("mcp-protocol-version"));
	else if (req.header ("content-type").find ("application/json") == std::string::npos)
		sendJsonError (fd, 415, -32700, "Content-Type must be application/json");
	else
	{
		auto msg = json::parse (req.body, nullptr, false);
		if (msg.is_discarded ())
			sendJsonError (fd, 400, -32700, "parse error");
		else if (msg.is_array ()) // JSON-RPC batch (protocol versions before 2025-06-18)
		{
			json out = json::array ();
			for (auto& m : msg)
				if (auto r = handleMessage (m); !r.is_null ())
					out.push_back (r);
			if (out.empty ())
				sendResponse (fd, 202);
			else
				sendResponse (fd, 200, "application/json", out.dump ());
		}
		else if (auto r = handleMessage (msg); r.is_null ())
			sendResponse (fd, 202);
		else
			sendResponse (fd, 200, "application/json", r.dump ());
	}
	close (fd);
}

//------------------------------------------------------------------------
struct Server
{
	std::mutex m;
	int refs = 0;
	int listenFd = -1;
	std::thread thread;
	std::atomic<bool> running {false};
};

static Server& server ()
{
	static Server s;
	return s;
}

static void acceptLoop (int fd)
{
	while (server ().running)
	{
		int c = accept (fd, nullptr, nullptr);
		if (c < 0)
		{
			if (!server ().running)
				break;
			continue;
		}
		std::thread (handleConnection, c).detach ();
	}
}

void mcpServerAcquire ()
{
	auto& s = server ();
	std::lock_guard<std::mutex> lock (s.m);
	if (s.refs++ > 0)
		return;
	gPort = kDefaultPort;
	if (const char* e = getenv ("CUBASE_MCP_PORT"))
		if (int p = atoi (e); p > 0 && p < 65536)
			gPort = p;
	int fd = socket (AF_INET, SOCK_STREAM, 0);
	int one = 1;
	setsockopt (fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof (one));
	sockaddr_in addr {};
	addr.sin_family = AF_INET;
	addr.sin_port = htons ((uint16_t)gPort);
	addr.sin_addr.s_addr = htonl (INADDR_LOOPBACK); // localhost only
	if (bind (fd, (sockaddr*)&addr, sizeof (addr)) != 0 || listen (fd, 16) != 0)
	{
		log ("MCP server: cannot listen on 127.0.0.1:%d (%s)", gPort, strerror (errno));
		close (fd);
		return;
	}
	s.listenFd = fd;
	s.running = true;
	s.thread = std::thread (acceptLoop, fd);
	log ("MCP server %s listening on http://127.0.0.1:%d/mcp", CUBASE_MCP_VERSION_STR, gPort);
}

void mcpServerRelease ()
{
	auto& s = server ();
	std::lock_guard<std::mutex> lock (s.m);
	if (--s.refs > 0 || s.listenFd < 0)
		return;
	s.running = false;
	shutdown (s.listenFd, SHUT_RDWR);
	close (s.listenFd);
	s.listenFd = -1;
	if (s.thread.joinable ())
		s.thread.join ();
	log ("MCP server stopped");
}

} // namespace CubaseMcp
