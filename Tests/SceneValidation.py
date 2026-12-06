"""Regression checks for scene validation and conditional lights in Player."""

import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def find_object(nodes, object_id):
    for node in nodes:
        if node["id"] == object_id:
            return node
        found = find_object(node.get("children", []), object_id)
        if found is not None:
            return found
    return None


def write_json(path, data):
    path.write_text(json.dumps(data), encoding="utf-8")


def player(project, executable, font, *options):
    return subprocess.run(
        [executable, "--project", project, "--font", font, "--scene", "interactions", *options],
        capture_output=True,
        text=True,
    )


def main(cli, executable, starter, font):
    with tempfile.TemporaryDirectory(prefix="cnovel-scene-validation-") as directory:
        root = Path(directory)
        project = root / "Project"
        shutil.copytree(starter, project)
        path = project / "Assets/Scenes/interactions.scene"
        original = path.read_text(encoding="utf-8")
        scene = json.loads(original)
        radio = find_object(scene["objects"], "radio")
        for event in ("on_interaction", "on_enter"):
            radio[event] = [{"type": "load_scene", "target": "missing-destination"}]
            write_json(path, scene)
            expected = f"on radio ({event})"
            result = subprocess.run(
                [sys.executable, cli, "validate", project], capture_output=True, text=True
            )
            report = json.loads(result.stdout)
            assert result.returncode == 1 and not report["ok"], report
            assert any(issue["path"] == "Assets/Scenes/interactions.scene" and
                       "missing-destination" in issue["message"] and expected in issue["message"]
                       for issue in report["issues"]), report
            preview = player(project, executable, font, "--frames", "2")
            assert preview.returncode == 1 and expected in preview.stderr, preview.stderr
            radio.pop(event)

        scene = json.loads(original)
        radio = find_object(scene["objects"], "radio")
        radio["on_interaction"] = [{"type": "load_scene", "target": "mansion"}]
        write_json(path, scene)
        subprocess.run([sys.executable, cli, "validate", project], check=True, capture_output=True, text=True)
        preview = player(project, executable, font, "--interact", "radio", "--frames", "2",
                         "--expect-scene", "mansion")
        assert preview.returncode == 0, preview.stderr

        scene = json.loads(original)
        layout = project / "Assets/UI/role-check.ui"
        radio_novel = find_object(scene["objects"], "radio-response")
        radio_novel["layout"] = "Assets/UI/role-check.ui"
        write_json(path, scene)
        for role, expected in (("radio", 0), ("visual-novel", 1)):
            layout.write_text(f'<rml version="1" role="{role}"><body><div width="320"/></body></rml>',
                              encoding="utf-8")
            check = subprocess.run([sys.executable, cli, "validate", project], capture_output=True, text=True)
            preview = player(project, executable, font, "--frames", "2")
            assert check.returncode == preview.returncode == expected, (check.stdout, preview.stderr)
            if expected:
                assert "expected UI role radio" in check.stdout and "expected UI role radio" in preview.stderr

        scene = json.loads(original)
        objects = find_object(scene["objects"], "map")["children"]
        light = {"type": "Object", "id": "test-light", "x": 196, "y": 139,
                 "lightSource": {"color": "#FF4420", "radius": 100, "intensity": 1}}
        objects.append(light)

        def frame(name, enabled, conditional):
            source = light["lightSource"]
            source["enabled"] = enabled
            if conditional:
                source["enabledWhen"] = {"scope": "game", "name": "medical_door_open"}
                source["enabledWhenValue"] = False
            else:
                source.pop("enabledWhen", None)
                source.pop("enabledWhenValue", None)
            write_json(path, scene)
            output = root / (name + ".bmp")
            result = player(project, executable, font, "--shot", output)
            assert result.returncode == 0, result.stderr
            return output.read_bytes()

        dark = frame("disabled", False, False)
        assert frame("disabled-condition-met", False, True) == dark, "Condition enabled a disabled light"
        assert frame("enabled-condition-met", True, True) != dark, "Active light should affect the scene"


if __name__ == "__main__":
    main(*sys.argv[1:])
