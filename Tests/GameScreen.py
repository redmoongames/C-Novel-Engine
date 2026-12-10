"""Exercise authored and inherited Game Screens through preparation and Player."""

import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def write_json(path, data):
    path.write_text(json.dumps(data), encoding="utf-8")


def layout(path, color, body, modal=False):
    mode = "modal" if modal else "overlay"
    path.write_text(f'<rml version="2" role="rpg" input="{mode}">'
                    '<head><style>body { width: 100%; height: 100%; margin: 0; '
                    f'background-color: {color}; }} button {{ width: 90px; height: 32px; }}'
                    f' </style></head><body>{body}</body></rml>', encoding="utf-8")


def layer(kind, target):
    return {"kind": kind, "object": target}


def make_project(root):
    assets = root / "Assets"
    assets.mkdir(parents=True)
    manifest = {"schema": 1, "name": "Game Screen", "packageName": "cne-game-screen-test",
                "startup": {"scene": "world"}, "scenes": {"world": "Assets/world.scene", "menu": "Assets/menu.scene",
                                                             "story": "Assets/story.scene"},
                "pauseMenu": "Assets/system-pause.ui", "inventory": {"layout": "Assets/inventory.ui", "items": {}}}
    write_json(root / "project.cnproj", manifest)
    layout(assets / "hud.ui", "#e02020", '<button id="open" data-action="open_ui pause">Open</button>'
           '<button id="go-menu" data-action="load_scene menu">Menu</button>')
    layout(assets / "pause.ui", "#20e020", '<button id="close" data-action="close_ui self">Close</button>', True)
    layout(assets / "menu.ui", "#2020e0", '<button id="play" data-action="load_scene world">Play</button>')
    layout(assets / "system-pause.ui", "#e0e020", '<button id="resume" data-action="pause.resume">Resume</button>', True)
    layout(assets / "inventory.ui", "#20e0e0", "<div>Inventory</div>", True)
    (assets / "story.novel").write_text('label start:\n    "A scene over the world."\n', encoding="utf-8")
    world = {"schema": 1, "id": "world", "objects": [
        {"id": "map", "type": "Map2D", "tileGrid": {"width": 30, "height": 17, "tilewidth": 16, "tileheight": 16}},
        {"id": "main", "type": "Object", "camera": {"width": 320, "height": 180}},
        {"id": "other", "type": "Object", "camera": {"width": 640, "height": 360}},
        {"id": "hud", "type": "Interface", "asset": "Assets/hud.ui", "canvas": {"order": 30}},
        {"id": "pause", "type": "Interface", "asset": "Assets/pause.ui", "canvas": {"openOnStart": False, "order": -10}},
    ], "gameScreen": {"layers": [layer("camera", "main"), layer("canvas", "hud"), layer("canvas", "pause")]}}
    write_json(assets / "world.scene", world)
    write_json(assets / "menu.scene", {"schema": 1, "id": "menu", "objects": [
        {"id": "menu-ui", "type": "Interface", "asset": "Assets/menu.ui"},
    ], "gameScreen": {"layers": [layer("canvas", "menu-ui")]}})
    write_json(assets / "story.scene", {"schema": 1, "id": "story", "backgroundScene": "world", "objects": [
        {"id": "story-ui", "type": "VisualNovel", "asset": "Assets/story.novel", "mode": "fullscreen", "autoplay": True},
    ], "gameScreen": {"layers": []}})
    return world


