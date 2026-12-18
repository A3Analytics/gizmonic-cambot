"""Contract checks for settings, model keys, time zones, the clock and nouls
(P-1, P-2, P-4, A-11).

Every check that changes the camera puts back what it found: settings are
restored field by field, a test key goes only into a key slot that was empty
and is cleared again, the clock is only ever sent the laptop's own time, and
the noul list is put back if it differs. Key values never reach an assertion
message.
"""

from __future__ import annotations

import io
import time
from pathlib import Path

import pytest
from PIL import Image, ImageChops, ImageStat

TEST_NOUL = "contract_check"
FIXTURES = Path(__file__).resolve().parents[1] / "fixtures"
TEST_KEY_VALUE = "sk-contract-check-0000WXYZ"  # not a real key; cleared again


def test_new_routes_need_a_token(camera):
    for method, path, body in [
        ("GET", "/api/v1/settings", None),
        ("POST", "/api/v1/settings", {"name": "x"}),
        ("GET", "/api/v1/timezones", None),
        ("GET", "/api/v1/keys", None),
        ("PUT", "/api/v1/keys/openai", {"key": "x"}),
        ("DELETE", "/api/v1/keys/openai", None),
        ("POST", "/api/v1/time", {"epoch_s": int(time.time())}),
        ("POST", "/api/v1/nouls", {"name": "x", "label": "x", "instructions": "x"}),
        ("GET", "/api/v1/nouls/x", None),
        ("PUT", "/api/v1/nouls/x", {"label": "x", "instructions": "x"}),
        ("DELETE", "/api/v1/nouls/x", None),
        ("POST", "/api/v1/nouls/test", {"name": "x"}),
        ("GET", "/api/v1/nouls/x/examples/a", None),
        ("PUT", "/api/v1/nouls/x/examples/a", b"\xff\xd8\xff\xd9"),
        ("DELETE", "/api/v1/nouls/x/examples/a", None),
    ]:
        reply = camera.request(method, path, body, auth=False)
        assert reply.status == 401, (method, path)
        assert reply.body == b"unauthorized\n"


# ---- Settings (P-1) ----


def test_settings_read(authed, validate):
    reply = authed.request("GET", "/api/v1/settings")
    assert reply.status == 200
    assert reply.headers.get("cache-control") == "no-store"
    body = reply.json()
    validate(body, "Settings")
    assert body["id"] == authed.request("GET", "/api/v1/ping", auth=False).json()["id"]
    # The single-purpose routes agree with it.
    assert authed.request("GET", "/api/v1/orientation").json()["orientation"] == body["orientation"]
    privacy = authed.request("GET", "/api/v1/privacy").json()
    assert privacy["face_mask"] == body["face_mask"] and privacy["face_model"] == body["face_model"]
    assert authed.request("GET", "/api/v1/indexing").json()["enabled"] == body["indexing"]["enabled"]


def _restore(authed, before):
    idx = before["indexing"]
    reply = authed.request(
        "POST",
        "/api/v1/settings",
        {
            "name": before["name"],
            "scene": before["scene"],
            "tz": before["tz"],
            "indexing": {k: idx[k] for k in ("active_s", "idle_s", "motion_min", "caption_model", "daily_cap",
                                             "keep_on") if k in idx},
        },
    )
    assert reply.status == 200


def test_keep_on_is_stored_and_reported(authed, validate):
    before = authed.request("GET", "/api/v1/settings").json()
    if "keep_on" not in before["indexing"]:
        pytest.skip("firmware without indexing.keep_on")
    flipped = not before["indexing"]["keep_on"]
    try:
        reply = authed.request("POST", "/api/v1/settings", {"indexing": {"keep_on": flipped}})
        assert reply.status == 200
        body = reply.json()
        validate(body, "Settings")
        assert body["indexing"]["keep_on"] is flipped
        # Changing it does not switch indexing or watch.
        assert body["indexing"]["enabled"] == before["indexing"]["enabled"]
        assert body["indexing"]["watch"] == before["indexing"]["watch"]
        health = authed.request("GET", "/api/v1/health").json()
        assert health["keep_on"] is flipped
        bad = authed.request("POST", "/api/v1/settings", {"indexing": {"keep_on": "yes"}})
        assert bad.status == 400 and bad.json() == {"error": "invalid", "field": "keep_on"}
    finally:
        _restore(authed, before)


