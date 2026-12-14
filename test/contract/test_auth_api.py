"""Contract checks for login and API tokens (P-3, X-1 to X-4).

The rate-limit check makes the camera refuse logins for about one second, then
logs in with the right password (which clears the count), so it never leaves
the user locked out. It needs CAMBOT_PASSWORD and skips without it.
"""

from __future__ import annotations

import time

WRONG = "wrong-password-for-contract-check"


def test_tokens_need_a_token(camera):
    assert camera.request("GET", "/api/v1/tokens", auth=False).status == 401
    assert camera.request("DELETE", "/api/v1/tokens/1", auth=False).status == 401
    reply = camera.with_token("cbt_" + "0" * 32).request("GET", "/api/v1/tokens")
    assert reply.status == 401 and reply.body == b"unauthorized\n"


def test_token_list(authed, validate):
    reply = authed.request("GET", "/api/v1/tokens")
    assert reply.status == 200
    assert reply.headers.get("cache-control") == "no-store"
    body = reply.json()
    validate(body, "TokenList")
    assert b"cbt_" not in reply.body  # names and times only, never values
    assert sum(t["current"] for t in body["tokens"]) == 1


def test_setup_needs_a_code_or_boot(camera):
    # An invalid password too, so nothing could change even if BOOT was pressed.
    reply = camera.request("POST", "/api/v1/setup", {"password": "x"}, auth=False)
    assert reply.status in (403, 400)
    assert reply.json()["error"] == ("boot" if reply.status == 403 else "password")
    configured = camera.request("GET", "/api/v1/ping", auth=False).json()["configured"]
    reply = camera.request("POST", "/api/v1/setup", {"code": "AAAAAAAAAAAA", "password": "x"}, auth=False)
    if configured:
        # Only a BOOT press may replace a saved password.
        assert reply.status == 409 and reply.json() == {"error": "configured"}
    else:
        assert reply.status == 403 and reply.json() == {"error": "code"}


def test_login_rejects_a_bad_name(camera):
    reply = camera.request("POST", "/api/v1/tokens", {"password": WRONG, "name": 'bad"name'}, auth=False)
    assert reply.status == 400 and reply.json() == {"error": "name"}


def _rate_limit_then_wait(camera) -> None:
    """Wrong passwords until the camera answers 429, then wait it out."""
    statuses = []
    for _ in range(7):
        reply = camera.request("POST", "/api/v1/tokens", {"password": WRONG, "name": "contract"}, auth=False)
        statuses.append(reply.status)
        if reply.status == 429:
            break
        assert reply.status == 401 and reply.json() == {"error": "password"}
    assert statuses[-1] == 429, statuses
    body = reply.json()
    assert body["error"] == "rate_limited" and 1 <= body["retry_after"] <= 60
    assert reply.headers["retry-after"] == str(body["retry_after"])
    assert body["retry_after"] <= 2, "an earlier run left failures; the lockout should still be short"
    time.sleep(body["retry_after"] + 0.2)


def test_rate_limit_and_token_lifecycle(camera, password, validate):
    # Only tokens open protected routes: the admin password is not a Bearer value.
    as_bearer = camera.with_token(password.value)
    assert as_bearer.request("GET", "/api/v1/health").status == 401
    assert as_bearer.request("POST", "/mcp", {"jsonrpc": "2.0", "id": 1, "method": "tools/list"}).status == 401
    _rate_limit_then_wait(camera)
    # The right password still works after the wait, and clears the count.
    reply = camera.request("POST", "/api/v1/tokens", {"password": password.value, "name": "contract check"},
                           auth=False)
    assert reply.status == 201
    assert reply.headers.get("cache-control") == "no-store"
    made = reply.json()
    validate(made, "NewToken")
    assert made["name"] == "contract check"
    fresh = camera.with_token(made["token"])

    listed = fresh.request("GET", "/api/v1/tokens").json()
    mine = [t for t in listed["tokens"] if t["current"]]
    assert [t["id"] for t in mine] == [made["id"]]
    assert fresh.request("GET", "/api/v1/health").status == 200
    mcp = fresh.request("POST", "/mcp", {"jsonrpc": "2.0", "id": 1, "method": "tools/list"})
    assert mcp.status == 200

    assert fresh.request("DELETE", f"/api/v1/tokens/{made['id']}").status == 204
    assert fresh.request("GET", "/api/v1/health").status == 401
    assert camera.request("GET", "/api/v1/tokens", auth=False).status == 401
    # Revoked tokens are gone from the list (checked with the suite's own token, if any).
    if camera._token:
        ids = [t["id"] for t in camera.request("GET", "/api/v1/tokens").json()["tokens"]]
        assert made["id"] not in ids
        assert camera.request("DELETE", f"/api/v1/tokens/{made['id']}").status == 404
