"""Exercise the public Agent CLI against separate Studio and Player processes."""

import base64
import contextlib
import json
import os
from pathlib import Path
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import uuid
import zlib


CLI, STUDIO, PLAYER, STARTER, TUTORIALS, DEMO = map(Path, sys.argv[1:])
EXERCISED = set()


def call(command, project, *arguments, code=None, env=None):
    process = subprocess.run(
        [sys.executable, CLI, command, project, *map(str, arguments)],
        capture_output=True, text=True, timeout=16, env=env,
    )
    try:
        result = json.loads(process.stdout)
    except ValueError as error:
        raise AssertionError((process.args, process.stdout, process.stderr)) from error
    expected = 0 if code is None else 1
    assert process.returncode == expected and result["ok"] == (expected == 0), (process.args, result)
    if code is not None:
        assert result["code"] == code, (process.args, result)
    return result


def agent(project, action, *arguments, data=None, code=None):
    EXERCISED.add(action)
    if data is not None:
        arguments = (*arguments, "--json", json.dumps(data))
    return call("agent", project, action, *arguments, code=code)


def wait_for(predicate, description):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(0.08)
    raise AssertionError(f"Timed out waiting for {description}")


def capture_ui(project, name, point=None):
    options = {} if point is None else {"point": point}
    capture = agent(project, "inspect-ui", data=options)["captureId"]
    frame = wait_for(lambda: (reply if (reply := agent(project, "inspect-ui", data={"captureId": capture}))["ready"]
                              else None), "Canvas tree and matching PNG")
    path = Path(frame["path"])
    assert path.read_bytes().startswith(b"\x89PNG")
    if output := os.environ.get("CNOVELS_UI_VERIFICATION"):
        artifacts = Path(output)
        artifacts.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, artifacts / f"{name}.png")
        (artifacts / f"{name}.json").write_text(json.dumps(frame["ui"], indent=2), encoding="utf-8")
    return frame


def canvas_elements(frame):
    def elements(node):
        yield node
        for child in node["children"]:
            yield from elements(child)

    return [node for doc in frame["ui"]["documents"] for node in elements(doc["tree"])]


def preview_input(frame, sequence, events):
    session = Path(frame["path"]).parent
    pending = session / f".test-input-{sequence}"
    pending.write_text(json.dumps(events), encoding="utf-8")
    pending.replace(session / f"input-{sequence}.json")


@contextlib.contextmanager
def studio(project, scene):
    with tempfile.TemporaryFile() as log:
        process = subprocess.Popen([STUDIO, "--project", project, "--scene", scene], stdout=log, stderr=log)
        try:
            wait_for(lambda: (agent(project, "status")["studio"] or {}).get("pid") == process.pid, "Studio")
            yield process
        except Exception:
            log.seek(0)
            print(log.read().decode(errors="replace")[-3000:], file=sys.stderr)
            raise
        finally:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=8)


def assert_session(project, process):
    current = agent(project, "status")["studio"]
    session = current["session"]
    alternate = project / "Alternate.cnproj"
    shutil.copyfile(project / "project.cnproj", alternate)
    assert agent(alternate, "status")["studio"] is None
    agent(alternate, "document", code="studio.offline")
    second = subprocess.run([STUDIO, "--project", project], capture_output=True, text=True, timeout=10)
    assert second.returncode == 1 and "already open" in second.stderr, second
    assert agent(project, "document")["state"]["pid"] == process.pid
    key = uuid.uuid4().hex
    args = ("--session", session, "--request-id", key)
    data = {"type": "Object", "name": "Timeout object", "id": "timeout-object"}
    if os.name == "posix":
        process.send_signal(signal.SIGSTOP)
        try:
            first = agent(project, "add", *args, "--timeout", "0", data=data, code="request.timeout")
            assert first["requestState"] == "queued", first
        finally:
            process.send_signal(signal.SIGCONT)
    first = agent(project, "add", *args, data=data)
    assert first["node"] == "timeout-object"
    assert first == agent(project, "add", *args, data=data) == agent(project, "result", *args)
    agent(project, "add", *args, data={**data, "name": "Different"}, code="request.id_conflict")
    agent(alternate, "result", *args, code="studio.session_not_found")
    return session