def test_settings_change_and_restore(authed, validate):
    before = authed.request("GET", "/api/v1/settings").json()
    other_tz = "Europe/London" if before["tz"] != "Europe/London" else "Asia/Tokyo"
    change = {
        "name": "Contract check é",
        "scene": "Contract check.\nA bench with a pipette.",
        "tz": other_tz,
        "indexing": {"active_s": 7, "idle_s": 0, "motion_min": 25, "caption_model": "gpt-4.1-nano", "daily_cap": 123},
    }
    try:
        reply = authed.request("POST", "/api/v1/settings", change)
        assert reply.status == 200
        body = reply.json()
        validate(body, "Settings")
        assert body["name"] == change["name"] and body["scene"] == change["scene"] and body["tz"] == other_tz
        for key, value in change["indexing"].items():
            assert body["indexing"][key] == value, key
        # Untouched fields stay as they were.
        for key in ("orientation", "face_mask", "face_model"):
            assert body[key] == before[key], key
        assert body["indexing"]["enabled"] == before["indexing"]["enabled"]
        # Kept, and visible to health.
        assert authed.request("GET", "/api/v1/settings").json() == body
        health = authed.request("GET", "/api/v1/health").json()
        assert health["name"] == change["name"]
        assert health["model"]["frames_cap"] == 123
    finally:
        _restore(authed, before)
    assert authed.request("GET", "/api/v1/settings").json() == before


def test_quarter_turns_really_turn_the_picture(authed):
    """The same recorded picture, sent each way up, must match it turned here."""
    before = authed.request("GET", "/api/v1/orientation").json()["orientation"]
    stamp = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(time.time() - 5))

    def picture(orientation):
        assert authed.request("POST", "/api/v1/orientation", {"orientation": orientation}).status == 200
        reply = authed.request("GET", f"/api/v1/frame/{stamp}.jpg")
        if reply.status == 404:
            pytest.skip("nothing recorded just now")
        assert reply.status == 200
        if reply.headers.get("x-cambot-privacy") not in ("off", "clear"):
            pytest.skip("a face was masked, so the pictures may differ")
        return Image.open(io.BytesIO(reply.body)).convert("L")

    try:
        half = picture("rotate180")
        for orientation, clockwise in (("rotate90", 270), ("rotate270", 90)):
            turned, want = picture(orientation), half.rotate(-clockwise, expand=True)
            assert turned.size == want.size, orientation
            assert ImageStat.Stat(ImageChops.difference(turned, want)).mean[0] < 6, orientation
    finally:
        authed.request("POST", "/api/v1/orientation", {"orientation": before})


@pytest.mark.parametrize(
    "change, code, field",
    [
        ({"tz": "Mars/Olympus_Mons"}, "invalid", "tz"),
        ({"name": "tab\there"}, "invalid", "name"),
        ({"name": " leading"}, "invalid", "name"),
        ({"name": "x" * 32}, "invalid", "name"),
        ({"scene": "x" * 401}, "invalid", "scene"),
        ({"orientation": "rotate45"}, "invalid", "orientation"),
        ({"face_mask": "maybe"}, "invalid", "face_mask"),
        ({"indexing": {"active_s": 0}}, "invalid", "active_s"),
        ({"indexing": {"idle_s": 1.5}}, "invalid", "idle_s"),
        ({"indexing": {"daily_cap": "10"}}, "invalid", "daily_cap"),
        ({"indexing": {"caption_model": "gpt 4"}}, "invalid", "caption_model"),
        ({"indexing": {"enabled": "yes"}}, "invalid", "enabled"),
        ({"id": "cambot-0000"}, "unknown", "id"),
        ({"indexing": {"speed": 1}}, "unknown", "speed"),
        # A good field next to a bad one changes nothing.
        ({"name": "should not stick", "tz": "Nowhere/Else"}, "invalid", "tz"),
    ],
)
def test_settings_refuse_bad_values(authed, change, code, field):
    before = authed.request("GET", "/api/v1/settings").json()
    reply = authed.request("POST", "/api/v1/settings", change)
    assert reply.status == 400
    assert reply.json() == {"error": code, "field": field}
    assert authed.request("GET", "/api/v1/settings").json() == before


