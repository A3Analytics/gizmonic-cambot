"""Host checks for the login and token logic behind /api/v1/tokens (P-3, X-1 to X-4)."""

from __future__ import annotations

import json
import subprocess
from pathlib import Path

import pytest

from cbuild import build_and_run

SPEC = Path(__file__).resolve().parents[2] / "docs" / "api" / "camera-openapi.yaml"
SOURCES = ["test/host/c/test_auth.c", "firmware/components/auth/auth.c"]
INCLUDES = ["firmware/components/auth/include"]


def test_auth_logic(tmp_path):
    build_and_run(tmp_path, "test_auth_bin", SOURCES, INCLUDES)


def test_token_list_matches_the_spec(tmp_path):
    jsonschema = pytest.importorskip("jsonschema")
    yaml = pytest.importorskip("yaml")
    build_and_run(tmp_path, "test_auth_bin", SOURCES, INCLUDES)
    body = json.loads(subprocess.check_output([str(tmp_path / "test_auth_bin"), "dump"], text=True))
    spec = yaml.safe_load(SPEC.read_text())
    schema = dict(spec["components"]["schemas"]["TokenList"], components=spec["components"])
    jsonschema.validate(body, schema, cls=jsonschema.Draft202012Validator)
    assert [t["current"] for t in body["tokens"]] == [True, False]
