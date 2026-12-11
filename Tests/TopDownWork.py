"""Exercise named input and reusable work interactions through the Player."""

from contextlib import contextmanager
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from PreviewTransport import publish, wait_for


E, J, K, LEFT = 8, 13, 14, 80  # SDL scancodes


class Preview:
    def __init__(self, directory):
        self.directory = directory
        self.packet = 0

    def send(self, *events):
        publish(self.directory / f"input-{self.packet}.json", json.dumps(events))
        self.packet += 1

    def key(self, kind, key=J):
        self.send({"kind": kind, "key": key})

    def state(self, predicate, description):
        def check():
            path = self.directory / "state.json"
            if not path.exists():
                return None
            data = json.loads(path.read_text(encoding="utf-8"))
            return data if predicate(data) else None
        return wait_for(check, description, timeout=6)

    def after(self, state, frames=30):
        return self.state(lambda data: data["frame"] >= state["frame"] + frames, "simulation to advance")

    def control(self, command):
        publish(self.directory / "control", command + "\n")


@contextmanager
def player(binary, project, font, scratch, name, *options):
    directory = scratch / name
    directory.mkdir()
    (directory / "scenes.json").write_text("{}", encoding="utf-8")
    preview = Preview(directory)
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software", SDL_AUDIODRIVER="dummy")
    args = [binary, "--project", project, "--font", font, "--scene", "workshop", "--preview", directory,
            "--embedded-preview", "1", "--window-size", "480x272", "--state", directory / "state.json", *options]
    log_path = directory / "player.log"
    with log_path.open("wb") as log, subprocess.Popen(args, env=env, stdout=subprocess.DEVNULL, stderr=log) as process:
        try:
            preview.state(lambda data: data["frame"] >= 15, "workshop to open")
            yield preview
            preview.control("stop")
            assert process.wait(timeout=5) == 0
        except Exception as error:
            path = directory / "state.json"
            state = json.loads(path.read_text(encoding="utf-8")) if path.exists() else {}
            details = {key: state.get(key) for key in ("player", "playerFacing", "sceneVariables", "animations")}
            raise AssertionError(f"{name}: {error}\n{details}\n{log_path.read_text(encoding='utf-8')[-4000:]}") from error
        finally:
            if process.poll() is None:
                process.kill()


def write(path, data):
    path.write_text(json.dumps(data), encoding="utf-8")


def make_project(tutorial, scratch, name, spawn=(82, 143), blockers=(), closing_barrier=False,
                 competing_marker=False, bench_rotation=0, slow_contact=False):
    project = scratch / name
    shutil.copytree(tutorial, project, ignore=shutil.ignore_patterns(".cnovels", "Output"))
    manifest_path = project / "project.cnproj"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    manifest["input"] = {"keyboard": {"interact": "J", "attack": "K"}}
    write(manifest_path, manifest)
    scene_path = project / manifest["scenes"]["workshop"]
    scene = json.loads(scene_path.read_text(encoding="utf-8"))
    scene["variables"].update(presses=0, releases=0, cancels=0, held=False, barrier=False)
    scene["objects"].insert(0, {"id": "input-probe", "type": "Object", "name": "Input Probe",
                                "script": {"mode": "gameplay", "asset": "Assets/Scripts/input-probe.lua"}})
    children = scene["objects"][-1]["children"]
    hero = next(node for node in children if node["id"] == "player")
    hero["x"], hero["y"] = spawn
    if bench_rotation:
        bench = next(node for node in children if node["id"] == "bench")
        bench["sprite"] = {"rotation": bench_rotation}
    if slow_contact:
        stone = next(node for node in children if node["id"] == "stone")
        stone["animation"]["clips"]["work"]["frames"][0]["seconds"] = 0.8
    if competing_marker:
        marker = next(node for node in children if node["id"] == "cloth")
        marker.update(x=spawn[0], y=spawn[1])
    for index, (x, y) in enumerate(blockers):
        children.append({"id": f"blocker-{index}", "type": "Object", "x": x - 5, "y": y - 5,
                         "width": 10, "height": 10, "collider": True})
    if closing_barrier:
        hero["movement"]["speed"] = 25
        map_path = project / next(node["mapFile"] for node in children if node["type"] == "Map2D")
        map_data = json.loads(map_path.read_text(encoding="utf-8"))
        map_data["object"]["collisionConditions"] = {"101": {"variable": {"scope": "scene", "name": "barrier"}}}
        map_data["object"]["tileGrid"]["layers"].append({"name": "collision", "type": "objectgroup", "objects": [
            {"id": 101, "x": 102, "y": 129, "width": 8, "height": 30}
        ]})
        write(map_path, map_data)
    write(scene_path, scene)
    (project / "Assets/Scripts/input-probe.lua").write_text('''
local probe = {}
function probe:fixed_update(context)
    local action = context.input.action("interact")
    local repeat_read = context.input.action("interact")
    if context.input.action("attack").pressed then return {scene = {barrier = true}} end
    assert(action.pressed == repeat_read.pressed and action.released == repeat_read.released)
    if not action.pressed and not action.released and not action.cancelled and action.held == context.scene.held then return end
    return {scene = {presses = context.scene.presses + (action.pressed and 1 or 0),
                     releases = context.scene.releases + (action.released and 1 or 0),
                     cancels = context.scene.cancels + (action.cancelled and 1 or 0), held = action.held}}
end
return probe
''', encoding="utf-8")
    return project