def assert_edits(project):
    scene = agent(project, "create-scene", data={"id": "other", "name": "Scene without a map"})
    assert scene["scene"] == "other"
    read = agent(project, "document", "--scene", "other")
    assert read["source"] == "disk" and read["state"]["scene"] == "startup", read
    agent(project, "add", "--scene", "other", data={"type": "Object", "id": "empty-object"})
    assert agent(project, "document", "--scene", "other", "--node", "empty-object")["node"]["type"] == "Object"
    agent(project, "open", "--scene", "other")
    agent(project, "open", "--scene", "startup")
    agent(project, "add", "--scene", "other", data={"type": "Object", "id": "temporary"})
    delete = agent(project, "delete", "--scene", "other", "--node", "temporary")
    assert not delete["applied"] and delete["state"]["scene"] == "startup"
    assert agent(project, "delete", "--scene", "other", "--node", "temporary",
                 "--confirm", delete["confirmation"])["applied"]
    agent(project, "select", "--node", "start-menu")
    group = agent(project, "add", "--type", "Group", "--value", "Test folder")["node"]
    agent(project, "rename", "--node", group, "--value", "Renamed folder")
    assert agent(project, "document", "--node", group)["node"]["name"] == "Renamed folder"
    agent(project, "enabled", "--node", "timeout-object", data=False)
    assert agent(project, "document", "--node", "timeout-object")["node"]["enabled"] is False
    agent(project, "enabled", "--node", "timeout-object", data=True)
    agent(project, "set-snap-to-grid", "--node", "timeout-object", data=True)
    snap = agent(project, "move", "--node", "timeout-object", data=[257, 161])
    assert snap["position"] == [256.0, 160.0], snap
    initial = agent(project, "document", "--node", "camera")
    camera = initial["node"]["camera"]
    first = agent(project, "set-field", "--node", "camera", "--revision", initial["revision"],
                  data={"component": "camera", "field": "width", "value": 512})
    agent(project, "set-object-component", "--node", "camera", "--revision", initial["revision"],
          data={"component": "camera", "value": {**camera, "height": 288}}, code="document.conflict")
    assert agent(project, "document", "--node", "camera")["node"]["camera"]["width"] == 512
    batch = [
        {"action": "set-field", "node": "camera", "value": {"component": "camera", "field": "height", "value": 288}},
        {"action": "rename", "node": "missing", "value": "Invalid"},
    ]
    agent(project, "batch", "--revision", first["revision"], data=batch, code="command.failed")
    assert agent(project, "document", "--node", "camera")["node"]["camera"]["height"] == camera["height"]
    batch[-1]["node"] = "timeout-object"
    second = agent(project, "batch", "--revision", first["revision"], data=batch)
    agent(project, "undo", "--operation", first["operation"], code="history.conflict")
    agent(project, "undo", "--operation", second["operation"])
    assert agent(project, "document", "--node", "camera")["node"]["camera"]["height"] == camera["height"]
    agent(project, "redo", "--operation", second["operation"])
    assert agent(project, "document", "--node", "camera")["node"]["camera"]["height"] == 288
    before_a = agent(project, "document")
    before_b = agent(project, "document", "--scene", "other")
    across_scenes = {
        "revisions": {"startup": before_a["revision"], "other": before_b["revision"]},
        "operations": [
            {"action": "rename", "node": "camera", "value": "Camera from the batch"},
            {"action": "rename", "scene": "other", "node": "empty-object", "value": "Object from the batch"},
        ],
    }
    linked = agent(project, "batch", data=across_scenes)
    assert set(linked["affectedScenes"]) == {"startup", "other"}
    agent(project, "undo", "--scene", "other", "--operation", linked["operation"])
    assert agent(project, "document")["document"] == before_a["document"]
    assert agent(project, "document", "--scene", "other")["document"] == before_b["document"]
    agent(project, "redo", "--operation", linked["operation"])
    assert Path(agent(project, "snapshot")["path"]).read_bytes().startswith(b"\x89PNG")
    agent(project, "open-panel", "--node", "console")
    agent(project, "move-tab", "--node", "console", "--value", "right")
    agent(project, "select-tab", "--node", "console")
    agent(project, "close-tab", "--node", "console")
    agent(project, "reset-layout")


def assert_preview(project):
    agent(project, "create-folder", data={"path": "Assets/Prefabs"})
    prefab = "Assets/Prefabs/sample.prefab"
    agent(project, "create-asset", data={"path": prefab, "text": json.dumps({
        "schema": 1, "object": {"type": "Object", "name": "Sample prefab", "sprite": {}},
    })})
    agent(project, "add", "--scene", "startup", data={"id": "sample", "prefab": prefab})
    assert agent(project, "document", "--scene", "startup", "--node", "sample")["node"]["prefab"]["asset"] == prefab
    agent(project, "set-variable", data={"name": "agent_test", "value": False})
    script = "Assets/Scripts/agent-test.lua"
    good = "return { on_start = function() return { scene = { agent_test = true } } end }\n"
    agent(project, "create-asset", data={"path": script, "text": good})
    scene = agent(project, "document")
    agent(project, "set-object-component", "--node", "timeout-object", "--revision", scene["revision"],
          data={"component": "script", "value": {"mode": "gameplay", "asset": script}})
    asset = agent(project, "asset", data={"path": script})
    bad = agent(project, "edit-asset", "--revision", asset["revision"], data={"path": script, "text": "function("})
    expected = agent(project, "play", code="project.validation")["issues"]
    assert any(issue["code"] == "script.invalid" and issue["path"] == script and issue["line"] == 1 for issue in expected)
    broken = "return { on_start = function() error('preview audit') end }\n"
    runtime = agent(project, "edit-asset", "--revision", bad["revision"], data={"path": script, "text": broken})
    agent(project, "play")
    wait_for(lambda: agent(project, "status")["studio"]["preview"]["phase"] == "failed",
             "Lua startup failure in Studio")
    failed = agent(project, "status")
    assert any(issue["code"] == "script.runtime" and issue["path"] == script and issue["line"] == 1
               for issue in failed["issues"]), failed
    agent(project, "edit-asset", "--revision", runtime["revision"], data={"path": script, "text": good + "-- Reviewed\n"})
    revision = agent(project, "validate")["revision"]
    started = agent(project, "play")["preview"]
    assert started["revision"] == revision and started["phase"] == "starting", started
    wait_for(lambda: agent(project, "status")["studio"]["preview"]["phase"] == "ready", "Player to report its scene")
    agent(project, "pause")
    agent(project, "resume")
    agent(project, "stop")
    wait_for(lambda: agent(project, "status")["studio"]["preview"]["phase"] == "stopped", "Player to stop")
    options = {"scope": "project"}
    plan = agent(project, "save", "--plan", data=options)
    assert script in plan["affectedFiles"] and "Assets/Scenes/other.scene" in plan["affectedFiles"], plan
    agent(project, "save", "--confirm", plan["confirmation"], data=options)
    run = call("play", project, "--player", PLAYER, "--expect-scene", "startup", "--input", "activate:start-playing")
    assert run["state"]["sceneVariables"]["agent_test"] is True, run


