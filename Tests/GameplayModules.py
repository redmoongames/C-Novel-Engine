"""Replay a registered quest action through the ordinary Player entry points."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))


def write(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False), encoding="utf-8")


def checked(args):
    result = subprocess.run(args, capture_output=True, encoding="utf-8", timeout=15)
    if result.returncode:
        raise AssertionError(f"{result.returncode}: {result.stderr}\n{result.stdout}")
    return result.stdout


def main(preparer, player, fixture, font):
    with tempfile.TemporaryDirectory(prefix="cne-quest-") as directory:
        scratch = Path(directory)
        project = shutil.copytree(fixture, scratch / "Project")
        manifest_path = project / "project.cnproj"
        manifest = load(manifest_path)
        manifest.setdefault("variables", {})["quest_done"] = False
        manifest["modules"] = {"questLog": {"version": 1, "quests": {
            "radio": {"title": "Restore contact", "completedVariable": "quest_done"},
        }}}
        write(manifest_path, manifest)

        scene_path = project / manifest["scenes"]["interactions"]
        scene = load(scene_path)

        def find(nodes, identifier):
            for node in nodes:
                if node["id"] == identifier:
                    return node
                match = find(node.get("children", []), identifier)
                if match is not None:
                    return match
            return None

        find(scene["objects"], "radio")["on_interaction"] = [{"type": "quest.complete", "target": "radio"}]
        find(scene["objects"], "hud")["asset"] = "Assets/UI/hud.ui"
        scene["objects"].append({"id": "quest-script", "type": "Object",
                                 "script": {"mode": "gameplay", "asset": "Assets/Scripts/quest.lua"}})
        write(scene_path, scene)
        lua = project / "Assets/Scripts/quest.lua"
        lua.parent.mkdir(exist_ok=True)
        lua.write_text('return {on_event=function() return {actions={{type="quest.complete", target="radio"}}} end}\n',
                       encoding="utf-8")

        hud = project / "Assets/UI/hud.ui"
        markup = hud.read_text(encoding="utf-8")
        buttons = ('<button id="complete-quest" data-action="quest.complete radio">Complete</button>'
                   '<button id="script-quest" data-action="script_event quest-script complete">Script</button>')
        hud.write_text(markup.replace("</body>", buttons + "\n</body>"), encoding="utf-8")

        novel = project / "Assets/Novels/medical.novel"
        story = novel.read_text(encoding="utf-8")
        novel.write_text(story.replace("label prologue:\n", 'label prologue:\n    action quest.complete "radio"\n', 1),
                         encoding="utf-8")
        assert json.loads(checked([preparer, project]))["ok"]

        menu = project / "Assets/UI/main-menu.rml"
        markup = menu.read_text(encoding="utf-8")
        resume = '<button id="quest-resume" x="142" y="270" width="196" height="34" onclick="continue">Resume</button>'
        menu.write_text(markup.replace("</body>", resume + "\n</body>"), encoding="utf-8")

        def replay(scene_id, *actions):
            state = scratch / "state.json"
            state.unlink(missing_ok=True)
            checked([player, "--project", project, "--font", font, "--frames", "2",
                     "--scene", scene_id, "--state", state, *actions])
            return load(state)

        assert replay("interactions")["gameVariables"]["quest_done"] is False
        assert replay("interactions", "--activate", "complete-quest")["gameVariables"]["quest_done"] is True
        assert replay("interactions", "--activate", "script-quest")["gameVariables"]["quest_done"] is True
        assert replay("medical-prologue")["gameVariables"]["quest_done"] is True
        save = scratch / "quest.json"
        assert replay("interactions", "--interact", "radio", "--save", save)["gameVariables"]["quest_done"] is True
        assert replay("start", "--activate", "quest-resume", "--save", save)["gameVariables"]["quest_done"] is True

        markup = hud.read_text(encoding="utf-8")
        hud.write_text(markup.replace("quest.complete radio", "quest.complete missing"), encoding="utf-8")
        rejected = subprocess.run([preparer, project], capture_output=True, encoding="utf-8", timeout=15)
        assert rejected.returncode == 1, rejected
        assert any(issue["code"] == "module.action_invalid" and issue["path"] == "Assets/UI/hud.ui"
                   and issue["line"] > 0 for issue in json.loads(rejected.stdout)["issues"]), rejected.stdout
        hud.write_text(markup, encoding="utf-8")

        manifest["modules"]["unavailable"] = {"version": 1, "payload": {"preserve": "author data"}}
        write(manifest_path, manifest)
        rejected = subprocess.run([preparer, project], capture_output=True, encoding="utf-8", timeout=15)
        assert rejected.returncode == 1, rejected
        assert any(issue["code"] == "module.invalid" and "unavailable" in issue["message"]
                   for issue in json.loads(rejected.stdout)["issues"]), rejected.stdout
        assert load(manifest_path)["modules"]["unavailable"] == manifest["modules"]["unavailable"]


if __name__ == "__main__":
    os.environ.update(SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software", SDL_AUDIODRIVER="dummy")
    main(*sys.argv[1:])
