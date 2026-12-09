"""Exercise Player scene admission and state projection through actual actions."""

import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import wave


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def write(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False), encoding="utf-8")


def legacy_default_profile(player, tutorial, font, scratch):
    project = scratch / "Legacy"
    shutil.copytree(tutorial, project, ignore=shutil.ignore_patterns(".cnovels", "Output"))
    manifest_path = project / "project.cnproj"
    manifest = read(manifest_path)
    manifest.pop("packageName")
    manifest.pop("saveMenu")
    write(manifest_path, manifest)
    scene_path = project / manifest["scenes"][manifest["startup"]["scene"]]
    scene = read(scene_path)
    scene["objects"].append({"id": "test-exit", "type": "Interface", "asset": "Assets/UI/test-exit.rml"})
    write(scene_path, scene)
    (project / "Assets/UI/test-exit.rml").write_text(
        '<rml><body><button id="quit-test" onclick="quit">Quit</button></body></rml>', encoding="utf-8")
    profiles = project / ".cnovels/PlayerProfile"

    def launch(source, filename):
        result = subprocess.run([player, "--project", source, "--font", font, "--activate", "quit-test"],
                                stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, timeout=10)
        assert result.returncode == 0, result.stderr
        checkpoint = read(profiles / filename / "save.json")
        assert checkpoint["saveVersion"] == 1 and "gameId" not in checkpoint, checkpoint
        assert checkpoint["scene"] == "yard" and checkpoint["map"] == "yard-map", checkpoint

    launch(project, manifest_path.name)
    launch(manifest_path, manifest_path.name)
    assert sorted(path.name for path in profiles.iterdir()) == [manifest_path.name]

    alternate = project / "alternate.cnproj"
    write(alternate, manifest)
    launch(alternate, alternate.name)
    assert sorted(path.name for path in profiles.iterdir()) == [alternate.name, manifest_path.name]


def camera_roles(run, yard_path, mapless_path):
    def camera(identifier, width, height):
        return {"id": identifier, "type": "Object", "camera": {"width": width, "height": height}}

    def expect(path, scene, map_id, size):
        write(path, scene)
        snapshot, _ = run("--scene", scene["id"])
        assert snapshot["scene"] == scene["id"] and snapshot["map"] == map_id, snapshot
        assert snapshot["camera"] == size, snapshot

    yard = read(yard_path)
    mechanic = next(obj for obj in yard["objects"] if obj["id"] == "top-down")
    owned = next(obj for obj in mechanic["children"] if obj["id"] == "camera")
    owned["camera"].update(width=602, height=326)
    group = {"id": "cameras", "type": "Group", "children": [camera("group-camera", 638, 318)]}
    external = camera("root-camera", 704, 376)
    foreign = {"id": "other-mechanic", "type": "TopDownMechanic", "tileSize": 16,
               "children": [camera("other-camera", 846, 438)]}
    yard["objects"].extend((group, external, foreign))

    mechanic.pop("mainCamera")
    expect(yard_path, yard, "yard-map", [602, 326])
    mechanic["mainCamera"] = "root-camera"
    expect(yard_path, yard, "yard-map", [704, 376])
    mechanic["mainCamera"] = "group-camera"
    expect(yard_path, yard, "yard-map", [638, 318])
    group["enabled"] = False
    expect(yard_path, yard, "yard-map", [480, 270])
    mechanic["mainCamera"] = "other-camera"
    expect(yard_path, yard, "yard-map", [480, 270])

    group["enabled"] = True
    mapless = read(mapless_path)
    mapless["objects"].extend((group, external, {
        "id": "mapless-mechanic", "type": "TopDownMechanic", "tileSize": 16,
        "children": [owned], "mainCamera": "group-camera",
    }))
    expect(mapless_path, mapless, "", [638, 318])
    mapless["objects"][-1]["mainCamera"] = "camera"
    expect(mapless_path, mapless, "", [704, 376])