def assert_play_diagnostics(project):
    script = project / "Assets/Scripts/agent-test.lua"
    menu = project / "Assets/UI/start-menu.ui"
    original_script = script.read_bytes()
    original_menu = menu.read_bytes()
    command = ("--player", PLAYER, "--expect-scene", "startup")
    try:
        script.write_text("function(", encoding="utf-8")
        failed = call("play", project, *command, code="player.failed")
        assert failed["issues"] and failed["issues"][0]["code"] == "script.invalid", failed
        assert failed["issues"][0]["line"] == 1, failed
        script.write_text("return { on_event = function() error('Lua event failed') end }\n", encoding="utf-8")
        menu.write_text(original_menu.decode("utf-8").replace("</body>",
            '<button id="audit-event" data-action="script_event timeout-object audit">Audit</button></body>'),
            encoding="utf-8")
        replay = (*command, "--input", "activate:audit-event")
        status = call("play", project, *replay)
        expected = {"code": "script.runtime", "scene": "startup", "path": "Assets/Scripts/agent-test.lua",
                    "object": "timeout-object", "event": "audit", "line": 1}
        assert all(status["issues"][0][key] == value for key, value in expected.items()), status
        log = project / ".cnovels/audit.log"
        failed = call("play", project, *replay, "--strict", "--log", log, code="player.diagnostics")
        assert failed["issues"] == status["issues"] and "Lua event failed" in log.read_text(encoding="utf-8"), failed
        script.write_text("return { on_save = function() error('Lua save failed') end }\n", encoding="utf-8")
        failed = call("play", project, *command, "--strict", code="player.diagnostics")
        assert any(issue["event"] == "on_save" for issue in failed["issues"]), failed
    finally:
        script.write_bytes(original_script)
        menu.write_bytes(original_menu)
    replay = (*command, "--input", "activate:start-playing", "--strict")
    mismatch = call("play", project, *replay, "--expect-state", "/sceneVariables/agent_test=false",
                    code="player.assertion_failed")
    assert mismatch["assertions"] == [{"path": "/sceneVariables/agent_test", "actual": True, "expected": False}]
    profile = project / ".cnovels/audit-profile.json"
    passed = call("play", project, *replay, "--expect-state", "/sceneVariables/agent_test=true",
                  "--frames", "3", "--ticks", "3", "--profile-output", profile)
    assert not passed["issues"] and passed["profile"]["frames"] == 3, passed
    assert len(json.loads(profile.read_text(encoding="utf-8"))["frames"]) == 3


def assert_asset_store(project):
    catalog = project.parent / "Catalog"
    catalog.mkdir()
    env = dict(os.environ, CNOVELS_ASSET_CATALOG=str(catalog))

    def store(*arguments, code=None):
        return call("assets", project, "--studio", STUDIO, *arguments, code=code, env=env)

    empty = store("list")
    assert empty["packages"] == [] and empty["catalogErrors"] == [], empty
    name = "Fixture/Preview"
    version = catalog / name / "1.0.0"
    content = version / "Content"
    content.mkdir(parents=True)
    (content / "preview.png").write_bytes(base64.b64decode(
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVQIHWP4z8DwHwAFgAI/ScLbtAAAAABJRU5ErkJggg=="
    ))
    (version / "LICENSE.txt").write_text("Test fixture", encoding="utf-8")
    (version / "package.json").write_text(json.dumps({
        "schema": 1, "publisher": "Fixture", "id": "Preview", "version": "1.0.0",
        "title": "Test Preview", "description": "Catalog test package", "license": "Test fixture",
        "itemCount": 1, "preview": "preview.png",
    }), encoding="utf-8")

    listed = store("list", "--search", "Preview")
    assert [package["id"] for package in listed["packages"]] == [name], listed
    details = store("show", name, "--version", "1.0.0")["package"]
    assert store("install", name)["changed"]
    assert (project / details["folder"] / "preview.png").read_bytes() == (content / "preview.png").read_bytes()
    notes = project / details["folder"] / "author-notes.txt"
    notes.write_text("Keep these notes", encoding="utf-8")
    assert not store("install", name)["changed"]
    assert notes.read_text(encoding="utf-8") == "Keep these notes"
    store("show", name, "--version", "0.0.0", code="package.not_found")


