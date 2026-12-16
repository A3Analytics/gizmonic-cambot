"""Find cameras that advertise _cambot._tcp over mDNS (requirement S-9).

It needs the zeroconf package, which installing cambot brings in. Without it
(say, straight from a checkout) the app still works, and many lab networks
block multicast anyway: adding a camera by IP address never needs this.

A camera advertises its id as the mDNS host name (`<id>.local`), the service
instance name, and the TXT `id`. `find()` uses that to look a saved camera up
again when the router has given it a new address.
"""

from __future__ import annotations

import socket
import time
from ipaddress import ip_address

SERVICE = "_cambot._tcp.local."


def available() -> bool:
    try:
        import zeroconf  # noqa: F401
    except ImportError:
        return False
    return True


def pick_address(addresses: list[str]) -> str | None:
    """Choose the address to save for a camera, or None if none is usable.

    IPv4 comes first (routable before link-local). A global IPv6 address is
    used only when there is no IPv4 one, in brackets so it can go in a URL.
    IPv6 link-local addresses need a scope (interface) to be reached and are
    never chosen.
    """
    v4, v4_local, v6 = [], [], []
    for raw in addresses:
        try:
            addr = ip_address(raw.split("%", 1)[0])
        except ValueError:
            continue
        if addr.version == 4:
            if addr.is_unspecified or addr.is_loopback:
                continue
            (v4_local if addr.is_link_local else v4).append(str(addr))
        elif not (addr.is_link_local or addr.is_unspecified or addr.is_loopback):
            v6.append(f"[{addr}]")
    for group in (v4, v4_local, v6):
        if group:
            return group[0]
    return None


def _with_port(host: str, port: int | None) -> str:
    return f"{host}:{port}" if port and port != 80 else host


def _parse(info) -> dict | None:
    """Turn a zeroconf ServiceInfo into a camera entry, or None."""
    host = pick_address(info.parsed_addresses())
    if host is None:
        return None
    props = {
        (k or b"").decode(errors="replace"): (v or b"").decode(errors="replace")
        for k, v in (info.properties or {}).items()
    }
    return {
        "name": info.name.removesuffix("." + SERVICE),
        "host": _with_port(host, info.port),
        "id": props.get("id", ""),
        "fw": props.get("fw", ""),
        # None when the camera does not say; the server asks /health then.
        "configured": {"1": True, "0": False}.get(props.get("configured", "")),
    }


def browse(seconds: float = 2.0) -> list[dict]:
    """Return [{"name", "host", "id", "fw", "configured"}] seen within `seconds`."""
    from zeroconf import ServiceBrowser, Zeroconf

    found: dict[str, dict] = {}

    class Listener:
        def add_service(self, zc, type_, name):
            info = zc.get_service_info(type_, name, timeout=1500)
            entry = _parse(info) if info else None
            if entry:
                found[name] = entry

        def update_service(self, zc, type_, name):
            self.add_service(zc, type_, name)

        def remove_service(self, zc, type_, name):
            found.pop(name, None)

    zc = Zeroconf()
    try:
        ServiceBrowser(zc, SERVICE, Listener())
        time.sleep(seconds)
    finally:
        zc.close()
    return sorted(found.values(), key=lambda c: c["name"])


def _resolve_instance(camera_id: str, timeout: float) -> str | None:
    """Ask for the service instance named after the camera; check its TXT id."""
    from zeroconf import Zeroconf

    zc = Zeroconf()
    try:
        info = zc.get_service_info(SERVICE, f"{camera_id}.{SERVICE}", timeout=int(timeout * 1000))
    finally:
        zc.close()
    entry = _parse(info) if info else None
    if entry and entry["id"] == camera_id:
        return entry["host"]
    return None


def _resolve_hostname(mdns_name: str) -> str | None:
    """Look `<id>.local` up through the system resolver (Bonjour, nss-mdns)."""
    try:
        infos = socket.getaddrinfo(mdns_name, 80, type=socket.SOCK_STREAM)
    except (OSError, UnicodeError):
        return None
    return pick_address([info[4][0] for info in infos])


def find(camera_id: str, mdns_name: str = "", timeout: float = 3.0) -> str | None:
    """Return the camera's current host (address[:port]) or None.

    With zeroconf: resolve the service instance named after the camera, then
    browse and match the TXT id. Without it, or if that finds nothing, ask the
    system resolver for `mdns_name` (default `<id>.local`). The caller must
    still ping the result and check the id before trusting it.
    """
    if available():
        try:
            host = _resolve_instance(camera_id, timeout)
            if host:
                return host
            for entry in browse(timeout):
                if entry["id"] == camera_id:
                    return entry["host"]
        except OSError:
            pass
    return _resolve_hostname(mdns_name or f"{camera_id}.local")
