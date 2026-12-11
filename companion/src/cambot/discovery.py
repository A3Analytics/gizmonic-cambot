"""Find cameras that advertise _cambot._tcp over mDNS (requirement S-9).

Discovery is optional: it needs the zeroconf package (`pip install
cambot[discovery]`), and many lab networks block multicast. Add by IP
address always works without it.
"""

from __future__ import annotations

import time

SERVICE = "_cambot._tcp.local."


def available() -> bool:
    try:
        import zeroconf  # noqa: F401
    except ImportError:
        return False
    return True


def browse(seconds: float = 2.0) -> list[dict]:
    """Return [{"name", "host", "id", "fw", "configured"}] seen within `seconds`."""
    from zeroconf import ServiceBrowser, Zeroconf

    found: dict[str, dict] = {}

    class Listener:
        def add_service(self, zc, type_, name):
            info = zc.get_service_info(type_, name, timeout=1500)
            if not info:
                return
            addresses = info.parsed_addresses()
            if not addresses:
                return
            props = {
                (k or b"").decode(errors="replace"): (v or b"").decode(errors="replace")
                for k, v in (info.properties or {}).items()
            }
            host = addresses[0]
            if info.port and info.port != 80:
                host = f"{host}:{info.port}"
            found[name] = {
                "name": name.removesuffix("." + SERVICE),
                "host": host,
                "id": props.get("id", ""),
                "fw": props.get("fw", ""),
                "configured": props.get("configured", "") == "1",
            }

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