def test_settings_refuse_non_objects(authed):
    for body in ([], "x", 3):
        reply = authed.request("POST", "/api/v1/settings", body)
        assert reply.status == 400 and reply.json() == {"error": "body"}


def test_timezones(authed):
    reply = authed.request("GET", "/api/v1/timezones")
    assert reply.status == 200
    zones = reply.json()["zones"]
    assert zones == sorted(zones) and "UTC" in zones and "America/Los_Angeles" in zones
    assert authed.request("GET", "/api/v1/settings").json()["tz"] in zones + ["UTC"]


# ---- Keys (P-2) ----


def test_keys_are_write_only(authed, validate):
    reply = authed.request("GET", "/api/v1/keys")
    assert reply.status == 200
    assert reply.headers.get("cache-control") == "no-store"
    validate(reply.json(), "Keys")
    assert b"sk-" not in reply.body


def test_key_set_and_clear_in_an_empty_slot(authed, validate):
    keys = authed.request("GET", "/api/v1/keys").json()["keys"]
    empty = [name for name in ("anthropic", "openai", "jev") if not keys[name]["set"]]
    if not empty:
        pytest.skip("every key slot is in use; the check never overwrites a real key")
    name = empty[0]
    try:
        reply = authed.request("PUT", f"/api/v1/keys/{name}", {"key": TEST_KEY_VALUE})
        assert reply.status == 200
        validate(reply.json(), "Keys")
        assert TEST_KEY_VALUE.encode() not in reply.body
        assert reply.json()["keys"][name] == {"set": True, "last4": "WXYZ"}
        got = authed.request("GET", "/api/v1/keys")
        assert TEST_KEY_VALUE.encode() not in got.body
        assert got.json()["keys"][name] == {"set": True, "last4": "WXYZ"}
        # Settings and health never carry it either.
        for path in ("/api/v1/settings", "/api/v1/health"):
            assert b"0000WXYZ" not in authed.request("GET", path).body
        # A short key is set but shows no last four.
        reply = authed.request("PUT", f"/api/v1/keys/{name}", {"key": "short-key"})
        assert reply.json()["keys"][name] == {"set": True, "last4": None}
    finally:
        reply = authed.request("DELETE", f"/api/v1/keys/{name}")
    assert reply.status == 200
    assert reply.json()["keys"][name] == {"set": False, "last4": None}
    # The other slots did not move.
    after = authed.request("GET", "/api/v1/keys").json()["keys"]
    assert {k: v for k, v in after.items() if k != name} == {k: v for k, v in keys.items() if k != name}


def test_key_refusals_change_nothing(authed):
    before = authed.request("GET", "/api/v1/keys").json()
    for path, body, status in [
        ("/api/v1/keys/openai", {"key": "has space"}, 400),
        ("/api/v1/keys/openai", {"key": ""}, 400),
        ("/api/v1/keys/openai", {"value": "x"}, 400),
        ("/api/v1/keys/openai", {"key": "x", "extra": 1}, 400),
        ("/api/v1/keys/github", {"key": "abc"}, 404),
    ]:
        reply = authed.request("PUT", path, body)
        assert reply.status == status, (path, status)
    assert authed.request("DELETE", "/api/v1/keys/github").status == 404
    assert authed.request("GET", "/api/v1/keys").json() == before


# ---- Clock (P-4, A-11) ----


def test_health_reports_the_clock_source(camera, authed):
    for reply in (camera.request("GET", "/health", auth=False), authed.request("GET", "/api/v1/health")):
        body = reply.json()
        assert body["time_source"] in ("ntp", "http", "companion", "none")
        assert body["time_synced"] == (body["time_source"] != "none")
        assert ("time_not_synced" in body["problems"]) == (not body["time_synced"])


def test_time_from_the_laptop(authed, validate):
    """Sends the laptop's own clock, so an applied change can only fix the camera."""
    before = authed.request("GET", "/health", auth=False).json()["time_source"]
    now = time.time()
    reply = authed.request("POST", "/api/v1/time", {"epoch_s": int(now), "ms": int(now * 1000) % 1000})
    assert reply.status == 200
    assert reply.headers.get("cache-control") == "no-store"
    body = reply.json()
    validate(body, "TimeResult")
    if before == "none":
        assert body["result"] == "applied" and body["source"] == "companion"
    elif before == "ntp" and abs(body["offset_ms"]) <= 60000:
        assert body["result"] == "ntp" and not body["applied"] and body["source"] == "ntp"
    elif before in ("http", "companion") and abs(body["offset_ms"]) <= 1000:
        assert body["result"] == "close" and not body["applied"]
    else:
        assert body["applied"]
    assert body["applied"] == (body["result"] == "applied")
    after = authed.request("GET", "/health", auth=False).json()
    assert after["time_synced"]