def assert_novel(project):
    original = "Пойдём. Расскажешь мне по дороге."
    updated = "Пойдём. Поговорим по дороге."
    story = "Assets/Novels/story.novel"
    with studio(project, "startup"):
        agent(project, "create-scene", data={"id": "draft", "name": "Draft novel scene"})
        agent(project, "add", "--scene", "draft",
              data={"type": "Interface", "asset": "Assets/UI/story.ui", "id": "draft-canvas"})
        agent(project, "add", "--scene", "draft", data={"type": "VisualNovel", "asset": story, "id": "draft-story",
              "viewCanvas": "draft-canvas", "entry": "start", "mode": "fullscreen"})
        asset = agent(project, "asset", data={"path": story})
        assert original in asset["text"]
        agent(project, "edit-asset", "--revision", asset["revision"],
              data={"path": story, "text": asset["text"].replace(original, updated, 1)})
        assert original in (project / story).read_text(encoding="utf-8")
        agent(project, "validate")
        agent(project, "save", data={"scope": "project"})
        references = agent(project, "references", data={"target": story})["references"]
        assert any(entry["file"] == "Assets/Scenes/startup.scene" for entry in references), references
    run = call("play", project, "--player", PLAYER, "--input", "activate:new-game", "--input", "activate:next",
               "--input", "activate:next", "--input", "choose:2", "--expect-scene", "startup")
    assert run["state"]["novelText"] == updated and run["state"]["gameVariables"]["light_on"] is False


def assert_references(project):
    path = project / "Assets/Scenes/interactions.scene"
    scene = json.loads(path.read_text())
    scene["objects"][0]["children"].append({
        "id": "convert-furniture", "type": "Furniture", "name": "Test furniture", "x": 96, "y": 96,
        "width": 16, "height": 16, "asset": "Assets/Art/Medical/room.png",
    })
    path.write_text(json.dumps(scene))
    with studio(project, "interactions"):
        actions = agent(project, "document", "--node", "radio")["node"]["on_interaction"]
        agent(project, "set-interaction", "--node", "radio", data=actions)
        agent(project, "bind-door", "--node", "medical-door", data={"scope": "game", "name": "medical_door_open"})
        agent(project, "convert-object", "--node", "convert-furniture")
        assert agent(project, "document", "--node", "convert-furniture")["node"]["type"] == "Object"
        agent(project, "add", data={"type": "Object", "id": "agent-layer", "parent": "map"})
        revision = agent(project, "document")["revision"]
        agent(project, "set-object-component", "--node", "agent-layer", "--revision", revision,
              data={"component": "tileLayer", "value": {"orderInLayers": 0}})
        agent(project, "paint-tiles", "--node", "agent-layer", data={"cells": [[2, 2]], "gid": 0})


def assert_inspect(project):
    scene_file = project / "Assets/Scenes/startup.scene"
    scene = json.loads(scene_file.read_text())
    camera = scene["objects"][0]["children"][0]
    camera.update(camera.pop("camera"))
    camera["type"] = "Camera"
    scene_file.write_text(json.dumps(scene))
    raw = call("inspect", project, "--raw", "--scene", "startup", "--node", "camera")
    current = call("inspect", project, "--scene", "startup", "--node", "camera")
    assert raw["node"]["type"] == "Camera" and current["node"]["type"] == "Object"
    assert "scenes" not in current
    (project / "Assets/Maps/room.map").unlink()
    process = subprocess.run([sys.executable, CLI, "inspect", project], capture_output=True, text=True, timeout=10)
    partial = json.loads(process.stdout)
    assert process.returncode == 1 and "other" in partial["scenes"] and partial["issues"][0]["scene"] == "startup"


def assert_game_screen(project):
    screen = {"layers": [{"kind": "camera", "object": "camera"}, {"kind": "canvas", "object": "start-menu"}]}
    before = agent(project, "document")
    agent(project, "set-game-screen", data=screen, code="document.revision_required")
    agent(project, "set-game-screen", "--revision", before["revision"], data=screen)
    agent(project, "set-game-screen", "--revision", before["revision"], data=screen, code="document.conflict")
    current = agent(project, "document")
    assert current["document"]["gameScreen"] == screen
    deletion = agent(project, "delete", "--node", "camera")
    assert any(edge["field"] == "gameScreen.layers" and edge["target"] == "camera" for edge in deletion["references"])
    agent(project, "delete", "--node", "camera", "--confirm", deletion["confirmation"])
    assert agent(project, "document")["document"]["gameScreen"]["layers"] == screen["layers"][1:]
    agent(project, "undo")
    restored = agent(project, "document")
    assert restored["document"]["gameScreen"] == screen
    edited = agent(project, "set-game-screen", "--revision", restored["revision"], data={"layers": screen["layers"][1:]})
    assert "gameScreen" not in json.loads((project / "Assets/Scenes/startup.scene").read_text())
    agent(project, "play")
    try:
        def staged_player():
            snapshot = agent(project, "status")
            player = snapshot.get("player") or {}
            if snapshot["studio"]["preview"]["phase"] == "ready" and "camera" in player:
                return player
            return None

        preview = wait_for(staged_player, "Game Screen draft to reach Player")
        assert preview["camera"] == [480, 270] and preview["openCanvases"] == ["start-menu"], preview
    finally:
        agent(project, "stop")
        wait_for(lambda: agent(project, "status")["studio"]["preview"]["phase"] == "stopped", "Player to stop")
    agent(project, "set-game-screen", "--revision", edited["revision"], "--json", "null")
    assert "gameScreen" not in agent(project, "document")["document"]


