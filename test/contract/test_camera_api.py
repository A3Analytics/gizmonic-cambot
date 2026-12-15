"""Contract checks, first slice (T-3): ping, health, the HTML page and MCP tools/list."""

from __future__ import annotations

import base64
import json
import re
from datetime import datetime

import pytest

SECRET_WORDS = re.compile(rb"token|password|api_key|ssid|\"ip\"|caption|openai|anthropic", re.I)


def test_ping(camera, validate):
    reply = camera.request("GET", "/api/v1/ping", auth=False)
    assert reply.status == 200
    assert reply.headers["content-type"].startswith("application/json")
    validate(reply.json(), "Ping")


def test_health_is_public_and_coarse(camera, validate):
    reply = camera.request("GET", "/health", auth=False)
    assert reply.status == 200
    assert reply.headers["content-type"].startswith("application/json")
    assert reply.headers.get("cache-control") == "no-store"
    body = reply.json()
    validate(body, "Health")
    assert not SECRET_WORDS.search(reply.body)
    ping = camera.request("GET", "/api/v1/ping", auth=False).json()
    assert body["id"] == ping["id"] and body["fw"] == ping["fw"]
    assert (body["status"] == "setup") == (not body["configured"])
    assert (body["status"] == "ok") == (body["configured"] and not body["problems"])


def test_api_health_needs_the_password(camera):
    reply = camera.request("GET", "/api/v1/health", auth=False)
    assert reply.status == 401
    assert reply.body == b"unauthorized\n"


def test_api_health_detail(authed, validate):
    reply = authed.request("GET", "/api/v1/health")
    assert reply.status == 200
    body = reply.json()
    validate(body, "HealthDetail")
    assert body["configured"] is True
    assert body["model"]["frames_today"] <= body["model"]["frames_cap"]
    assert not SECRET_WORDS.search(reply.body)


def test_root_page(camera):
    reply = camera.request("GET", "/", auth=False)
    assert reply.status == 200
    assert reply.headers["content-type"].startswith("text/html")
    assert len(reply.body) < 8192
    page = reply.body.decode()
    health = camera.request("GET", "/health", auth=False).json()
    assert health["id"] in page and health["fw"] in page
    assert "<script" not in page and "<img" not in page
    if health["configured"]:
        assert "app for live view" in page
    else:
        assert "set it up" in page


def test_mcp_needs_the_password(camera):
    reply = camera.request("POST", "/mcp", {"jsonrpc": "2.0", "id": 1, "method": "tools/list"}, auth=False)
    assert reply.status == 401


def test_mcp_tools_list_matches_the_spec(authed, spec, validate):
    reply = authed.request("POST", "/mcp", {"jsonrpc": "2.0", "id": 7, "method": "tools/list"})
    assert reply.status == 200
    body = reply.json()
    validate(body, "JsonRpcResponse")
    assert body["id"] == 7
    validate(body["result"], "ToolsListResult")
    tools = {tool["name"]: tool for tool in body["result"]["tools"]}
    documented = spec["x-mcp-tools"]
    assert sorted(tools) == sorted(documented)
    for name, doc in documented.items():
        want, got = doc["inputSchema"], tools[name]["inputSchema"]
        assert got.get("type") == "object", name
        assert sorted(got.get("properties", {})) == sorted(want.get("properties", {})), name
        assert sorted(got.get("required", [])) == sorted(want.get("required", [])), name


def call(authed, tool, arguments=None):
    reply = authed.request("POST", "/mcp", {"jsonrpc": "2.0", "id": 1, "method": "tools/call",
                                            "params": {"name": tool, "arguments": arguments or {}}})
    assert reply.status == 200
    return reply.json()["result"]


def test_mcp_tells_a_new_agent_how_to_look_back(authed):
    reply = authed.request("POST", "/mcp", {"jsonrpc": "2.0", "id": 1, "method": "initialize"})
    assert "inspect_window" in reply.json()["result"]["instructions"]


def test_inspect_window_returns_the_past_and_never_the_present(authed, validate):
    minutes = json.loads(call(authed, "list_recordings", {"from": "-30m", "to": "-2m"})["content"][0]["text"])
    if not minutes:
        pytest.skip("no video from 2 to 30 minutes ago")
    minute = minutes[0]["minute"][:16]
    result = call(authed, "inspect_window", {"from": minute + ":00Z"})
    validate(result, "ToolResult")
    assert not result["isError"]
    label, picture = result["content"]
    taken = datetime.fromisoformat(label["text"].split("taken at ")[1][:20].replace("Z", "+00:00"))
    asked = datetime.fromisoformat(minute + ":00+00:00")
    assert abs((taken - asked).total_seconds()) <= 60
    assert base64.b64decode(picture["data"]).startswith(b"\xff\xd8")


@pytest.mark.parametrize("arguments", [
    {}, {"from": "yesterday"}, {"from": "2001-01-01T00:00:00Z"}, {"from": "2099-01-01T00:00:00Z"},
    {"from": "-1m", "to": "-2m"}, {"from": "-2m", "to": "-1m", "count": 99},
])
def test_inspect_window_says_so_when_there_is_no_picture(authed, arguments):
    result = call(authed, "inspect_window", arguments)
    assert result["isError"]
    assert all(block["type"] == "text" for block in result["content"])


def test_recordings_carry_peak_motion(authed, validate):
    rows = authed.request("GET", "/api/v1/recordings?from=-10m&to=-0s")
    assert rows.status == 200
    rows = rows.json()
    validate(rows, "Recordings")
    if not rows:
        pytest.skip("nothing recorded in the last 10 minutes")
    # Only the first minute since a restart, if it is in there, has none.
    assert all("motion_max" in row for row in rows[1:])


def test_motion_from_the_card_matches_ram(authed, validate):
    ram = {r["minute"]: r for r in authed.request("GET", "/api/v1/recordings?from=-10m&to=-2m").json()}
    reply = authed.request("GET", "/api/v1/recordings/motion?from=-10m&to=-2m")
    assert reply.status == 200
    body = reply.json()
    validate(body["minutes"], "Recordings")
    assert body["errors"] == 0
    card = {r["minute"]: r for r in body["minutes"]}
    # The first minute since a restart is only partly in RAM.
    for minute in sorted(ram)[1:]:
        assert card[minute] == ram[minute]


@pytest.mark.parametrize("query", ["from=-2h&to=-0s", "from=-1m&to=-5m", "from=x&to=y", ""])
def test_motion_range_is_limited(authed, query):
    assert authed.request("GET", "/api/v1/recordings/motion?" + query).status == 400


def test_motion_needs_a_token(camera):
    assert camera.request("GET", "/api/v1/recordings/motion?from=-5m&to=-0s", auth=False).status == 401
