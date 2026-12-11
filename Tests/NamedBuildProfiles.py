"""Contract checks for the shared build profile validator."""
import copy
import json
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import unittest
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Tools"))
from build_profiles import validate_profiles


class Profiles(unittest.TestCase):
    def setUp(self):
        self.manifest = {"startup": {"scene": "start"}, "scenes": {"start": "a", "full": "b"}}
        self.document = {"schema": 1, "profiles": [{"id": "4e852071-b332-45fc-9ca4-c3c0736b73af", "name": "Windows Demo", "platform": "windows", "scenes": ["start"], "flags": {"DEMO": True}, "includeAssets": ["Assets/dynamic.png"], "steam": {"appId": 123}}]}

    def test_valid(self):
        before = copy.deepcopy(self.document)
        validate_profiles(self.document, self.manifest)
        self.assertEqual(self.document, before)

    def test_invalid_profiles(self):
        mutations = [lambda d: d["profiles"].append(copy.deepcopy(d["profiles"][0])),
                     lambda d: d["profiles"][0].update(output="/secret"),
                     lambda d: d["profiles"][0].update(scenes=["full"]),
                     lambda d: d["profiles"][0].update(includeAssets=["../secret"]),
                     lambda d: d["profiles"][0].update(flags={"DEMO": []}),
                     lambda d: d["profiles"][0].update(steam={"appId": True})]
        for mutate in mutations:
            with self.subTest(mutation=mutate):
                document = copy.deepcopy(self.document)
                mutate(document)
                with self.assertRaises(ValueError):
                    validate_profiles(document, self.manifest)


class ProfileCommands(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        (self.root / "project.cnproj").write_text(json.dumps({"schema": 1, "startup": {"scene": "start"}, "scenes": {"start": "Assets/start.scene"}}))
        self.cli = Path(__file__).resolve().parents[1] / "Tools/cnovels"

    def command(self, *args, ok=True):
        result = subprocess.run([sys.executable, str(self.cli), *map(str, args)], capture_output=True, text=True, check=False)
        payload = json.loads(result.stdout)
        self.assertEqual(result.returncode == 0, ok, payload)
        return payload

    def test_lifecycle_and_legacy_local_settings(self):
        local = self.root / ".cnovels/build-profiles.json"
        local.parent.mkdir()
        old = {"selected": "linux", "platforms": {"linux": {"playerKit": "/local/kit"}}}
        local.write_text(json.dumps(old))
        first = self.command("profiles", self.root, "create", "--name", "Demo", "--platform", "windows")["profile"]
        second = self.command("profiles", self.root, "copy", first["id"], "--name", "Full")["profile"]
        self.assertNotEqual(first["id"], second["id"])
        self.command("profiles", self.root, "rename", second["id"], "--name", "Release")
        self.command("profiles", self.root, "select", first["id"])
        settings = json.loads(local.read_text())
        self.assertEqual(settings, {**old, "activeProfile": first["id"]})
        self.command("profiles", self.root, "clear")
        self.assertEqual(json.loads(local.read_text()), old)
        self.command("profiles", self.root, "update", first["id"], "--json", '{"version":"1.2.3"}')
        self.command("profiles", self.root, "update", first["id"], "--json", '{"id":"other"}', ok=False)
        self.assertNotIn("/local/kit", (self.root / "build-profiles.json").read_text())
        self.command("profiles", self.root, "delete", second["id"])
        self.assertEqual(len(self.command("profiles", self.root, "list")["profiles"]), 1)
        self.command("build", self.root, "--profile", first["id"], "--platform", "linux", ok=False)

    def test_resolution_and_active_profile(self):
        first = self.command("profiles", self.root, "create", "--name", "Demo", "--platform", "windows")["profile"]
        file = self.root / "build-profiles.json"
        document = json.loads(file.read_text())
        document["profiles"][0].update(version="2.3.4", config="Debug")
        file.write_text(json.dumps(document))
        module = runpy.run_path(str(self.cli))
        manifest = json.loads((self.root / "project.cnproj").read_text())
        values = dict(profile=first["id"], platform=None, config=None, version="3.0.0", startup_scene=None,
                      bundle_id=None, windows_symbols=None, linux_archive=None)
        args = SimpleNamespace(**values)
        module["resolve_build_options"](args, self.root, manifest)
        self.assertEqual((args.platform, args.config, args.version), ("windows", "Debug", "3.0.0"))
        self.command("profiles", self.root, "select", first["id"])
        args = SimpleNamespace(**{**values, "profile": "active", "version": None})
        module["resolve_build_options"](args, self.root, manifest)
        self.assertEqual((args.platform, args.config, args.version), ("windows", "Debug", "2.3.4"))


if __name__ == "__main__":
    unittest.main()
