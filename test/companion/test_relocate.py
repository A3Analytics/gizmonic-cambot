"""Finding a saved camera again after its IP address changes.

zeroconf and the camera ping are faked; the end-to-end test uses the fake
camera from test_companion.py on 127.0.0.1.
"""

from __future__ import annotations

import json
import socket
import sys
import time
import types

import pytest

from cambot import camera, discovery
from cambot import relocate
from cambot.relocate import Relocator
from cambot.store import Camera, CameraStore, host_is_address, normalize_host

from test_companion import JPEG, PASSWORD, TOKEN, FakeCamera, call, companion, fake_camera  # noqa: F401


relocate_find_on_network = relocate.find_on_network  # conftest stubs it out


# ---- a fake zeroconf module ------------------------------------------------

class FakeInfo:
    def __init__(self, name, addresses, props, port=80):
        self.name = name
        self.port = port
        self.properties = {k.encode(): v.encode() for k, v in props.items()}
        self._addresses = addresses

    def parsed_addresses(self):
        return list(self._addresses)


def fake_zeroconf(monkeypatch, services: dict[str, FakeInfo]):
    """Install a zeroconf stand-in that knows `services` (full name -> info)."""
    calls = {"resolve": [], "browse": 0}

    class Zeroconf:
        def get_service_info(self, type_, name, timeout=0):
            calls["resolve"].append(name)
            return services.get(name)

        def close(self):
            pass

    class ServiceBrowser:
        def __init__(self, zc, type_, listener):
            calls["browse"] += 1
            for name in services:
                listener.add_service(zc, type_, name)

    module = types.ModuleType("zeroconf")
    module.Zeroconf = Zeroconf
    module.ServiceBrowser = ServiceBrowser
    monkeypatch.setitem(sys.modules, "zeroconf", module)
    return calls


def no_zeroconf(monkeypatch):
    monkeypatch.setitem(sys.modules, "zeroconf", None)  # import raises ImportError


def instance(camera_id):
    return f"{camera_id}.{discovery.SERVICE}"


# ---- choosing an address ---------------------------------------------------

@pytest.mark.parametrize("addresses,expected", [
    (["fe80::1", "192.168.1.50"], "192.168.1.50"),
    (["2001:db8::7", "192.168.1.50"], "192.168.1.50"),
    (["169.254.3.4", "10.0.0.9"], "10.0.0.9"),
    (["169.254.3.4"], "169.254.3.4"),
    (["fe80::1%en0", "2001:db8::7"], "[2001:db8::7]"),
    (["fe80::1"], None),
    (["fe80::1%en0"], None),
    (["0.0.0.0", "not-an-ip"], None),
    ([], None),
])
def test_pick_address(addresses, expected):
    assert discovery.pick_address(addresses) == expected


@pytest.mark.parametrize("raw,expected", [
    ("2001:db8::7", "[2001:db8::7]"),
    ("[2001:db8::7]", "[2001:db8::7]"),
    ("[2001:db8::7]:8080", "[2001:db8::7]:8080"),
])
def test_normalize_host_ipv6(raw, expected):
    assert normalize_host(raw) == expected


@pytest.mark.parametrize("raw", ["fe80::1", "fe80::1%en0", "[fe80::1]", "[10.0.0.5]", "[x]", "[2001:db8::7]x"])
def test_normalize_host_rejects_unusable_ipv6(raw):
    with pytest.raises(ValueError):
        normalize_host(raw)


def test_host_is_address():
    assert host_is_address("10.0.0.5") and host_is_address("10.0.0.5:8080")
    assert host_is_address("[2001:db8::7]:80")
    assert not host_is_address("cambot-ab12.local")


# ---- discovery -------------------------------------------------------------

def test_browse_skips_link_local_ipv6(monkeypatch):
    fake_zeroconf(monkeypatch, {
        instance("cambot-ab12"): FakeInfo(instance("cambot-ab12"), ["fe80::1", "192.168.1.50"],
                                          {"id": "cambot-ab12", "fw": "1.2", "configured": "1"}),
        instance("cambot-cd34"): FakeInfo(instance("cambot-cd34"), ["fe80::2"], {"id": "cambot-cd34"}),
    })
    found = discovery.browse(seconds=0)
    assert found == [{"name": "cambot-ab12", "host": "192.168.1.50", "id": "cambot-ab12",
                      "fw": "1.2", "configured": True}]