@pytest.mark.parametrize(
    "body, error",
    [
        ({}, "body"),
        ({"epoch_s": "1797273005"}, "body"),
        ({"epoch_s": 1797273005.5}, "body"),
        ({"epoch_s": 1797273005, "ms": 1000}, "body"),
        ({"epoch_s": 1797273005, "ms": -1}, "body"),
        ([1797273005], "body"),
        ({"epoch_s": 0}, "time"),
        ({"epoch_s": 1700000000}, "time"),  # 2023: before the floor
        ({"epoch_s": 4102444800}, "time"),  # 2100
    ],
)
def test_time_refuses_bad_bodies(authed, body, error):
    reply = authed.request("POST", "/api/v1/time", body)
    assert reply.status == 400
    assert reply.json() == {"error": error}


# ---- Nouls (P-1) ----


def _noul(**extra):
    noul = {
        "name": TEST_NOUL,
        "label": "Contract check",
        "instructions": "Is there a pipette tip in view?",
        "examples": [],
    }
    noul.update(extra)
    return noul


@pytest.fixture
def nouls_kept(authed):
    """Puts the noul list back the way it was, whatever the test did."""
    before = authed.request("GET", "/api/v1/nouls").json()
    if any(n.get("name") == TEST_NOUL for n in before):
        pytest.skip(f"a noul named {TEST_NOUL} already exists; remove it first")
    yield before
    after = authed.request("GET", "/api/v1/nouls").json()
    if after != before:
        reply = authed.request("PUT", "/api/v1/nouls", before)
        assert reply.status == 200
    assert authed.request("GET", "/api/v1/nouls").json() == before


def test_noul_add_edit_delete(authed, validate, nouls_kept):
    if len(nouls_kept) >= 8:
        pytest.skip("8 nouls stored; no room for a test noul")
    reply = authed.request("POST", "/api/v1/nouls", _noul(box={"enabled": True, "instructions": "Box the tip."}))
    assert reply.status == 201
    made = reply.json()
    validate(made, "Noul")
    assert made["name"] == TEST_NOUL and made["box"]["color"] == "#16a34a"
    assert authed.request("GET", f"/api/v1/nouls/{TEST_NOUL}").json() == made
    listed = authed.request("GET", "/api/v1/nouls").json()
    assert [n["name"] for n in listed] == [n["name"] for n in nouls_kept] + [TEST_NOUL]

    assert authed.request("POST", "/api/v1/nouls", _noul()).json() == {"error": "exists"}

    reply = authed.request("PUT", f"/api/v1/nouls/{TEST_NOUL}", {"label": "Edited", "instructions": "Still a tip?"})
    assert reply.status == 200
    edited = reply.json()
    assert edited["label"] == "Edited" and edited["name"] == TEST_NOUL and "box" not in edited
    assert authed.request("PUT", f"/api/v1/nouls/{TEST_NOUL}", _noul(name="other")).status == 400
    assert authed.request("PUT", f"/api/v1/nouls/{TEST_NOUL}", {"label": "", "instructions": "x"}).status == 400
    assert authed.request("GET", f"/api/v1/nouls/{TEST_NOUL}").json() == edited

    reply = authed.request("DELETE", f"/api/v1/nouls/{TEST_NOUL}")
    assert reply.status == 204
    assert authed.request("GET", f"/api/v1/nouls/{TEST_NOUL}").status == 404
    assert authed.request("DELETE", f"/api/v1/nouls/{TEST_NOUL}").status == 404
    assert authed.request("PUT", f"/api/v1/nouls/{TEST_NOUL}", _noul()).status == 404


@pytest.mark.parametrize(
    "noul",
    [
        _noul(name="test"),
        _noul(name="has space"),
        _noul(label=""),
        _noul(instructions="x" * 240),
        _noul(examples=[{"id": "a", "polarity": "maybe"}]),
        _noul(box={"enabled": True}),
        _noul(alert={"url": "http://hooks.example.com/x"}),
    ],
)
def test_noul_add_refuses_bad_nouls(authed, nouls_kept, noul):
    reply = authed.request("POST", "/api/v1/nouls", noul)
    assert reply.status == 400
    assert reply.json()["error"] == "noul"


