import pytest

from cambot import camera, relocate


@pytest.fixture(autouse=True)
def no_mdns_lookups(monkeypatch):
    """A camera that does not answer starts a background mDNS lookup. Keep
    tests off the real network unless a test puts the real lookup back."""
    monkeypatch.setattr(relocate, "find_on_network", lambda camera_id, mdns: None)
    monkeypatch.setattr(camera, "mdns_answers", lambda mdns, camera_id: False)
