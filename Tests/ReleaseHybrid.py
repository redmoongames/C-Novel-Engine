"""Build and replay a managed hybrid chapter for release acceptance."""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
TUTORIAL = ROOT / "Templates/Tutorials/CratesAndBarricades"
FONT = ROOT / "Assets/Fonts/Montserrat-Regular.ttf"


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def write(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def create(project):
    shutil.copytree(TUTORIAL, project, ignore=shutil.ignore_patterns(".cnovels", "Output"))
    assets = project / "Assets"
    manifest_path = project / "project.cnproj"
    manifest = read(manifest_path)
    manifest.update(name="Hybrid Release Acceptance", packageName="hybrid-release-acceptance",
                    language="en", variables={"route_open": False},
                    modules={"questLog": {"version": 1, "quests": {
                        "passage": {"title": "Open the passage", "completedVariable": "route_open"},
                    }}}, inventory={"layout": "Assets/UI/chapter-inventory.ui", "items": {
                        "pass": {"name": "Pass", "effect": "heal", "hearts": 1, "stackLimit": 2},
                    }})
    manifest["scenes"].update(corridor="Assets/Scenes/corridor.scene", ending="Assets/Scenes/ending.scene")
    write(manifest_path, manifest)
    (assets / "UI/chapter-inventory.ui").write_text(
        '<rml version="2" role="rpg" input="modal"><body><div>Inventory</div></body></rml>', encoding="utf-8")

    def transition(identifier, target, point, spawn="", condition=None):
        action = {"type": "load_scene", "target": target}
        if spawn:
            action["spawn"] = spawn
        result = {"id": identifier, "type": "Trigger", "x": point[0], "y": point[1],
                  "reach": 48, "on_interaction": [action]}
        if condition:
            result["require"] = condition
        return result

    yard = assets / "Scenes/yard.scene"
    source = read(yard)
    source["objects"].append(transition("enter-corridor", "corridor", (96, 184), "arrival"))
    write(yard, source)

    route = {"scope": "game", "name": "route_open"}
    write(assets / "Maps/corridor.map", {
        "format": "cnovels-map", "schema": 2, "assetId": "release-corridor-map",
        "object": {"type": "Map2D", "id": "corridor-layout", "name": "Corridor", "lighting": False,
                   "tileGrid": {"tileSize": 16, "width": 30, "height": 17, "floor": "#334553", "walls": []},
                   "children": [
                       {"id": "passage-door", "type": "Door2D", "x": 144, "y": 96,
                        "widthCells": 2, "openWhen": route},
                       {"id": "corridor-pass", "type": "Object", "x": 72, "y": 64,
                        "itemPickup": {"item": "pass", "reach": 32}},
                       transition("return-yard", "yard", (64, 64)),
                       transition("finish-chapter", "ending", (64, 64), condition=route),
                   ]},
    })

    story = "Assets/Novels/chapter.novel"
    (assets / "Novels").mkdir(exist_ok=True)
    (project / story).write_text(
        'label visit:\n'
        '    if game.route_open:\n'
        '        return\n'
        '    "The passage is locked."\n'
        '    menu:\n'
        '        "Open the passage.":\n'
        '            action quest.complete "passage"\n'
        '        "Leave it closed.":\n'
        '            return\n'
        '    "The passage is open."\n'
        '    return\n\n'
        'label ending:\n'
        '    "Chapter complete."\n', encoding="utf-8")

    def novel(identifier, mode):
        return {"id": identifier, "name": identifier, "type": "VisualNovel", "asset": story,
                "entry": identifier, "mode": mode, "autoplay": True}

    write(assets / "Scenes/corridor.scene", {"schema": 1, "id": "corridor", "name": "Corridor", "saveNovel": True,
                                           "objects": [
        {"id": "corridor-map", "type": "Map2D", "mapFile": "Assets/Maps/corridor.map",
         "mapAssetId": "release-corridor-map", "mapObjectScope": False,
         "mapInstance": {"spawnPoints": {"arrival": [64, 64], "start": [64, 64]}}},
        novel("visit", "modal"),
    ]})
    write(assets / "Scenes/ending.scene", {"schema": 1, "id": "ending", "name": "Ending",
                                         "objects": [novel("ending", "fullscreen")]})
    return project


def verify(player, project, scratch):
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software", SDL_AUDIODRIVER="dummy")
    state = scratch / "state.json"
    save = scratch / "checkpoint.json"
    profile = scratch / "checkpoint.json.profile/Saves/slot-1.json"
    source = ["--project", project, "--font", FONT] if project is not None else []

    def run(*inputs):
        state.unlink(missing_ok=True)
        actions = [argument for event in inputs for argument in ("--input", event)]
        result = subprocess.run([player, *source, "--frames", "1", "--window-size", "480x270",
                                 "--save", save, "--state", state, *actions], cwd=scratch, env=env,
                                stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, timeout=15)
        if result.returncode:
            raise RuntimeError(f"Player failed during {inputs}\n{result.stderr}")
        return read(state)

    original = run("activate:push-crate", "activate:build-barricade")
    objects = {"crate": [128, 176], "barricade": [224, 96]}
    assert original["scene"] == "yard" and original["mapObjects"] == objects, original

    launch = ("activate:push-crate", "activate:build-barricade", "interact:enter-corridor", "advance")
    waiting = run(*launch, "key:Escape", "activate:save-game", "activate:slot-1")
    choices = ["Open the passage.", "Leave it closed."]
    assert waiting["scene"] == "corridor" and waiting["novelChoices"] == choices, waiting
    assert not waiting["doors"]["passage-door"] and profile.is_file(), waiting
    slot = read(profile)
    assert slot["saveVersion"] == 1 and slot["gameId"] == "hybrid-release-acceptance", slot
    assert slot["scene"] == "corridor" and slot["map"] == "corridor-map" and "session" in slot["novel"], slot

    resume = ("key:Escape", "activate:load-game", "activate:slot-1")
    restored = run(*resume)
    for field in ("scene", "map", "novel", "novelChoices", "gameVariables", "doors", "player"):
        assert restored[field] == waiting[field], (field, waiting, restored)

    declined = run(*resume, "choose:2")
    assert declined["scene"] == "corridor" and not declined["gameVariables"]["route_open"], declined
    assert not declined["doors"]["passage-door"], declined

    opened = run(*resume, "choose:1")
    assert opened["gameVariables"]["route_open"] and opened["doors"]["passage-door"], opened
    return_to_yard = (*resume, "choose:1", "advance", "interact:corridor-pass", "interact:return-yard")
    landed = run(*return_to_yard)
    assert landed["scene"] == "yard" and landed["mapObjects"] == objects, landed
    assert landed["inventory"]["picked"]["corridor"] == ["corridor-pass"], landed

    checkpoint = run(*return_to_yard, "interact:enter-corridor",
                     "key:Escape", "activate:save-game", "activate:slot-2")
    assert checkpoint["scene"] == "corridor" and checkpoint["doors"]["passage-door"], checkpoint
    assert not checkpoint["novelChoices"], checkpoint
    resume_completed = ("key:Escape", "activate:load-game", "activate:slot-2")
    completed = run(*resume_completed)
    for field in ("scene", "map", "gameVariables", "doors", "inventory"):
        assert completed[field] == checkpoint[field], (field, checkpoint, completed)

    finish = run(*resume_completed, "interact:finish-chapter")
    assert finish["scene"] == "ending" and finish["novelText"] == "Chapter complete.", finish
    assert finish["inventory"]["slots"][0] == {"count": 1, "item": "pass"}, finish
    print("Hybrid release passed: Lua map actions, quest choice and door, slot resume, pickup and chapter ending.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    materialize = commands.add_parser("create", help="make a clean project for packaging")
    materialize.add_argument("destination", type=Path)
    replay = commands.add_parser("verify", help="run the hybrid acceptance scenario")
    replay.add_argument("player", type=Path)
    project_source = replay.add_mutually_exclusive_group()
    project_source.add_argument("--project", type=Path)
    project_source.add_argument("--bundled", action="store_true", help="let the executable find its packaged project")
    args = parser.parse_args()
    if args.command == "create":
        print(create(args.destination.resolve()))
        return
    with tempfile.TemporaryDirectory(prefix="cne-release-hybrid-") as temporary:
        scratch = Path(temporary)
        if args.bundled:
            project = None
        elif args.project:
            project = args.project.resolve(strict=True)
        else:
            project = create(scratch / "Project")
        verify(args.player.resolve(strict=True), project, scratch)


if __name__ == "__main__":
    main()