def assert_shared_map(project):
    relative = "Assets/Maps/room.map"
    moved = "Assets/Maps/moved.map"
    map_path = project / relative
    resource = json.loads(map_path.read_text())
    resource["object"]["children"].append({"id": "shared", "name": "Shared object", "type": "Object", "x": 32, "y": 32})
    map_path.write_text(json.dumps(resource))
    path = project / "project.cnproj"
    manifest = json.loads(path.read_text())
    manifest["scenes"]["second"] = "Assets/Scenes/second.scene"
    path.write_text(json.dumps(manifest))
    (project / manifest["scenes"]["second"]).write_text(json.dumps({
        "schema": 1, "id": "second", "name": "Second map instance",
        "objects": [{"id": "second-map", "type": "Map2D", "mapFile": relative, "mapAssetId": resource["assetId"]}],
    }))
    with studio(project, "startup"):
        map_contents = map_path.read_bytes()
        before = agent(project, "document")
        game_screen = {"layers": [{"kind": "camera", "object": "camera"}, {"kind": "canvas", "object": "start-menu"}]}
        agent(project, "set-game-screen", "--revision", before["revision"], data=game_screen)
        agent(project, "save")
        assert map_path.read_bytes() == map_contents
        assert call("inspect", project, "--scene", "startup", "--raw")["scenes"]["startup"]["gameScreen"] == game_screen
        first = agent(project, "document", "--node", "shared")
        sibling = agent(project, "document", "--scene", "second", "--node", "shared")
        agent(project, "rename", "--node", "shared", "--revision", first["revision"], "--value", "First client")
        agent(project, "rename", "--scene", "second", "--node", "shared", "--revision", sibling["revision"],
              "--value", "Second client", code="document.shared_map_conflict")
        agent(project, "save")
        assert call("inspect", project, "--scene", "second", "--node", "shared")["node"]["editorName"] == "First client"
        move = {"from": relative, "to": moved}
        plan = agent(project, "move-asset", data=move)
        assert plan["canMove"] and not plan["applied"], plan
        agent(project, "move-asset", "--confirm", plan["confirmation"], data=move)
        assert call("inspect", project, "--scene", "second", "--node", "second-map")["node"]["mapFile"] == moved
        agent(project, "asset-undo")
        assert map_path.is_file() and not (project / moved).exists()
        agent(project, "asset-redo")
        assert (project / moved).is_file()
        agent(project, "asset-undo")
        replacement = "Assets/Maps/replacement.map"
        agent(project, "create-asset", data={"path": replacement, "text": json.dumps({
            **resource, "assetId": "cne-agent-test-replacement",
        })})
        plan = agent(project, "replace-map", "--scene", "second", "--node", "second-map", data={"path": replacement})
        assert not plan["applied"] and "confirmation" in plan, plan
        agent(project, "replace-map", "--scene", "second", "--node", "second-map", "--confirm", plan["confirmation"],
              data={"path": replacement})
        second = agent(project, "document", "--scene", "second", "--node", "second-map")
        assert second["node"]["mapFile"] == replacement


def assert_v2_editing(project):
    scene_path = project / "Assets/Scenes/startup.scene"
    assert json.loads(scene_path.read_text())["schema"] == 2
    original_map = (project / "Assets/Maps/room.map").read_bytes()
    with studio(project, "startup"):
        agent(project, "add", data={"id": "logic", "type": "Object", "kind": "sceneObject", "parent": "scene"})
        revision = agent(project, "document")["revision"]
        agent(project, "set-object-component", "--node", "logic", "--revision", revision,
              data={"component": "sprite", "value": {}}, code="command.failed")
        agent(project, "set-variable", data={"name": "canvas_started", "value": False})
        script = "Assets/Scripts/canvas.lua"
        agent(project, "create-asset", data={"path": script,
              "text": "return { on_start = function() return { scene = { canvas_started = true } } end }"})
        revision = agent(project, "document")["revision"]
        agent(project, "set-object-component", "--node", "start-menu", "--revision", revision,
              data={"component": "script", "value": {"mode": "gameplay", "asset": script}})
        agent(project, "save")
        objects = json.loads(scene_path.read_text())["objects"]
        canvas = next(obj for obj in objects if obj["id"] == "start-menu")
        assert canvas["kind"] == "canvasObject" and canvas["components"]["script"]["asset"] == script, canvas
        assert (project / "Assets/Maps/room.map").read_bytes() == original_map
    run = call("play", project, "--player", PLAYER, "--expect-scene", "startup")
    assert run["state"]["sceneVariables"]["canvas_started"] is True, run


