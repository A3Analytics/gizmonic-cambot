"""Host checks for the health builder behind /health, / and /api/v1/health (T-3)."""

from __future__ import annotations

import json
import subprocess
from pathlib import Path

import pytest

from cbuild import build_and_run

SPEC = Path(__file__).resolve().parents[2] / "docs" / "api" / "camera-openapi.yaml"
SOURCES = ["test/host/c/test_health.c", "firmware/components/health/health.c"]
INCLUDES = ["firmware/components/health/include"]


def test_health_builder(tmp_path):
    build_and_run(tmp_path, "test_health_bin", SOURCES, INCLUDES)


def test_health_json_matches_the_spec(tmp_path):
    jsonschema = pytest.importorskip("jsonschema")
    yaml = pytest.importorskip("yaml")
    build_and_run(tmp_path, "test_health_bin", SOURCES, INCLUDES)
    out = subprocess.check_output([str(tmp_path / "test_health_bin"), "dump"], text=True)
    public, detail, unset = (json.loads(line) for line in out.splitlines())
    spec = yaml.safe_load(SPEC.read_text())
    schemas = spec["components"]["schemas"]

    def check(body, name):
        schema = dict(schemas[name], components=spec["components"])
        jsonschema.validate(body, schema, cls=jsonschema.Draft202012Validator)

    check(public, "Health")
    check(detail, "HealthDetail")
    check(unset, "HealthDetail")
    # The public schema closes its properties, so detail must not pass as public.
    with pytest.raises(jsonschema.ValidationError):
        check(detail, "Health")