def test_noul_test_on_the_live_frame(authed, validate, nouls_kept):
    """At most one JEV call; skips its check when no JEV key is set."""
    assert authed.request("POST", "/api/v1/nouls/test", {"name": "no_such_noul"}).status == 404
    assert authed.request("POST", "/api/v1/nouls/test", {}).status == 400
    assert authed.request("POST", "/api/v1/nouls/test", {"name": "x", "noul": _noul()}).status == 400
    reply = authed.request("POST", "/api/v1/nouls/test", {"noul": _noul(label="")})
    assert reply.status == 400 and reply.json()["error"] == "noul"
    reply = authed.request("POST", "/api/v1/nouls/test", {"noul": _noul()})
    if reply.status == 409:
        assert reply.json() == {"error": "no_key", "key": "jev"}
        return
    assert reply.status in (200, 502, 503, 504), reply.status
    if reply.status == 200:
        body = reply.json()
        validate(body, "NoulTestResult")
        assert body["name"] == TEST_NOUL
        assert body["yes"] == (body["score"] >= 0.5)


def test_noul_examples_store_list_read_and_delete(authed, validate, nouls_kept):
    """What the companion's example pictures rely on (A-10). The test noul and
    its pictures are deleted again; the pictures show no people."""
    if len(nouls_kept) >= 8:
        pytest.skip("8 nouls stored; no room for a test noul")
    assert authed.request("POST", "/api/v1/nouls", _noul()).status == 201
    where = f"/api/v1/nouls/{TEST_NOUL}/examples"
    yes = (FIXTURES / "pipette_tip_yes.jpg").read_bytes()
    no = (FIXTURES / "pipette_tip_no.jpg").read_bytes()
    try:
        assert authed.request("PUT", f"{where}/yes-1", yes, content_type="image/jpeg").status == 200
        assert authed.request("PUT", f"{where}/no-1", no, content_type="image/jpeg").status == 200

        # Stored masked, read back as a JPEG of about the same picture.
        got = authed.request("GET", f"{where}/yes-1")
        assert got.status == 200 and got.headers["content-type"].startswith("image/jpeg")
        assert got.body[:2] == b"\xff\xd8"
        assert Image.open(io.BytesIO(got.body)).size == Image.open(io.BytesIO(yes)).size
        assert authed.request("GET", f"{where}/missing").status == 404

        # Listed in the noul, which is what the indexer and the test read.
        examples = [{"id": "yes-1", "polarity": "yes"}, {"id": "no-1", "polarity": "no"}]
        reply = authed.request("PUT", f"/api/v1/nouls/{TEST_NOUL}", _noul(examples=examples))
        assert reply.status == 200
        validate(reply.json(), "Noul")
        assert reply.json()["examples"] == examples
        five = [{"id": f"e{i}", "polarity": "yes"} for i in range(5)]
        assert authed.request("PUT", f"/api/v1/nouls/{TEST_NOUL}", _noul(examples=five)).status == 400

        # Refused: not a JPEG, over 80 KB, a bad id.
        assert authed.request("PUT", f"{where}/png", b"\x89PNG\r\n\x1a\n" + b"0" * 64,
                              content_type="image/png").status == 400
        big = b"\xff\xd8" + b"\0" * (80 * 1024)
        assert authed.request("PUT", f"{where}/big", big, content_type="image/jpeg").status == 400
        assert authed.request("PUT", f"{where}/has.dot", yes, content_type="image/jpeg").status == 400

        # One example deleted; the noul's list stays as it was until it is saved.
        assert authed.request("DELETE", f"{where}/no-1").status == 204
        assert authed.request("GET", f"{where}/no-1").status == 404
        reply = authed.request("DELETE", f"{where}/no-1")
        assert reply.status == 404 and reply.json() == {"error": "example"}
        assert authed.request("GET", f"/api/v1/nouls/{TEST_NOUL}").json()["examples"] == examples
    finally:
        authed.request("DELETE", f"/api/v1/nouls/{TEST_NOUL}")
    # Deleting the noul deletes its pictures.
    assert authed.request("GET", f"{where}/yes-1").status == 404
