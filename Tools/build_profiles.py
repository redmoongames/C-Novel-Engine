"""Validation for the shared named build profile format.

This module does not select profiles or modify exports; those consumers must opt in.
"""
import re
import uuid
from pathlib import PurePosixPath


PROFILE_FIELDS = {"id", "name", "platform", "config", "version", "startupScene", "bundleId",
                  "windowsSymbols", "linuxArchive", "scenes", "includeAssets", "excludeAssets", "flags", "steam"}


def _error(field, message):
    raise ValueError(f"{field}: {message}")


def _string(value, field):
    if not isinstance(value, str) or not value.strip() or "\0" in value:
        _error(field, "expected a non-empty string")


def validate_profiles(document, manifest):
    """Validate profiles against a project manifest without changing either object."""
    if not isinstance(document, dict) or set(document) != {"schema", "profiles"}:
        _error("build-profiles.json", "expected only schema and profiles")
    if type(document["schema"]) is not int or document["schema"] != 1:
        _error("schema", "unsupported profile schema")
    if not isinstance(document["profiles"], list):
        _error("profiles", "expected an array")
    seen = set()
    for index, profile in enumerate(document["profiles"]):
        field = f"profiles[{index}]"
        if not isinstance(profile, dict):
            _error(field, "expected an object")
        unknown = set(profile) - PROFILE_FIELDS
        if unknown:
            _error(field, f"unknown fields: {', '.join(sorted(unknown))}")
        for key in ("id", "name", "platform"):
            _string(profile.get(key), f"{field}.{key}")
        try:
            identifier = uuid.UUID(profile["id"])
        except (ValueError, AttributeError):
            _error(f"{field}.id", "expected a UUID")
        if str(identifier) != profile["id"]:
            _error(f"{field}.id", "expected a canonical lowercase UUID")
        if identifier in seen:
            _error(f"{field}.id", "duplicate ID")
        seen.add(identifier)
        if profile["platform"] not in ("windows", "macos", "linux"):
            _error(f"{field}.platform", "unsupported platform")
        for key in ("version", "startupScene", "bundleId"):
            if key in profile:
                _string(profile[key], f"{field}.{key}")
        if "version" in profile and not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", profile["version"]):
            _error(f"{field}.version", "expected major.minor.patch")
        if "config" in profile and profile["config"] not in ("Debug", "Release"):
            _error(f"{field}.config", "expected Debug or Release")
        if "linuxArchive" in profile and profile["linuxArchive"] not in ("gz", "xz"):
            _error(f"{field}.linuxArchive", "expected gz or xz")
        if "windowsSymbols" in profile and type(profile["windowsSymbols"]) is not bool:
            _error(f"{field}.windowsSymbols", "expected a boolean")
        scenes = manifest.get("scenes", {})
        if "scenes" in profile:
            selected = profile["scenes"]
            if not isinstance(selected, list) or not selected or any(not isinstance(s, str) or s not in scenes for s in selected):
                _error(f"{field}.scenes", "expected a non-empty list of existing scene IDs")
            if len(set(selected)) != len(selected):
                _error(f"{field}.scenes", "duplicate scene ID")
            startup = profile.get("startupScene", manifest.get("startup", {}).get("scene"))
            if startup not in selected:
                _error(f"{field}.startupScene", "startup scene must be included")
        elif "startupScene" in profile and profile["startupScene"] not in scenes:
            _error(f"{field}.startupScene", "unknown scene ID")
        for key in ("includeAssets", "excludeAssets"):
            if key not in profile:
                continue
            paths = profile[key]
            if not isinstance(paths, list):
                _error(f"{field}.{key}", "expected an array")
            for path in paths:
                _string(path, f"{field}.{key}")
                parts = PurePosixPath(path)
                if not path.startswith("Assets/") or "\\" in path or any(p in ("", ".", "..", ".cnovels", ".git") for p in path.split("/")) or ":" in path or parts.name.lower() == "steam_appid.txt":
                    _error(f"{field}.{key}", f"expected a runtime file under Assets: {path}")
            if len(set(paths)) != len(paths):
                _error(f"{field}.{key}", "duplicate path")
        if "flags" in profile:
            flags = profile["flags"]
            if not isinstance(flags, dict):
                _error(f"{field}.flags", "expected an object")
            for key, value in flags.items():
                if (not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", key) or type(value) not in (bool, int, str)
                        or type(value) is int and not -(2**63) <= value < 2**63):
                    _error(f"{field}.flags", f"invalid flag {key!r}")
        if "steam" in profile:
            steam = profile["steam"]
            if not isinstance(steam, dict) or set(steam) - {"appId", "depots"}:
                _error(f"{field}.steam", "expected appId and optional depots")
            if type(steam.get("appId")) is not int or not 1 <= steam["appId"] <= 0xffffffff:
                _error(f"{field}.steam.appId", "expected a positive 32-bit integer")
            depots = steam.get("depots", {})
            if not isinstance(depots, dict) or set(depots) - {"windows", "macos", "linux"} or any(type(v) is not int or not 1 <= v <= 0xffffffff for v in depots.values()) or len(set(depots.values())) != len(depots):
                _error(f"{field}.steam.depots", "expected distinct positive 32-bit platform depot IDs")