def assert_ui_import(project):
    scene = "figma-menu"
    screen = "Assets/UI/figma-menu/screen.ui"
    button_id = "new-game"
    def png_chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    width = 12
    rows = bytearray()
    for y in range(width):
        rows.append(0)
        for x in range(width):
            border = min(x, y, width - x - 1, width - y - 1)
            rows.extend((137, 186, 218, 255) if border < 2 else (36, 68, 107, 255))
    image = (b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">IIBBBBB", width, width, 8, 6, 0, 0, 0))
             + png_chunk(b"IDAT", zlib.compress(rows)) + png_chunk(b"IEND", b""))
    with studio(project, "startup"):
        agent(project, "create-scene", data={"id": scene, "name": "Imported menu"})
        package = {
            "format": "cnovel-ui", "version": 1, "title": "Imported Figma Menu",
            "source": {"kind": "figma", "page": "1:1", "node": "1:2"},
            "focus": button_id,
            "images": {"button-frame": base64.b64encode(image).decode()},
            "root": {"id": "menu", "kind": "panel", "layout": "column", "gap": 12,
                     "justify": "center", "align": "center", "style": {"background-color": "#182434"},
                     "children": [
                {"id": "title", "kind": "label", "text": "A & B", "sourceId": "1:3"},
                {"id": button_id, "kind": "button", "text": "Play now", "sourceId": "1:4",
                 "widthMode": "fixed", "width": 160, "style": {"padding": [10, 12, 10, 12]}},
            ]},
        }
        package["root"]["children"][1].update({"image": "button-frame", "slices": [3, 3, 3, 3], "sampling": "nearest"})
        revision = agent(project, "document", "--scene", scene)["revision"]
        target = ("--scene", scene, "--revision", revision)
        options = {"directory": scene, "package": package, "canvas": "menu", "previews": True}
        plan = agent(project, "import-ui", "--plan", *target, data=options)
        assert [frame["width"] for frame in plan["previews"]] == [960, 390]
        assert not any(frame["issues"] for frame in plan["previews"]), [frame["issues"] for frame in plan["previews"]]
        if output := os.environ.get("CNOVELS_UI_VERIFICATION"):
            artifacts = Path(output)
            artifacts.mkdir(parents=True, exist_ok=True)
            for frame in plan["previews"]:
                (artifacts / f'figma-plan-{frame["width"]}.png').write_bytes(base64.b64decode(frame["png"]))
        assert plan["issues"][0]["code"] == "action.unassigned" and not (project / screen).exists()
        options["actions"] = {button_id: "load_scene startup"}
        agent(project, "import-ui", "--confirm", plan["confirmation"], *target, data=options, code="document.conflict")
        agent(project, "set-variable", "--scene", scene, data={"name": "reviewed", "value": False})
        agent(project, "import-ui", "--plan", *target, data=options, code="document.conflict")
        revision = agent(project, "document", "--scene", scene)["revision"]
        target = ("--scene", scene, "--revision", revision)
        plan = agent(project, "import-ui", "--plan", *target, data=options)
        args = ("--session", agent(project, "status")["studio"]["session"], "--request-id", uuid.uuid4().hex)
        applied = agent(project, "import-ui", "--confirm", plan["confirmation"], *target, *args, data=options)
        assert applied == agent(project, "result", *args) and applied["applied"]
        operation = ("--scene", scene, "--operation", applied["operation"])
        assert (project / screen).is_file() and (project / screen).with_name("screen.rcss").is_file()
        assert (project / screen).with_name("button-frame.png").read_bytes() == image
        agent(project, "undo", *operation)
        assert not agent(project, "document", "--scene", scene)["document"]["objects"]
        assert not (project / screen).exists()
        agent(project, "redo", *operation)
        source = agent(project, "asset", data={"path": screen})
        assert "A &amp; B" in source["text"] and 'data-action="load_scene startup"' in source["text"]
        agent(project, "edit-asset", "--revision", source["revision"],
              data={"path": screen, "text": source["text"].replace("Play now", "Play the chapter")})
        agent(project, "save", "--scene", scene, data={"scope": "project"})
        assert "Play the chapter" in (project / screen).read_text()
        agent(project, "undo", *operation)
        # A saved project remains playable until the undone draft is saved.
        assert (project / screen).exists()
        call("validate", project)
        agent(project, "save", "--scene", scene)
        assert not (project / screen).exists()
        agent(project, "redo", *operation)
        agent(project, "save", "--scene", scene)
        assert "Play the chapter" in (project / screen).read_text()
        package["root"]["children"][1]["text"] = "New source label"
        comparison = {"directory": "reviewed-menu", "package": package, "compareWith": screen, "branches": ["1:4"]}
        review = agent(project, "import-ui", "--plan", data=comparison)
        assert review["comparison"]["matched"] == ["1:4"] and review["comparison"]["omitted"] == ["1:3"], review
        variant = agent(project, "import-ui", "--confirm", review["confirmation"], data=comparison)
        variant_text = (project / variant["path"]).read_text()
        assert "Play the chapter" in variant_text and 'data-action="load_scene startup"' in variant_text
        assert "A &amp; B" in (project / screen).read_text() and "A &amp; B" not in variant_text
        agent(project, "play", "--scene", scene)
        wait_for(lambda: agent(project, "status")["studio"]["preview"]["phase"] == "ready", "imported menu in Player")
        frame = capture_ui(project, "figma-player")
        assert frame["ui"]["scene"] == scene and frame["ui"]["documents"][0]["id"] == "hud:menu", frame
        assert '"id": "new-game"' in json.dumps(frame["ui"]) and '"data-cn-slices": "3 3 3 3"' in json.dumps(frame["ui"])
        button = next(node for node in canvas_elements(frame) if node["id"] == button_id)
        assert button["focused"], button
        x, y, width, height = button["bounds"]
        pick = capture_ui(project, "figma-picked", [x + width / 2, y + height / 2])
        assert any(node["id"] == button_id and node["picked"] for node in canvas_elements(pick))
        style_path = "Assets/UI/figma-menu/screen.rcss"
        style = agent(project, "asset", data={"path": style_path})
        changed = style["text"].replace("#182434", "#263b45")
        agent(project, "edit-asset", "--revision", style["revision"], data={"path": style_path, "text": changed})
        def reloaded():
            update = capture_ui(project, "figma-hot-styles")
            return update if update["ui"].get("styleReload", {}).get("ok") else None
        update = wait_for(reloaded, "in-place RCSS reload")
        updated_button = next(node for node in canvas_elements(update) if node["id"] == button_id)
        assert button["focused"] == updated_button["focused"]
        menu = next(node for node in canvas_elements(update) if node["id"] == "menu")
        assert menu["styles"]["background-color"]["value"] == "#263b45", menu["styles"]
        before_invalid = update["ui"]["styleReload"]["id"]
        draft = agent(project, "asset", data={"path": style_path})
        agent(project, "edit-asset", "--revision", draft["revision"],
              data={"path": style_path, "text": changed + "\nbody { color: impossible-color; }"})
        def rejected():
            frame = capture_ui(project, "figma-style-rejected")
            reload = frame["ui"].get("styleReload", {})
            return frame if reload.get("id", 0) > before_invalid and not reload["ok"] else None
        invalid = wait_for(rejected, "invalid RCSS is rejected")
        healthy = next(node for node in canvas_elements(invalid) if node["id"] == "menu")
        assert healthy["styles"]["background-color"]["value"] == "#263b45"
        assert invalid["ui"]["styleReload"]["issues"]
        assert Path(agent(project, "snapshot")["path"]).read_bytes().startswith(b"\x89PNG")
        point = {"x": x + width / 2, "y": y + height / 2, "button": 1}
        preview_input(update, 0, [{"kind": "press", **point}, {"kind": "release", **point}])
        wait_for(lambda: (agent(project, "status")["player"] or {}).get("scene") == "startup", "mouse action switches the scene")
        agent(project, "stop")
    call("validate", project)
    call("play", project, "--player", PLAYER, "--scene", scene, "--strict", "--input", "key:Tab",
         "--input", f"activate:{button_id}", "--expect-scene", "startup")


