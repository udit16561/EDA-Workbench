"""Minimal validator for the subset of JSON Schema used by schemas/worker_result.schema.json
(type, required, const, enum, properties, allOf with if/then). Kept dependency-free on purpose."""
from __future__ import annotations

import json
from pathlib import Path

SCHEMA_PATH = Path(__file__).resolve().parents[2] / "schemas" / "worker_result.schema.json"
_TYPES = {"object": dict, "string": str, "array": list, "boolean": bool, "null": type(None)}


def _type_ok(value, t) -> bool:
    if isinstance(t, list):
        return any(_type_ok(value, x) for x in t)
    if t in ("number", "integer"):
        return isinstance(value, (int, float)) and not isinstance(value, bool)
    return isinstance(value, _TYPES[t])


def _matches(value, schema) -> bool:
    return not errors(value, schema)


def errors(value, schema, path: str = "$") -> list[str]:
    out: list[str] = []
    if "type" in schema and not _type_ok(value, schema["type"]):
        return [f"{path}: expected type {schema['type']}, got {type(value).__name__}"]
    if "const" in schema and value != schema["const"]:
        out.append(f"{path}: expected const {schema['const']!r}, got {value!r}")
    if "enum" in schema and value not in schema["enum"]:
        out.append(f"{path}: {value!r} not in {schema['enum']}")
    if isinstance(value, dict):
        for key in schema.get("required", []):
            if key not in value:
                out.append(f"{path}: missing required '{key}'")
        for key, sub in schema.get("properties", {}).items():
            if key in value:
                out += errors(value[key], sub, f"{path}.{key}")
    for clause in schema.get("allOf", []):
        if "if" in clause and _matches(value, clause["if"]):
            out += errors(value, clause.get("then", {}), path)
    return out


def validate_result(result: dict) -> list[str]:
    return errors(result, json.loads(SCHEMA_PATH.read_text(encoding="utf-8")))