def test_find_resolves_instance_by_name(monkeypatch):
    calls = fake_zeroconf(monkeypatch, {
        instance("cambot-ab12"): FakeInfo(instance("cambot-ab12"), ["192.168.1.77"], {"id": "cambot-ab12"}),
    })
    assert discovery.find("cambot-ab12", timeout=0) == "192.168.1.77"
    assert calls["browse"] == 0


def test_find_falls_back_to_browsing_by_txt_id(monkeypatch):
    calls = fake_zeroconf(monkeypatch, {
        "renamed._cambot._tcp.local.": FakeInfo("renamed._cambot._tcp.local.", ["192.168.1.78"],
                                                {"id": "cambot-ab12"}, port=8080),
        instance("cambot-zz99"): FakeInfo(instance("cambot-zz99"), ["192.168.1.79"], {"id": "cambot-zz99"}),
    })
    assert discovery.find("cambot-ab12", timeout=0) == "192.168.1.78:8080"
    assert calls["browse"] == 1


def test_find_ignores_instance_with_other_id(monkeypatch):
    fake_zeroconf(monkeypatch, {
        instance("cambot-ab12"): FakeInfo(instance("cambot-ab12"), ["192.168.1.77"], {"id": "cambot-other"}),
    })
    monkeypatch.setattr(socket, "getaddrinfo", lambda *a, **k: (_ for _ in ()).throw(socket.gaierror()))
    assert discovery.find("cambot-ab12", timeout=0) is None


def test_find_without_zeroconf_uses_system_resolver(monkeypatch):
    no_zeroconf(monkeypatch)
    asked = []

    def getaddrinfo(name, port, *args, **kwargs):
        asked.append(name)
        return [(socket.AF_INET6, socket.SOCK_STREAM, 6, "", ("fe80::1", 80, 0, 4)),
                (socket.AF_INET, socket.SOCK_STREAM, 6, "", ("192.168.1.80", 80))]

    monkeypatch.setattr(socket, "getaddrinfo", getaddrinfo)
    assert not discovery.available()
    assert discovery.find("cambot-ab12", "cambot-ab12.local") == "192.168.1.80"
    assert asked == ["cambot-ab12.local"]


def test_find_without_zeroconf_not_found(monkeypatch):
    no_zeroconf(monkeypatch)

    def getaddrinfo(*args, **kwargs):
        raise socket.gaierror("nope")

    monkeypatch.setattr(socket, "getaddrinfo", getaddrinfo)
    assert discovery.find("cambot-ab12") is None


# ---- store -----------------------------------------------------------------

def test_old_records_get_an_mdns_name(tmp_path):
    store = CameraStore(tmp_path)
    store.root.mkdir(parents=True, exist_ok=True)
    store.cameras_path.write_text(json.dumps({"cameras": [
        {"id": "cambot-ab12", "host": "10.0.0.5", "name": "Bench", "added": "t"}]}))
    assert store.get("cambot-ab12").mdns == "cambot-ab12.local"


def test_update_host_only_from_expected_host(tmp_path):
    store = CameraStore(tmp_path)
    store.save(Camera("cambot-ab12", "10.0.0.5", "Bench", "t", "cambot-ab12.local"), "secret")
    assert not store.update_host("cambot-ab12", "10.0.0.99", "10.0.0.6")
    assert store.update_host("cambot-ab12", "10.0.0.5", "10.0.0.6")
    assert store.get("cambot-ab12").host == "10.0.0.6"
    assert store.get("cambot-ab12").mdns == "cambot-ab12.local"
    assert store.token("cambot-ab12") == "secret"
    assert not store.update_host("missing", "10.0.0.5", "10.0.0.6")


# ---- relocator -------------------------------------------------------------

def saved(tmp_path, host="10.0.0.5"):
    store = CameraStore(tmp_path)
    store.save(Camera("cambot-ab12", host, "Bench", "t", "cambot-ab12.local"), "secret")
    return store


def test_relocate_moves_camera(tmp_path):
    store = saved(tmp_path)
    asked = []

    def find(camera_id, mdns):
        asked.append((camera_id, mdns))
        return "10.0.0.6"

    r = Relocator(store, find=find, ping=lambda host: {"id": "cambot-ab12"})
    assert r.relocate("cambot-ab12") == "10.0.0.6"
    assert asked == [("cambot-ab12", "cambot-ab12.local")]
    assert store.get("cambot-ab12").host == "10.0.0.6"