def main(player, tutorial, font):
    with tempfile.TemporaryDirectory(prefix="cne-runtime-transactions-") as temporary:
        scratch = Path(temporary)
        legacy_default_profile(player, tutorial, font, scratch)
        project = scratch / "Project"
        shutil.copytree(tutorial, project, ignore=shutil.ignore_patterns(".cnovels", "Output"))
        assets = project / "Assets"
        manifest_path = project / "project.cnproj"
        manifest = read(manifest_path)
        manifest["variables"] = {"upgraded": False, "switch_on": False, "routed": False, "cleared": False, "orbs": 0}
        manifest["playerUpgrades"] = {"extraHeart": "upgraded"}
        manifest["scenes"].update(bad="Assets/Scenes/bad.scene", redirect="Assets/Scenes/redirect.scene",
                                  destination="Assets/Scenes/destination.scene")
        write(manifest_path, manifest)
        for scene, source in {
            "bad": 'return {on_start=function() return {game={switch_on=7}} end}',
            "redirect": 'return {on_start=function() return {game={routed=true},load_scene="destination"} end}',
        }.items():
            path = f"Assets/Scripts/{scene}.lua"
            (project / path).write_text(source, encoding="utf-8")
            write(assets / f"Scenes/{scene}.scene", {"schema": 1, "id": scene, "objects": [
                {"id": "controller", "type": "Object", "script": {"asset": path, "mode": "gameplay"}},
            ]})
        write(assets / "Scenes/destination.scene", {"schema": 1, "id": "destination", "objects": []})

        with wave.open(str(assets / "tone.wav"), "wb") as clip:
            clip.setparams((1, 2, 24000, 0, "NONE", "not compressed"))
            clip.writeframes(bytes(48000))
        yard_path = assets / "Scenes/yard.scene"
        yard = read(yard_path)
        yard["objects"].extend([
            {"id": "room-tone", "type": "Object", "audioSource": {
                "asset": "Assets/tone.wav", "playOnAwake": True, "loop": True}},
            {"id": "bad-exit", "type": "Trigger", "x": 96, "y": 184, "on_interaction": [
                {"type": "set_variable", "variable": {"scope": "game", "name": "switch_on"}, "value": True},
                {"type": "load_scene", "target": "bad"},
            ]},
        ])
        write(yard_path, yard)
        state = scratch / "state.json"
        autosave = scratch / "auto.json"
        slot = scratch / "auto.json.profile/Saves/slot-1.json"
        slot.parent.mkdir(parents=True)

        def run(*options, inputs=(), frames=1):
            events = [argument for event in inputs for argument in ("--input", event)]
            result = subprocess.run([player, "--project", project, "--font", font, "--frames", str(frames),
                                     "--state", state, "--save", autosave, *options, *events],
                                    stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, timeout=10)
            assert result.returncode == 0, result.stderr
            return read(state), result.stderr

        baseline, _ = run()
        candidate = read(autosave)
        assert candidate["saveVersion"] == 1 and candidate["gameId"] == manifest["packageName"], candidate
        candidate.update(health=6, caption="Runtime transaction")
        candidate["game"]["upgraded"] = True
        write(slot, candidate)
        load_slot = ("key:Escape", "activate:load-game", "activate:slot-1")
        restored, _ = run(inputs=load_slot)
        assert restored["health"] == 6 and restored["combat"]["lives"] == 6, restored
        assert restored["gameVariables"]["upgraded"] and restored["menu"] == "", restored

        legacy = {key: value for key, value in candidate.items() if key not in ("gameId", "saveVersion")}
        write(slot, legacy)
        restored, _ = run(inputs=load_slot)
        assert restored["gameVariables"]["upgraded"] and restored["health"] == 6, restored

        write(slot, {**candidate, "gameId": "another-game"})
        foreign, diagnostics = run(inputs=load_slot)
        assert "another game" in diagnostics and foreign["menu"] == "load", (foreign, diagnostics)
        assert foreign["gameVariables"] == baseline["gameVariables"], foreign

        write(slot, {**candidate, "saveVersion": 2})
        future, diagnostics = run(inputs=load_slot)
        assert "Unsupported game save version" in diagnostics and future["menu"] == "load", (future, diagnostics)
        assert future["gameVariables"] == baseline["gameVariables"], future

        # A valid combat envelope with a malformed actor fails beyond JSON header validation.
        candidate["mapState"]["scenes"]["yard"] = {"yard-map": {"combat": {
            "version": 1, "actors": {"patrol": {"dead": True, "y": 66}}, "spawners": {},
        }}}
        write(slot, candidate)
        original_slot = slot.read_bytes()
        rejected, diagnostics = run(inputs=load_slot)
        assert "Could not continue" in diagnostics and rejected["menuNotice"], (rejected, diagnostics)
        assert rejected["menu"] == "load" and rejected["pauseMenuOpen"], rejected
        for field in ("scene", "map", "player", "doors", "gameVariables", "health", "combat"):
            assert rejected[field] == baseline[field], (field, baseline, rejected)
        assert rejected["audioSources"]["room-tone"]["playing"] and slot.read_bytes() == original_slot, rejected

        rejected, diagnostics = run(inputs=("interact:bad-exit",))
        assert "Could not transition" in diagnostics and "Variable type mismatch" in diagnostics, diagnostics
        assert rejected["scene"] == "yard" and not rejected["gameVariables"]["switch_on"], rejected
        assert rejected["audioSources"]["room-tone"]["playing"] and not read(autosave)["game"]["switch_on"], rejected
        redirected, _ = run("--scene", "redirect")
        assert redirected["scene"] == "destination" and redirected["gameVariables"]["routed"], redirected

        # Nothing moves the player here. The combat flag alone changes the door and emitter.
        yard["combatClearedFlag"] = "cleared"
        yard["objects"][2]["children"][1]["player"]["orientation"] = "left"
        condition = {"scope": "game", "name": "cleared"}
        yard["objects"].append({"id": "clear-tone", "type": "Object", "audioSource": {
            "asset": "Assets/tone.wav", "playOnAwake": True, "loop": True, "enabledWhen": condition}})
        write(yard_path, yard)
        map_path = assets / "Maps/yard.map"
        resource = read(map_path)
        resource["object"]["children"][2].update(x=80, y=184, health={"max": 1}, loot={"orbs": 2, "chance": 0.5})
        resource["object"]["children"].append({"id": "clear-door", "type": "Door2D", "x": 224, "y": 160,
                                                   "widthCells": 2, "openWhen": condition})
        write(map_path, resource)
        cleared, _ = run(inputs=("strike",), frames=6)
        assert cleared["player"] == [96, 184] and cleared["gameVariables"]["cleared"], cleared
        assert cleared["doors"]["clear-door"] and cleared["audioSources"]["clear-tone"]["playing"], cleared

        (assets / "Scripts/clock.lua").write_text(
            'return {fixed_update=function(self, context) '
            'return {scene={ticks_seen=context.scene.ticks_seen+1}} end}', encoding="utf-8")
        clock = {"id": "clock", "type": "Object", "script": {"asset": "Assets/Scripts/clock.lua", "mode": "gameplay"}}
        yard["variables"]["ticks_seen"] = 0
        yard["objects"].append(clock)
        write(yard_path, yard)

        def exact_ticks(label, frames, inputs=()):
            preview = scratch / label
            preview.mkdir()
            write(preview / "input-0.json", [{"kind": "down", "key": 26}])  # SDL_SCANCODE_W
            snapshot, _ = run("--ticks", "24", "--seed", "42", "--preview", preview,
                              "--embedded-preview", "1", frames=frames, inputs=inputs)
            return snapshot

        sparse = exact_ticks("sparse-frames", 2, inputs=("strike",))
        dense = exact_ticks("dense-frames", 24, inputs=("strike",))
        assert sparse["player"] == dense["player"] and sparse["player"][1] < 184, (sparse, dense)
        assert sparse["sceneVariables"]["ticks_seen"] == dense["sceneVariables"]["ticks_seen"] == 24, (sparse, dense)
        assert sparse["combat"]["progress"] == dense["combat"]["progress"], (sparse, dense)
        assert sparse["gameVariables"] == dense["gameVariables"] and sparse["gameVariables"]["cleared"], (sparse, dense)

        yard["objects"][1]["canvas"] = {"input": "modal"}
        write(yard_path, yard)
        modal = exact_ticks("modal-map", 2, inputs=("activate:build-barricade",))
        assert modal["player"] == [96, 184] and modal["sceneVariables"]["ticks_seen"] == 0, modal
        assert modal["mapObjects"]["barricade"] == [224, 96], modal

        write(assets / "Scenes/destination.scene", {"schema": 1, "id": "destination", "variables": {"ticks_seen": 0},
              "objects": [clock, {"id": "focus", "type": "Interface", "asset": "Assets/UI/pause.ui"}]})
        mapless, _ = run("--scene", "destination", "--ticks", "24", "--seed", "42")
        assert mapless["map"] == "" and mapless["sceneVariables"]["ticks_seen"] == 24, mapless
        camera_roles(run, yard_path, assets / "Scenes/destination.scene")


if __name__ == "__main__":
    main(*sys.argv[1:])
