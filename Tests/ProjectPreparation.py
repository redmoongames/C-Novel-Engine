"""Verify that the CLI reports the diagnostics emitted by the shared compilers."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def prepare(args, env):
    result = subprocess.run(args, env=env, capture_output=True, text=True, encoding="utf-8", timeout=15)
    if result.returncode not in (0, 1):
        raise AssertionError(f"Unexpected preparation exit {result.returncode}: {result.stderr}")
    report = json.loads(result.stdout)
    assert report["ok"] == (result.returncode == 0), report
    return report


def check(compiler, cli, project, asset, line, content, expected):
    env = dict(os.environ, CNOVELS_PREPARE=compiler)
    command = [sys.executable, cli, "validate", project]
    verified = prepare(command, env)
    assert verified["ok"], verified
    (project / asset).write_text(content, encoding="utf-8")
    compiled = prepare([compiler, project], env)
    reported = prepare(command, env)
    assert not compiled["ok"] and not reported["ok"], (compiled, reported)
    diagnostics = [issue for issue in compiled["issues"] if issue["path"] == asset]
    assert diagnostics, compiled
    for issue in diagnostics:
        assert issue["code"] and issue["line"] == line and issue["severity"] == "error", issue
        assert expected.lower() in issue["message"].lower(), issue
        assert issue in reported["issues"], (issue, reported)


def main(compiler, cli, tutorials):
    with tempfile.TemporaryDirectory(prefix="cne-preparation-") as directory:
        root = Path(directory)
        novel = shutil.copytree(Path(tutorials) / "VisualNovelTest", root / "Novel")
        background = novel / "Assets/Asset-Store/C-Novel/Visual-Novel/Art/room.png"
        extra = novel / "Extra"
        extra.mkdir()
        (extra / "styles.rcss").write_text(".audit { decorator: image(texture.png); }\n", encoding="utf-8")
        shutil.copyfile(background, extra / "texture.png")
        menu = novel / "Assets/UI/menu.ui"
        markup = menu.read_text(encoding="utf-8")
        menu.write_text(markup.replace("</head>", '<link type="text/rcss" href="../../Extra/styles.rcss" /></head>', 1),
                        encoding="utf-8")
        (extra / "dynamic.txt").write_text("Explicit project dependency\n", encoding="utf-8")
        manifest_file = novel / "project.cnproj"
        manifest = json.loads(manifest_file.read_text(encoding="utf-8"))
        manifest["includeAssets"] = ["Extra/dynamic.txt"]
        manifest_file.write_text(json.dumps(manifest), encoding="utf-8")
        prepared = prepare([compiler, novel], os.environ)
        assert prepared["ok"], prepared
        references = novel / ".cnovels/MapReferences"
        references.mkdir(parents=True)
        (references / "startup.json").write_text('{"map":{"referenceImage":".cnovels/MapReferences/reference.png"}}', encoding="utf-8")
        shutil.copyfile(background, references / "reference.png")
        assert prepare([compiler, novel], os.environ)["files"] == prepared["files"]
        assert {"Extra/styles.rcss", "Extra/texture.png", "Extra/dynamic.txt"}.issubset(prepared["files"]), prepared
        assert {"file": "Extra/styles.rcss"} in prepared["incoming"]["assets"]["Extra/texture.png"], prepared
        assert any(edge["file"] == "Assets/UI/menu.ui" and edge["field"] == "data-action"
                   for edge in prepared["incoming"]["scenes"]["startup"]), prepared
        assert any(edge["file"] == "Assets/Novels/story.novel" and edge["field"] == "load_scene"
                   for edge in prepared["incoming"]["scenes"]["ending"]), prepared

        path = novel / "Assets/Scenes/phone.scene"
        original_scene = path.read_text(encoding="utf-8")
        background_test = json.loads(original_scene)
        background_test["backgroundScene"] = "missing-background"
        path.write_text(json.dumps(background_test), encoding="utf-8")
        missing_background = prepare([compiler, novel], os.environ)
        assert not missing_background["ok"], missing_background
        assert any(issue["path"] == "Assets/Scenes/phone.scene" and "missing-background" in issue["message"]
                   for issue in missing_background["issues"]), missing_background
        path.write_text(original_scene, encoding="utf-8")

        story = "Assets/Novels/story.novel"
        lines = (novel / story).read_text(encoding="utf-8").splitlines()
        line = next(i for i, text in enumerate(lines) if text == '    load_scene "ending"')
        lines[line] = "    audit_unknown"
        check(compiler, cli, novel, story, line + 1, "\n".join(lines) + "\n", "Unknown")

        battle = shutil.copytree(Path(tutorials) / "TurnBasedBattle", root / "Battle")
        script = "Assets/Scripts/duel.lua"
        check(compiler, cli, battle, script, 2, "local healthy = true\nlocal = 1\n", "expected")

        yard = shutil.copytree(Path(tutorials) / "CratesAndBarricades", root / "Yard")
        path = yard / "Assets/Scenes/yard.scene"
        scene = json.loads(path.read_text(encoding="utf-8"))
        mechanic = next(obj for obj in scene["objects"] if obj["type"] == "TopDownMechanic")
        scene["objects"].append({"id": "cameras", "type": "Group", "children": [
            {"id": "borrowed", "type": "Object", "camera": {"width": 320, "height": 180}},
        ]})
        mechanic["mainCamera"] = "borrowed"
        path.write_text(json.dumps(scene), encoding="utf-8")
        env = dict(os.environ, CNOVELS_PREPARE=compiler)
        command = [sys.executable, cli, "validate", yard]
        accepted = prepare(command, env)
        assert accepted["ok"], accepted
        mechanic["mainCamera"] = "cameras"
        path.write_text(json.dumps(scene), encoding="utf-8")
        rejected = prepare(command, env)
        diagnostics = [issue for issue in rejected["issues"] if "Main Camera reference" in issue["message"]]
        assert not rejected["ok"] and len(diagnostics) == 1, rejected


if __name__ == "__main__":
    main(*sys.argv[1:])
