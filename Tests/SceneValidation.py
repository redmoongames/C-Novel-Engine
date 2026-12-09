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


def moved_map_resource(cli, project, executable, font, root, scene_file, original):
    scene = json.loads(original)
    objects = scene["objects"]
    index = next(i for i, node in enumerate(objects) if node["id"] == "map")
    source = objects[index]
    asset_id = "shared-map-for-transition-test"
    old_path = "Assets/Maps/old-reference.map"
    moved_path = "Assets/Maps/renamed-reference.map"
    moved = project / moved_path
    moved.parent.mkdir(parents=True, exist_ok=True)
    write_json(moved, {"schema": 2, "format": "cnovels-map", "assetId": asset_id, "object": source})
    write_json(project / old_path, {"schema": 2, "format": "cnovels-map", "assetId": "other-map", "object": source})
    objects[index] = {"id": "map", "type": "Map2D", "mapFile": old_path, "mapAssetId": asset_id,
                      "mapInstance": {"name": "Instance name", "enabled": True}}
    write_json(scene_file, scene)

    def run_cli(command):
        return subprocess.run([sys.executable, cli, command, project], capture_output=True, text=True)

    details = run_cli("inspect")
    inspected = find_object(json.loads(details.stdout)["scenes"]["interactions"]["objects"], "map")
    assert inspected["mapFile"] == moved_path and inspected["name"] == "Instance name", details.stdout
    check = run_cli("validate")
    assert check.returncode == 0, check.stdout
    state_file = root / "moved-map-state.json"
    preview = player(project, executable, font, "--frames", "2", "--expect-scene", "interactions", "--state", state_file)
    assert preview.returncode == 0, preview.stderr
    assert json.loads(state_file.read_text(encoding="utf-8"))["map"] == "map"

    shutil.copyfile(moved, moved.with_name("duplicate-reference.map"))
    check = run_cli("validate")
    preview = player(project, executable, font, "--frames", "2")
    expected = f"Ambiguous Map 2D asset ID: {asset_id}"
    assert check.returncode == preview.returncode == 1 and expected in check.stdout and expected in preview.stderr


def map_instances_in_one_scene(cli, executable, font, root):
    project = root / "Shared map project"
    assets = project / "Assets"
    assets.mkdir(parents=True)
    write_json(project / "project.cnproj", {
        "schema": 1, "name": "Shared map project", "startup": {"scene": "interactions"},
        "scenes": {"interactions": "Assets/room.scene", "menu": "Assets/menu.scene"},
        "inventory": {"layout": "Assets/inventory.ui", "items": {
            "supply": {"name": "Supply", "effect": "heal", "hearts": 1, "stackLimit": 2},
        }},
    })
    (assets / "inventory.ui").write_text('<rml version="2" role="rpg" input="modal"><body><div/></body></rml>',
                                         encoding="utf-8")
    (assets / "menu.rml").write_text('<rml><body><button id="resume" onclick="continue">Continue</button></body></rml>',
                                    encoding="utf-8")
    write_json(assets / "menu.scene", {"schema": 1, "id": "menu", "name": "Menu", "objects": [
        {"id": "menu-ui", "type": "Interface", "asset": "Assets/menu.rml"},
    ]})

    def trigger(identifier, action):
        return {"id": identifier, "type": "Trigger", "x": 72, "y": 72, "reach": 128, "on_interaction": [action]}

    def portal(destination):
        return trigger(f"to-{destination}", {"type": "load_scene", "target": "interactions",
                                               "map": destination, "spawn": "entry"})

    write_json(assets / "shared.map", {"schema": 2, "format": "cnovels-map", "assetId": "shared-room", "object": {
        "id": "resource-root", "type": "Map2D", "tileGrid": {"width": 20, "height": 20, "tilewidth": 16, "tileheight": 16},
        "children": [
            {"id": "emitter", "type": "Object", "audioSource": {"enabled": False}},
            trigger("switch", {"type": "set_audio_enabled", "target": "emitter", "value": True}),
            {"id": "supplies", "type": "Object", "x": 72, "y": 80, "itemPickup": {"item": "supply", "reach": 128}},
            portal("east"), portal("west"), portal("resource-root"),
        ],
    }})

    def instance(identifier, name, grid_width, spawn):
        return {"id": identifier, "type": "Map2D", "mapFile": "Assets/shared.map", "mapAssetId": "shared-room",
                "mapInstance": {"name": name, "gridWidth": grid_width, "spawnPoints": {"entry": spawn}}}

    write_json(assets / "room.scene", {"schema": 1, "id": "interactions", "name": "Two map instances", "defaultMap": "west",
                                      "objects": [instance("west", "West Room", 1, [48, 64]),
                                                  instance("east", "East Room", 4, [112, 96])]})
    check = subprocess.run([sys.executable, cli, "validate", project], capture_output=True, text=True)
    assert check.returncode == 0, check.stdout
    inspection = subprocess.run([sys.executable, cli, "inspect", project], capture_output=True, text=True, check=True)
    west, east = json.loads(inspection.stdout)["scenes"]["interactions"]["objects"]
    assert (west["name"], west["gridWidth"], east["name"], east["gridWidth"]) == ("West Room", 1, "East Room", 4)
    prefix = "@map:4:east:"
    assert find_object(east["children"], prefix + "switch")["on_interaction"][0]["target"] == prefix + "emitter"

    state_file = root / "instance-state.json"
    save_file = root / "instance-save.json"

    def run(*interactions):
        args = [argument for identifier in interactions for argument in ("--interact", identifier)]
        return player(project, executable, font, "--map", "west", "--spawn", "entry", "--frames", "2",
                      "--state", state_file, "--save", save_file, *args)

    def state(*interactions):
        result = run(*interactions)
        assert result.returncode == 0, result.stderr
        return json.loads(state_file.read_text(encoding="utf-8"))

    west_state = state("switch", "supplies")
    assert west_state["player"] == [48, 64] and west_state["audioSources"]["emitter"]["enabled"], west_state
    assert west_state["inventory"]["picked"]["interactions"] == ["supplies"]
    path = ("switch", "supplies", "to-east")
    arrival = state(*path)
    assert arrival["map"] == "east" and arrival["player"] == [112, 96], arrival
    assert not arrival["audioSources"][prefix + "emitter"]["enabled"] and "emitter" not in arrival["audioSources"]

    visited = state(*path, prefix + "to-resource-root", prefix + "switch", prefix + "supplies")
    assert visited["map"] == "east" and visited["player"] == [112, 96] and visited["audioSources"][prefix + "emitter"]["enabled"]
    assert set(visited["inventory"]["picked"]["interactions"]) == {"supplies", prefix + "supplies"}
    assert visited["inventory"]["slots"][0]["count"] == 2, visited["inventory"]
    resumed = player(project, executable, font, "--scene", "menu", "--activate", "resume", "--save", save_file,
                     "--expect-scene", "interactions", "--state", state_file, "--frames", "2")
    assert resumed.returncode == 0, resumed.stderr
    restored = json.loads(state_file.read_text(encoding="utf-8"))
    assert restored["map"] == "east" and restored["inventory"] == visited["inventory"], restored
    retry = run(*path, prefix + "supplies", prefix + "to-west", "supplies")
    assert retry.returncode == 1 and "Object unavailable or out of reach: supplies" in retry.stderr, retry.stderr