def variables(preview, **expected):
    return preview.state(lambda state: all(state["sceneVariables"][key] == value for key, value in expected.items()),
                         str(expected))


def main(binary, tutorial, font):
    with tempfile.TemporaryDirectory(prefix="cne-top-down-work-") as temporary:
        scratch = Path(temporary)
        standard = make_project(tutorial, scratch, "standard")
        with player(binary, standard, font, scratch, "input") as preview:
            preview.send({"kind": "down", "key": E}, {"kind": "up", "key": E})
            assert preview.after(variables(preview, presses=0))["sceneVariables"]["presses"] == 0
            preview.send({"kind": "down", "key": J}, {"kind": "up", "key": J})
            tap = variables(preview, presses=1, releases=1, held=False)
            assert tap["player"] == [82, 143] and tap["sceneVariables"]["steps"] == 0
            preview.key("down")
            variables(preview, presses=2, held=True)
            preview.send({"kind": "down", "key": J, "repeat": True}, {"kind": "reset"})
            reset = variables(preview, presses=2, cancels=1, held=False)
            assert preview.after(reset)["sceneVariables"]["steps"] == reset["sceneVariables"]["steps"]
            preview.key("up")
            preview.key("down")
            variables(preview, presses=3, held=True)
            preview.control("pause")
            paused = preview.state(lambda data: data["paused"], "pause")
            preview.control("resume")
            resumed = variables(preview, presses=3, cancels=2, held=False)
            assert preview.after(resumed)["sceneVariables"]["steps"] == paused["sceneVariables"]["steps"]

        with player(binary, standard, font, scratch, "manual") as preview:
            preview.key("down")
            preview.key("down", LEFT)
            moved = preview.state(lambda data: data["player"][0] < 82, "manual movement during approach")
            preview.key("up", LEFT)
            assert preview.after(moved, 45)["sceneVariables"]["steps"] == 0
            preview.key("up")

        barrier = make_project(tutorial, scratch, "barrier", closing_barrier=True)
        with player(binary, barrier, font, scratch, "release-while-walking") as preview:
            preview.key("down")
            walking = preview.state(lambda data: 82 < data["player"][0] < 98, "approach started")
            preview.key("up")
            stopped = preview.after(walking, 45)
            assert stopped["player"][0] < 116 and stopped["sceneVariables"]["steps"] == 0
            assert preview.after(stopped)["player"] == stopped["player"]

        with player(binary, barrier, font, scratch, "blocked-mid-route") as preview:
            preview.key("down")
            preview.state(lambda data: 82 < data["player"][0] < 98, "approach started before barrier closes")
            preview.send({"kind": "down", "key": K}, {"kind": "up", "key": K})
            stopped = variables(preview, barrier=True, notice="The route to the work point is blocked.")
            assert stopped["player"][0] < 116 and stopped["sceneVariables"]["steps"] == 0

        slow = make_project(tutorial, scratch, "slow", spawn=(116, 143), slow_contact=True)
        with player(binary, slow, font, scratch, "pause-before-contact") as preview:
            preview.key("down")
            windup = preview.state(lambda data: data["animations"]["stone"]["clip"] == "work", "start of swing")
            assert windup["sceneVariables"]["energy"] == 20
            preview.control("pause")
            preview.state(lambda data: data["paused"], "pause before contact")
            preview.control("resume")
            resumed = variables(preview, cancels=1, held=False)
            assert preview.after(resumed, 60)["sceneVariables"]["steps"] == 0

        with player(binary, standard, font, scratch, "no-tool") as preview:
            preview.key("down")
            first = variables(preview, stone_hits=1)
            assert first["player"] == [116, 143] and first["playerFacing"] == [1, 0]
            preview.key("up")
            stopped = preview.after(first, 45)
            assert stopped["sceneVariables"]["stone_hits"] <= 2
            preview.key("down")
            stopped = variables(preview, stone_hits=3, notice="A polishing cloth is required.")
            assert stopped["sceneVariables"]["energy"] == 17

        alternate = make_project(tutorial, scratch, "alternate", blockers=((116, 143),))
        with player(binary, alternate, font, scratch, "alternate-point", "--debug-console", "--input",
                    "debug:give workshop-bag polishing-cloth") as preview:
            preview.key("down")
            done = variables(preview, stone_hits=3, polished=True)
            assert done["player"] != [116, 143] and done["sceneVariables"]["energy"] == 16

        blocked = make_project(tutorial, scratch, "blocked", blockers=((116, 143), (169, 144), (142, 169)),
                               competing_marker=True)
        with player(binary, blocked, font, scratch, "all-blocked") as preview:
            preview.key("down")
            denied = variables(preview, notice="No work point is reachable.")
            assert denied["player"] == [82, 143] and denied["sceneVariables"]["energy"] == 20
            assert not denied["sceneVariables"]["picked"]

        bench = make_project(tutorial, scratch, "bench", spawn=(252, 178))
        with player(binary, bench, font, scratch, "second-object") as preview:
            preview.key("down")
            done = variables(preview, assembled=2, stone_hits=0)
            assert done["player"] == [240, 185] and done["playerFacing"] == [0, -1]
            preview.key("up")

        rotated = make_project(tutorial, scratch, "rotated", spawn=(216, 171), bench_rotation=90)
        with player(binary, rotated, font, scratch, "rotated-work-point") as preview:
            preview.key("down")
            done = variables(preview, assembled=1, stone_hits=0)
            assert done["player"] == [198, 143] and done["playerFacing"] == [1, 0]

        cloth = make_project(tutorial, scratch, "cloth", spawn=(78, 217))
        with player(binary, cloth, font, scratch, "ordinary-interaction") as preview:
            preview.send({"kind": "down", "key": J}, {"kind": "up", "key": J})
            variables(preview, picked=True, steps=0)

        checkpoint = scratch / "workshop-save.json"
        with player(binary, standard, font, scratch, "save-during-transition", "--save", checkpoint) as preview:
            preview.key("down")
            variables(preview, stone_stage="settling", stone_hits=3, steps=3)
            preview.control("pause")
            preview.state(lambda data: data["paused"], "pause during the stage transition")
        saved = json.loads(checkpoint.read_text(encoding="utf-8"))
        assert saved["scenes"]["workshop"]["stone_stage"] == "settling"
        with player(binary, standard, font, scratch, "resume-transition", "--scene", "narrative_menu",
                    "--save", checkpoint, "--activate", "resume-tutorial") as preview:
            resumed = variables(preview, stone_stage="polishing", stone_hits=3, steps=3, held=False)
            assert preview.after(resumed)["sceneVariables"]["energy"] == 17


if __name__ == "__main__":
    main(*(Path(argument).resolve() for argument in sys.argv[1:]))