def assert_agent_dialogue(project):
    scene = "agent-dialogue"
    story = "Assets/Novels/story.novel"
    with studio(project, "startup"):
        agent(project, "create-scene", data={"id": scene, "name": "Agent dialogue"})
        paper = STARTER / "Assets/UI/Skins/paper.png"
        package = {
            "format": "cnovel-ui", "version": 1, "title": "Agent dialogue", "source": {"kind": "agent"},
            "role": "visual-novel", "model": True, "input": "overlay", "breakpoint": 520,
            "images": {"parchment": base64.b64encode(paper.read_bytes()).decode()},
            "root": {"id": "view", "kind": "panel", "layout": "column", "justify": "flex-end", "align": "center",
                     "children": [{"id": "dialogue", "kind": "panel", "layout": "column", "gap": 10,
                         "width": 520, "widthMode": "fixed", "compact": {"width": "100%"},
                         "image": "parchment", "slices": [12, 12, 12, 12],
                         "style": {"padding": [16, 20, 16, 20], "color": "#412d26"}, "children": [
                             {"id": "speaker", "kind": "label", "textBinding": "speaker", "style": {"font-size": 18}},
                             {"id": "text", "kind": "label", "textBinding": "text", "style": {"font-size": 14}},
                             {"id": "choices", "kind": "panel", "scroll": True, "children": [
                                 {"id": "choice", "kind": "button", "repeat": "choices", "item": "choice",
                                  "textBinding": "choice.text", "choiceIndex": "choice.index", "widthMode": "fill"},
                             ]},
                             {"id": "next", "kind": "button", "action": "ui.continue", "visibleWhen": "can_continue", "text": "Continue"},
                         ]}]},
        }
        revision = agent(project, "document", "--scene", scene)["revision"]
        options = {"directory": scene, "package": package, "canvas": "dialogue", "previews": True}
        target = ("--scene", scene, "--revision", revision)
        plan = agent(project, "import-ui", "--plan", *target, data=options)
        assert not plan["issues"]
        portrait = plan["previews"][1]
        panel_x, _, panel_width, _ = portrait["boxes"]["dialogue"]["bounds"]
        content_x, _, content_width, _ = portrait["boxes"]["dialogue"]["content"]
        assert panel_x >= 0 and panel_x + panel_width <= 390.5
        assert content_x - panel_x >= 19.5 and panel_x + panel_width - content_x - content_width >= 19.5
        agent(project, "import-ui", "--confirm", plan["confirmation"], *target, data=options)
        agent(project, "add", "--scene", scene, data={"type": "VisualNovel", "asset": story,
              "id": "story", "viewCanvas": "dialogue", "entry": "start", "mode": "fullscreen", "autoplay": True})
        agent(project, "save", "--scene", scene, data={"scope": "project"})
        agent(project, "play", "--scene", scene)
        wait_for(lambda: agent(project, "status")["studio"]["preview"]["phase"] == "ready", "agent dialogue in Player")
        frame = capture_ui(project, "agent-dialogue")
        assert any(node["id"] == "speaker" and node["visible"] for node in canvas_elements(frame))
        agent(project, "stop")
    call("validate", project)
    run = call("play", project, "--player", PLAYER, "--scene", scene, "--input", "activate:next",
               "--input", "activate:next", "--input", "activate:choice", "--expect-scene", scene)
    assert run["state"]["novelText"], run