def map_migration(cli, root):
    source = root / "Legacy maps"
    assets = source / "Assets"
    assets.mkdir(parents=True)
    manifest = {"schema": 1, "name": "Legacy maps", "startup": {"scene": "interactions"},
                "scenes": {"interactions": "Assets/inline.scene", "bound": "Assets/bound.scene"}}
    write_json(source / "project.cnproj", manifest)
    geometry = {"id": "room", "type": "Map2D", "name": "Room", "gridWidth": 4,
                "tileGrid": {"width": 20, "height": 20, "tilewidth": 16, "tileheight": 16}}
    inline = assets / "inline.scene"
    write_json(inline, {"schema": 1, "id": "interactions", "name": "Inline", "objects": [geometry],
                        "defaultMap": "room"})
    legacy_asset = assets / "existing.map"
    write_json(legacy_asset, {"schema": 2, "format": "cnovels-map", "object": geometry})
    write_json(assets / "bound.scene", {"schema": 1, "id": "bound", "name": "Bound", "objects": [
        {"id": "room", "type": "Map2D", "mapFile": "Assets/existing.map"},
    ]})

    def run(command, project, *args):
        result = subprocess.run([sys.executable, cli, command, project, *args], capture_output=True, text=True, check=True)
        return json.loads(result.stdout)

    before = (inline.read_bytes(), legacy_asset.read_bytes())
    plan = run("migrate-maps", source)
    assert plan["changedScenes"] == 2 and plan["createdMapResources"] == plan["updatedMapResources"] == 1, plan
    target = root / "Migrated maps"
    result = run("migrate-maps", source, "--output", target)
    assert result["files"] == plan["files"] and before == (inline.read_bytes(), legacy_asset.read_bytes())
    inspection = run("inspect", target)["scenes"]
    for scene in inspection.values():
        room = scene["objects"][0]
        data = json.loads((target / room.pop("mapFile")).read_text(encoding="utf-8"))
        assert data["assetId"] == room.pop("mapAssetId") and room == geometry, room
    assert run("migrate-maps", target)["files"] == []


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

        scene = {"schema": 1, "id": "interactions", "name": "Mapless mechanic", "objects": [
            {"id": "top-down", "type": "TopDownMechanic", "tileSize": 16, "children": [
                {"id": "camera", "type": "Camera", "width": 640, "height": 360},
                {"id": "player", "type": "Player", "x": 48, "y": 64},
                {"id": "map-items", "type": "MapItems", "children": []},
            ]},
            {"id": "hud", "type": "Interface", "asset": "Assets/UI/hud.ui"},
        ]}
        write_json(path, scene)
        check = subprocess.run([sys.executable, cli, "validate", project], capture_output=True, text=True)
        assert check.returncode == 0, check.stdout
        state_file = root / "mapless-state.json"
        preview = player(project, executable, font, "--frames", "2", "--expect-scene", "interactions",
                         "--state", state_file)
        assert preview.returncode == 0, preview.stderr
        state = json.loads(state_file.read_text(encoding="utf-8"))
        assert state["map"] == "" and state["camera"] == [640, 360], state
        moved_map_resource(cli, project, executable, font, root, path, original)
        map_instances_in_one_scene(cli, executable, font, root)
        map_migration(cli, root)


if __name__ == "__main__":
    main(*sys.argv[1:])