def pixel_color(path, x, y):
    data = path.read_bytes()
    offset = struct.unpack_from("<I", data, 10)[0]
    width, height = struct.unpack_from("<ii", data, 18)
    bits = struct.unpack_from("<H", data, 28)[0]
    assert bits in (24, 32), bits
    stride = ((width * bits + 31) // 32) * 4
    x %= width
    y %= abs(height)
    row = height - y - 1 if height > 0 else y
    start = offset + row * stride + x * (bits // 8)
    return tuple(reversed(data[start:start + 3]))


def corner_color(path):
    return pixel_color(path, -11, -11)


def main(executable, prepare, font):
    with tempfile.TemporaryDirectory(prefix="cne-game-screen-") as temporary:
        root = Path(temporary)
        project = root / "project"
        world = make_project(project)
        scene = project / "Assets/world.scene"
        state = root / "state.json"
        shot = root / "shot.bmp"

        def run(*options, error=None):
            result = subprocess.run([executable, "--project", project, "--font", font, "--frames", "2",
                                     "--state", state, "--shot", shot, *options], capture_output=True, text=True)
            if error is not None:
                assert result.returncode == 1 and error in result.stderr, result.stderr
                return None
            assert result.returncode == 0, result.stderr
            return json.loads(state.read_text())

        def check(error=None):
            result = subprocess.run([prepare, project / "project.cnproj"], capture_output=True, text=True)
            data = json.loads(result.stdout)
            if error is None:
                assert data["ok"], data
            else:
                assert not data["ok"] and error in result.stdout, data
            return data

        assert check()["incoming"]["sceneObjects"]["world"]["main"][0]["index"] == 0
        initial = run()
        assert initial["camera"] == [320, 180] and initial["openCanvases"] == ["hud"], initial
        assert corner_color(shot) == (224, 32, 32), corner_color(shot)
        assert initial["world2d"] is not None and run("--activate", "go-menu")["world2d"] is None
        modal = run("--activate", "open")
        assert modal["openCanvases"] == ["hud", "pause"] and corner_color(shot) == (32, 224, 32), modal
        run("--activate", "open", "--input", "activate:open", error="Canvas button not found or blocked")
        for dismiss in ("key:Escape", "pad:start", "activate:close"):
            closed = run("--activate", "open", "--input", dismiss, "--window-size", "713x512")
            assert closed["openCanvases"] == ["hud"] and corner_color(shot) == (224, 32, 32), closed
        assert run("--input", "key:Escape")["pauseMenuOpen"] and corner_color(shot) == (224, 224, 32)
        assert run("--input", "key:Tab")["inventoryOpen"] and corner_color(shot) == (32, 224, 224)
        story = run("--scene", "story")
        assert story["map"] == "" and story["novelText"] == "A scene over the world.", story

        preview = root / "preview"
        preview.mkdir()
        write_json(preview / "input-0.json", [
            {"kind": kind, "x": 12, "y": 12, "button": 1} for kind in ("press", "release")
        ])
        mouse = run("--preview", preview, "--embedded-preview", "1", "--window-size", "713x512", "--input", "key:F1")
        assert mouse["openCanvases"] == ["hud", "pause"], mouse

        reordered = [layer("camera", "main"), layer("canvas", "pause"), layer("canvas", "hud")]
        write_json(scene, {**world, "gameScreen": {"layers": reordered}})
        assert run("--activate", "open")["openCanvases"] == ["pause", "hud"]
        assert corner_color(shot) == (224, 32, 32)
        assert run("--activate", "open", "--input", "key:Escape")["openCanvases"] == ["hud"]

        covered = [layer("canvas", "pause"), layer("camera", "main"), layer("canvas", "hud")]
        write_json(scene, {**world, "gameScreen": {"layers": covered}})
        assert run("--activate", "open", "--input", "activate:open")["openCanvases"] == ["pause", "hud"]
        assert corner_color(shot) == (224, 32, 32)

        split = [layer("camera", "main"), layer("canvas", "hud"),
                 {**layer("camera", "other"), "viewport": [0.5, 0, 0.5, 0.5]},
                 {**layer("canvas", "pause"), "targetCamera": "other"}]
        write_json(scene, {**world, "gameScreen": {"layers": split}})
        check()
        dual = run("--ticks", "10")
        assert dual["cameraPasses"] == 2 and dual["world2d"]["ticks"] == 10, dual
        assert pixel_color(shot, 700, 80) != (224, 32, 32) and corner_color(shot) == (224, 32, 32)
        run("--activate", "open")
        assert pixel_color(shot, 700, 80) == (32, 224, 32) and corner_color(shot) == (224, 32, 32)
        write_json(preview / "input-0.json", [
            {"kind": kind, "x": 365, "y": 12, "button": 1} for kind in ("press", "release")
        ])
        clicked = run("--activate", "open", "--input", "key:F1", "--preview", preview,
                      "--embedded-preview", "1", "--window-size", "713x512")
        assert clicked["openCanvases"] == ["hud"], clicked

        manifest_path = project / "project.cnproj"
        manifest = json.loads(manifest_path.read_text())
        write_json(manifest_path, {**manifest, "variables": {"clicked": False}, "interactionHints": True})
        trigger = {"id": "test-trigger", "name": "Interact", "type": "Trigger",
                   "x": 64, "y": 64, "width": 16, "height": 16, "on_interaction": [
                       {"type": "set_variable", "variable": {"scope": "game", "name": "clicked"}, "value": True}]}
        write_json(scene, {**world, "hudSafeArea": [24, 32, 0, 0],
                           "objects": [*world["objects"], trigger], "gameScreen": {"layers": [split[0], split[2]]}})
        click_options = ("--preview", preview, "--embedded-preview", "1", "--window-size", "960x540")
        for y, expected in ((10, False), (97, True)):
            write_json(preview / "input-0.json", [
                {"kind": kind, "x": 601, "y": y, "button": 1} for kind in ("press", "release")
            ])
            actual = run(*click_options)["gameVariables"]["clicked"]
            assert actual is expected, (y, expected, actual)
        hint_color = pixel_color(shot, 508, 250)
        write_json(manifest_path, {**manifest, "variables": {"clicked": False}})
        run("--window-size", "960x540")
        assert pixel_color(shot, 508, 250) != hint_color

        trigger_pixel = (601, 97)
        baseline = pixel_color(shot, *trigger_pixel)
        outside = pixel_color(shot, 20, 20)
        show_geometry = ("--window-size", "960x540", "--debug-console", "--input", "debug:map_geometry")
        geometry = run(*show_geometry)
        assert geometry["cameraPasses"] == 2 and geometry["debugResult"] == "Map geometry on", geometry
        assert pixel_color(shot, *trigger_pixel) != baseline and pixel_color(shot, 20, 20) == outside
        hidden = run(*show_geometry, "--input", "debug:map_geometry")
        assert hidden["debugResult"] == "Map geometry off" and pixel_color(shot, *trigger_pixel) == baseline

        write_json(scene, {key: value for key, value in world.items() if key != "gameScreen"})
        write_json(manifest_path, manifest)
        inherited = run("--activate", "open")
        assert inherited["camera"] == [640, 360] and inherited["openCanvases"] == ["hud", "pause"], inherited
        assert corner_color(shot) == (32, 224, 32)
        assert run("--scene", "menu")["map"] == "" and corner_color(shot) == (32, 32, 224)

        for layers, message in (
            ([layer("canvas", "missing")], "references a missing scene object"),
            ([layer("camera", "hud")], "requires an object with Camera"),
            ([layer("camera", "main"), layer("camera", "other")], "adds a second camera"),
            ([layer("canvas", "hud"), layer("canvas", "hud")], "duplicates scene object"),
            ([{**layer("camera", "main"), "viewport": [0.5, 0, 1, 1]}], "requires normalized viewport bounds"),
            ([{**layer("canvas", "hud"), "targetCamera": "missing"}], "targets a missing camera"),
        ):
            write_json(scene, {**world, "gameScreen": {"layers": layers}})
            check(message)
            run(error=message)

        write_json(scene, {**world, "gameScreen": {"layers": [layer("canvas", "hud")]}})
        check("Canvas is missing from Game Screen: pause")
        run("--activate", "open", error="Canvas is missing from Game Screen: pause")


if __name__ == "__main__":
    main(*sys.argv[1:])