@pytest.mark.parametrize("found,ping_id", [
    (None, "cambot-ab12"),           # not found on the network
    ("10.0.0.5", "cambot-ab12"),     # same address as saved
    ("10.0.0.6", "cambot-other"),    # something else answers there
    ("http://10.0.0.6/x", "cambot-ab12"),  # not a host
])
def test_relocate_leaves_camera(tmp_path, found, ping_id):
    store = saved(tmp_path)
    r = Relocator(store, find=lambda *a: found, ping=lambda host: {"id": ping_id})
    assert r.relocate("cambot-ab12") is None
    assert store.get("cambot-ab12").host == "10.0.0.5"


def test_relocate_needs_camera_to_answer(tmp_path):
    store = saved(tmp_path)

    def ping(host):
        raise camera.CameraError("no")

    r = Relocator(store, find=lambda *a: "10.0.0.6", ping=ping)
    assert r.relocate("cambot-ab12") is None
    assert store.get("cambot-ab12").host == "10.0.0.5"


def test_relocate_skips_names_and_survives_errors(tmp_path):
    store = saved(tmp_path, host="cambot-ab12.local")
    r = Relocator(store, find=lambda *a: pytest.fail("should not look up a name"), ping=lambda h: {})
    assert r.relocate("cambot-ab12") is None

    store = saved(tmp_path / "b")

    def boom(*a):
        raise RuntimeError("zeroconf broke")

    assert Relocator(store, find=boom, ping=lambda h: {}).relocate("cambot-ab12") is None


def test_request_runs_in_background_and_rate_limits(tmp_path):
    store = saved(tmp_path)
    runs = []

    def find(camera_id, mdns):
        runs.append(camera_id)
        return None

    r = Relocator(store, find=find, ping=lambda h: {}, retry_seconds=60)
    assert r.request("cambot-ab12")
    deadline = time.monotonic() + 5
    while r.searching("cambot-ab12") and time.monotonic() < deadline:
        time.sleep(0.01)
    assert runs == ["cambot-ab12"]
    assert not r.request("cambot-ab12")  # tried a moment ago
    r.retry_seconds = 0
    assert r.request("cambot-ab12")


# ---- end to end ------------------------------------------------------------

def test_companion_follows_camera_to_new_address(companion, fake_camera, monkeypatch):  # noqa: F811
    # Saved at an address where nothing answers any more; mDNS knows the new one.
    FakeCamera.tokens[TOKEN] = 1
    companion.store.save(Camera("cambot-ab12", "127.0.0.1:9", "Bench", "t", "cambot-ab12.local"), TOKEN)
    asked = []

    def find(camera_id, mdns="", timeout=3.0):
        asked.append((camera_id, mdns))
        return fake_camera

    monkeypatch.setattr(discovery, "find", find)
    monkeypatch.setattr(relocate, "find_on_network", relocate_find_on_network)

    status, body, _ = call(companion, "/api/cameras")
    assert status == 200
    assert json.loads(body)["cameras"][0]["online"] is False

    deadline = time.monotonic() + 5
    while companion.store.get("cambot-ab12").host != fake_camera and time.monotonic() < deadline:
        time.sleep(0.02)
    assert asked == [("cambot-ab12", "cambot-ab12.local")]
    assert companion.store.get("cambot-ab12").host == fake_camera
    assert companion.store.token("cambot-ab12") == TOKEN

    status, body, _ = call(companion, "/api/cameras")
    cam = json.loads(body)["cameras"][0]
    assert (cam["online"], cam["host"], cam["searching"]) == (True, fake_camera, False)
    status, body, _ = call(companion, "/cam/cambot-ab12/api/v1/frame.jpg")
    assert status == 200 and body == JPEG
    assert ("GET", "/api/v1/frame.jpg", f"Bearer {TOKEN}") in FakeCamera.seen


def test_live_view_failure_starts_lookup(companion, monkeypatch):  # noqa: F811
    FakeCamera.tokens[TOKEN] = 1
    companion.store.save(Camera("cambot-ab12", "127.0.0.1:9", "Bench", "t", "cambot-ab12.local"), TOKEN)
    started = []
    monkeypatch.setattr(companion.relocator, "request", lambda camera_id: started.append(camera_id))
    status, _, _ = call(companion, "/cam/cambot-ab12/api/v1/frame.jpg")
    assert status == 502
    assert started == ["cambot-ab12"]


def test_added_camera_remembers_mdns_name(companion, fake_camera):  # noqa: F811
    status, _, _ = call(companion, "/api/cameras", "POST", {"host": fake_camera, "password": PASSWORD})
    assert status == 200
    assert companion.store.get("cambot-ab12").mdns == "cambot-ab12.local"
    assert '"mdns": "cambot-ab12.local"' in companion.store.cameras_path.read_text()