def assert_inventory_skin(project):
    manifest = project / "project.cnproj"
    config = json.loads(manifest.read_text())
    config.update(items={"amber": {"name": "Amber from the old orchard", "stackLimit": 6}},
                  containers={"bag": {"name": "Satchel", "capacity": 4}})
    manifest.write_text(json.dumps(config), encoding="utf-8")
    inventory = "Assets/UI/inventory-grid.ui"
    scenario = "inventory-skin"
    with studio(project, "startup"):
        agent(project, "create-scene", data={"id": scenario, "name": "Reskinned inventory"})
        source = agent(project, "asset", data={"path": inventory})
        sheet = ('.inventory, .item { decorator: cn-image("/Assets/UI/Skins/pixel.png", '
                 'nine-slice, nearest, "0 0 0 0", "9 9 9 9") border-box; }\n'
                 '.item:focus { border: 1dp #afffee; }\n'
                 '@media (max-width: 460dp) { .inventory { left: 3%; width: 94%; } }\n')
        agent(project, "create-asset", data={"path": "Assets/UI/inventory-skin.rcss", "text": sheet})
        agent(project, "edit-asset", "--revision", source["revision"], data={"path": inventory,
              "text": source["text"].replace("</head>", '<link type="text/rcss" href="inventory-skin.rcss"/></head>')})
        agent(project, "add", "--scene", scenario, data={"id": "satchel", "type": "Interface", "asset": inventory})
        script = "Assets/Scripts/seed-inventory.lua"
        if not (project / "Assets/Scripts").is_dir():
            agent(project, "create-folder", data={"path": "Assets/Scripts"})
        agent(project, "create-asset", data={"path": script,
              "text": "return { on_start = function(_, context) context.inventory.add('bag', 'amber', 3) end }"})
        agent(project, "add", "--scene", scenario, data={"id": "inventory-fixture", "type": "Object", "kind": "sceneObject"})
        revision = agent(project, "document", "--scene", scenario)["revision"]
        agent(project, "set-object-component", "--scene", scenario, "--node", "inventory-fixture", "--revision", revision,
              data={"component": "script", "value": {"mode": "gameplay", "asset": script}})
        agent(project, "save", "--scene", scenario, data={"scope": "project"})
        agent(project, "play", "--scene", scenario)
        wait_for(lambda: agent(project, "status")["studio"]["preview"]["phase"] == "ready", "reskinned inventory in Player")
        frame = capture_ui(project, "inventory-pixel")
        slots = {node["id"]: node for node in canvas_elements(frame) if node["id"].startswith("item-slot-bag-")}
        assert len(slots) == 4 and "nine-slice" in slots["item-slot-bag-1"]["styles"]["decorator"]["value"], slots
        def middle(slot):
            x, y, width, height = slots[f"item-slot-bag-{slot}"]["bounds"]
            return {"x": x + width / 2, "y": y + height / 2, "button": 1}
        first, second = middle(1), middle(2)
        preview_input(frame, 0, [{"kind": "down", "key": 43}, {"kind": "up", "key": 43}])
        focused = capture_ui(project, "inventory-keyboard")
        assert any(node["focused"] for node in canvas_elements(focused))
        preview_input(focused, 1, [{"kind": "press", **first}, {"kind": "motion", **second}, {"kind": "release", **second}])
        def moved():
            player = agent(project, "status")["player"] or {}
            slots = player.get("itemContainers", {}).get("containers", {}).get("bag", {}).get("slots", [])
            return slots and slots[0] is None and slots[1]["item"] == "amber"
        wait_for(moved, "dragged item reaches the second slot")
        preview_input(frame, 2, [{"kind": "press", **second, "button": 3}, {"kind": "release", **second, "button": 3}])
        def menu_opened():
            opened = capture_ui(project, "inventory-context")
            return any(node["id"] == "item-menu-close" and node["visible"] for node in canvas_elements(opened))
        wait_for(menu_opened, "reskinned inventory context menu")
        agent(project, "stop")
    call("validate", project)


def main():
    with tempfile.TemporaryDirectory(prefix="cne-agent-workflow-") as directory:
        root = Path(directory)
        project = root / "Starter project"
        call("init", project, "--name", "Agent workflow", "--template", STARTER)
        capabilities = agent(project, "capabilities")
        assert capabilities["protocol"] == 2 and "set-interaction" in capabilities["commands"]
        with studio(project, "startup") as process:
            session = assert_session(project, process)
            assert_edits(project)
            assert_preview(project)
            assert_game_screen(project)
        assert agent(project, "status")["studio"]["phase"] == "disconnected" or os.name == "nt"
        with studio(project, "startup"):
            agent(project, "document", "--session", session, code="studio.session_changed")
        assert_play_diagnostics(project)
        assert_asset_store(project)
        assert_inspect(project)
        shared = root / "Shared"
        shutil.copytree(STARTER, shared, ignore=shutil.ignore_patterns(".cnovels", "Output"))
        assert_shared_map(shared)
        current = root / "Current model"
        call("init", current, "--name", "Current model")
        assert_ui_import(current)
        assert_v2_editing(current)
        inventory = root / "Skinned inventory"
        call("init", inventory, "--name", "Skinned inventory")
        assert_inventory_skin(inventory)
        novel = root / "Novel"
        shutil.copytree(TUTORIALS / "VisualNovel", novel)
        assert_novel(novel)
        assert_agent_dialogue(novel)
        demo = root / "Interactions"
        shutil.copytree(DEMO, demo)
        assert_references(demo)
        assert set(capabilities["commands"]) == EXERCISED, set(capabilities["commands"]) - EXERCISED


if __name__ == "__main__":
    main()
