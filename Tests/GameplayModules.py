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


def container_workflow(preparer, project, manifest, scene, hud, replay, save):
    manifest["items"] = {
        "wood": {"name": "Wood", "tags": ["material"], "stackLimit": 4, "quality": 1,
                 "icon": "Assets/Art/Medical/alpina.png"},
        "kit": {"name": "Kit", "stackLimit": 1},
    }
    manifest["containers"] = {"bag": {"capacity": 2}, "box": {"capacity": 1, "allowedTags": ["material"]}}
    manifest["variables"]["inventory_events"] = ""
    write(project / "project.cnproj", manifest)
    lua = project / "Assets/Scripts/containers.lua"
    lua.write_text("""
return {
    on_event = function(self, context)
        local inventory = context.inventory
        assert(inventory.add("bag", "wood", 4))
        assert(inventory.split("bag", 1, "bag", 2, 1))
        assert(inventory.merge("bag", 2, "bag", 1))
        assert(inventory.move("bag", 1, "box", 1, 2))
        assert(inventory.count("box", "wood", 1) == 2)
        assert(inventory.remove("bag", "wood", 1))
        assert(inventory.add("bag", "kit", 1))
        assert(not inventory.canAdd("bag", "wood", 1, 2))
        assert(not inventory.add("bag", "wood", 1, 2))
        assert(inventory.select("box", 1) and inventory.selected("box") == 1)
        assert(inventory.slots("bag")[1].count == 1)
    end,
    on_item_added = function(self, context)
        return {game={inventory_events=context.game.inventory_events .. "+"}}
    end,
    on_item_removed = function(self, context)
        return {game={inventory_events=context.game.inventory_events .. "-"}}
    end,
    on_inventory_full = function(self, context)
        return {game={inventory_events=context.game.inventory_events .. "!"}}
    end,
}
""", encoding="utf-8")
    scene["objects"].extend([
        {"id": "bag-controller", "type": "Object", "script": {"asset": str(lua.relative_to(project)), "mode": "gameplay"}},
        {"id": "containers", "type": "Interface", "asset": "Assets/UI/inventory-grid.ui", "canvas": {"openOnStart": False}},
    ])
    write(project / manifest["scenes"]["interactions"], scene)
    template = Path(__file__).resolve().parents[1] / "Templates/Starter/Assets/UI/inventory-grid.ui"
    shutil.copyfile(template, project / "Assets/UI/inventory-grid.ui")
    markup = hud.read_text(encoding="utf-8")
    hud.write_text(markup.replace("</body>",
                   '<button id="fill-bag" data-action="script_event bag-controller populate">Fill</button>'
                   '<button id="open-bag" data-action="open_ui containers">Inventory</button></body>'), encoding="utf-8")
    prepared = json.loads(checked([preparer, project]))
    assert prepared["ok"] and "Assets/Art/Medical/alpina.png" in prepared["files"], prepared
    before = replay("interactions", "--activate", "fill-bag", "--input", "activate:open-bag", "--save", save)
    inventory = before["itemContainers"]
    assert before["gameVariables"]["inventory_events"] == "+-+!", before
    assert inventory["containers"]["bag"]["slots"] == [
        {"item": "wood", "count": 1, "quality": 1}, {"item": "kit", "count": 1, "quality": 0}], inventory
    assert inventory["containers"]["box"]["selected"] == 1 and before["openCanvases"][-1] == "containers", before
    restored = replay("start", "--activate", "quest-resume", "--save", save)
    assert restored["itemContainers"] == inventory, restored
    closed = replay("interactions", "--activate", "open-bag", "--input", "activate:inventory-grid-close")
    assert "containers" not in closed["openCanvases"], closed


def progression_workflow(preparer, project, manifest, scene, hud, replay, scratch):
    manifest["clock"] = {"daySeconds": 60, "daysPerWeek": 6,
                         "phases": [{"id": "day", "seconds": 0}, {"id": "night", "seconds": 30}]}
    manifest["items"].update(stone={"stackLimit": 10}, fuel={"stackLimit": 10}, hammer={}, coin={"stackLimit": 20})
    manifest["containers"]["bag"]["capacity"] = 8
    manifest["variables"].update(energy=8, unlocked=True, timer_count=0, week_day=0, stage_changes=0, quest_reward=False,
                                 heard=0)
    manifest["stations"] = {"bench": {"input": "bag", "queueLimit": 2}}
    manifest["recipes"] = {"kit": {"station": "bench", "ingredients": {"wood": 2, "stone": 2},
                                  "tools": {"hammer": 1}, "fuel": {"fuel": 1}, "energy": 2, "energyVariable": "energy",
                                  "unlockVariable": "unlocked", "seconds": 0.1, "output": {"item": "kit", "quality": 3}}}
    manifest["quests"] = {"repairs": {"title": "Repairs", "completedVariable": "quest_reward",
        "stages": [{"id": "fix", "objectives": [{"id": "fixed", "event": "repair", "count": 3}]},
                   {"id": "report", "objectives": [{"id": "reported", "event": "report"}]}],
        "reward": {"container": "bag", "items": {"coin": 10}}}}
    write(project / "project.cnproj", manifest)
    lua = project / "Assets/Scripts/progression.lua"
    lua.write_text("""
return {
    on_start = function(self, context)
        assert(context.events.on("shop.ready"))
    end,
    on_event = function(self, context, event, payload)
        if event == "orders" then
            for item, amount in pairs({wood=4, stone=4, fuel=2, hammer=1}) do
                assert(context.inventory.add("bag", item, amount))
            end
            assert(context.craft.can_craft("kit") and context.craft.start("kit"))
            assert(context.craft.start("kit") and not context.craft.start("kit"))
            assert(#context.craft.queue("bench") == 2 and context.craft.output("kit").quality == 3)
            assert(context.craft.cancel("bench", 2) and #context.craft.queue("bench") == 1)
            assert(context.inventory.count("bag", "fuel") == 1)
            assert(context.timers.after(0.1, "done", {count=1}))
            local repeat_id = context.timers.every(0.1, "repeat")
            assert(context.timers.cancel(repeat_id))
            assert(context.time.set_time(1, 45))
            assert(context.events.emit("shop.ready", {orders=1}))
            local x, y = context.entities.position("night-lamp")
            assert(context.entities.find("night-lamp").id == "night-lamp")
            assert(context.entities.nearest("Untagged", x, y).id == "night-lamp")
            assert(#context.entities.filter("Untagged") > 0)
            assert(context.audio.set_volume("bench-sound", 0.25))
            assert(context.audio.set_bus("bench-sound", "ui"))
            assert(context.audio.play("bench-sound"))
        elseif event == "shop.ready" then
            return {game={heard=payload.orders}}
        elseif event == "done" then
            return {game={timer_count=context.game.timer_count + payload.count}}
        elseif event == "repeat" then
            error("Cancelled timer ran")
        elseif event == "sleep" then
            assert(context.time.sleep())
        elseif event == "report" then
            assert(context.quests.status("repairs").stage == "report")
            assert(context.quests.signal("report"))
            assert(not context.quests.claim("repairs"))
        end
    end,
    on_day_changed = function(self, context)
        return {game={week_day=context.time.dayOfWeek}}
    end,
    on_quest_stage_changed = function(self, context, event, payload)
        assert(event == "quest.stage_changed" and payload.stage == "report")
        return {game={stage_changes=context.game.stage_changes + 1}}
    end,
}
""", encoding="utf-8")
    scene["objects"].append({"id": "progress-controller", "type": "Object",
                            "script": {"asset": str(lua.relative_to(project)), "mode": "gameplay"}})
    scene["objects"].append({"id": "bench-sound", "type": "Object",
                            "audioSource": {"asset": "Assets/Audio/medical-radio.wav", "loop": True}})
    next(node for node in scene["objects"] if node["type"] == "Map2D")["children"].append(
        {"id": "night-lamp", "type": "Object", "x": 151, "y": 121, "lightSource": {"enabledPhases": ["night"]}})
    player_start = find_player_start(scene)
    scene["objects"].append({"id": "repair", "type": "Trigger", "x": player_start[0], "y": player_start[1], "reach": 128,
                            "on_interaction": [{"type": "quest.signal", "target": "repair"}]})
    scene["objects"].extend([
        {"id": "time-dial", "type": "Trigger", "x": player_start[0], "y": player_start[1],
         "on_interaction": [{"type": "set_time", "day": 7, "seconds": 41},
                            {"type": "teleport", "x": player_start[0], "y": player_start[1] + 1}]},
        {"id": "quest-objectives", "type": "Interface", "asset": "Assets/UI/quest-objectives.ui"},
        {"id": "workbench", "type": "Interface", "asset": "Assets/UI/workbench.ui", "canvas": {"openOnStart": False}},
    ])
    template = Path(__file__).resolve().parents[1] / "Templates/Starter/Assets/UI"
    for file in ("quest-objectives.ui", "workbench.ui"):
        shutil.copyfile(template / file, project / "Assets/UI" / file)
    write(project / manifest["scenes"]["interactions"], scene)
    markup = hud.read_text(encoding="utf-8")
    for event in ("orders", "sleep", "report"):
        markup = markup.replace("</body>", f'<button id="test-{event}" data-action="script_event progress-controller {event}">'
                                            f'{event}</button></body>')
    hud.write_text(markup, encoding="utf-8")
    assert json.loads(checked([preparer, project]))["ok"]

    active_save = scratch / "orders.json"
    pending = replay("interactions", "--activate", "test-orders", "--ticks", "0", "--save", active_save,
                     "--input", "interact:repair", "--input", "interact:repair")
    assert pending["clock"]["phase"] == "night" and pending["gameVariables"]["energy"] == 6, pending
    assert pending["lights"]["night-lamp"] and pending["gameVariables"]["heard"] == 1, pending
    assert pending["audioSources"]["bench-sound"]["playing"] and pending["audioSources"]["bench-sound"]["volume"] == 0.25
    assert pending["audioSources"]["bench-sound"]["bus"] == "ui"
    assert len(pending["crafting"]["queues"]["bench"]) == 1, pending
    assert pending["questProgress"]["quests"]["repairs"]["counts"] == {"fixed": 2}, pending
    progressed = replay("start", "--activate", "quest-resume", "--save", active_save, "--ticks", "6",
                        "--input", "interact:repair", "--input", "activate:test-sleep", "--input", "activate:test-report")
    assert progressed["clock"]["day"] == 2 and progressed["clock"]["phase"] == "day", progressed
    assert not progressed["lights"]["night-lamp"], progressed
    assert progressed["gameVariables"]["week_day"] == 2 and progressed["gameVariables"]["stage_changes"] == 1, progressed
    assert progressed["gameVariables"]["quest_reward"] and progressed["questProgress"]["quests"]["repairs"]["completed"], progressed
    stacks = progressed["itemContainers"]["containers"]["bag"]["slots"]
    assert {"item": "kit", "count": 1, "quality": 3} in stacks and {"item": "coin", "count": 10, "quality": 0} in stacks
    timed = replay("interactions", "--activate", "test-orders", "--ticks", "6")
    assert timed["gameVariables"]["timer_count"] == 1 and not timed["crafting"]["queues"], timed
    travel = replay("interactions", "--interact", "time-dial", "--ticks", "0")
    assert travel["player"] == [player_start[0], player_start[1] + 1], travel
    assert travel["clock"] == {"day": 7, "dayOfWeek": 1, "seconds": 41, "phase": "night"}, travel


def find_player_start(scene):
    def search(nodes):
        for node in nodes:
            if node["type"] == "Player" or "player" in node:
                return node["x"], node["y"]
            nested = search(node.get("children", []))
            if nested is not None:
                return nested
        return None

    return search(scene["objects"]) or (0, 0)


def global_events(preparer, project, manifest, scene, hud, replay):
    manifest["scenes"]["global-destination"] = "Assets/Scenes/global-destination.scene"
    manifest["variables"]["deliveries"] = 0
    write(project / "project.cnproj", manifest)
    lua = project / "Assets/Scripts/global-events.lua"
    lua.write_text("""
return {
    on_start = function(self, context)
        assert(context.events.on("delivery", "global"))
        assert(context.events.on("delivery", "scene"))
    end,
    on_event = function(self, context, event, payload)
        if event == "leave" then
            assert(context.events.emit("delivery", 500))
            assert(context.events.emit("delivery", 7, "global"))
            return {load_scene="global-destination"}
        end
        assert(event == "delivery")
        return {game={deliveries=context.game.deliveries + payload}}
    end
}
""", encoding="utf-8")
    binding = {"id": "delivery-script", "type": "Object", "script": {"asset": str(lua.relative_to(project)), "mode": "gameplay"}}
    scene["objects"].append(binding)
    write(project / manifest["scenes"]["interactions"], scene)
    write(project / manifest["scenes"]["global-destination"], {"schema": 1, "id": "global-destination", "objects": [binding]})
    markup = hud.read_text(encoding="utf-8")
    hud.write_text(markup.replace("</body>", '<button id="leave-delivery" data-action="script_event delivery-script leave">'
                   'Leave</button></body>'), encoding="utf-8")
    assert json.loads(checked([preparer, project]))["ok"]
    arrived = replay("interactions", "--activate", "leave-delivery")
    assert arrived["scene"] == "global-destination" and arrived["gameVariables"]["deliveries"] == 7, arrived


def npc_workflow(preparer, project, manifest, scene, replay, scratch):
    arena = scene["objects"][0]
    arena.setdefault("spawnPoints", {})["work"] = [161, 139]
    novel = project / "Assets/Novels/npc-schedule.novel"
    novel.write_text('label talk:\n    "Ready to report."\n    return\n', encoding="utf-8")
    scene["objects"].append({"id": "npc-dialogue", "type": "VisualNovel", "entry": "talk",
                            "asset": str(novel.relative_to(project)), "mode": "overlay"})
    lua = project / "Assets/Scripts/npc-requirements.lua"
    lua.write_text("""
return {
    on_event = function(self, context)
        assert(context.inventory.add("bag", "kit", 1, 3))
        assert(context.quests.signal("repair", 3))
    end
}
""", encoding="utf-8")
    scene["objects"].append({"id": "npc-requirements", "type": "Object",
                            "script": {"asset": str(lua.relative_to(project)), "mode": "gameplay"}})
    arena["children"].extend([
        {"id": "npc-obstacle", "type": "Object", "x": 151, "y": 130, "width": 4, "height": 13, "collider": True},
        {"id": "helper", "type": "Object", "x": 136, "y": 123, "reach": 70,
         "routine": {"speed": 120, "followDistance": 24, "schedule": [
             {"phase": "day", "spawn": "work"}, {"phase": "night", "followPlayer": True}]},
         "on_interaction": [{"type": "start_novel", "target": "npc-dialogue", "when": {
             "phase": "night", "quest": {"id": "repairs", "stage": "report", "completed": False},
             "items": [{"container": "bag", "item": "kit", "quality": 3}]}},
             {"type": "set_variable", "variable": {"scope": "scene", "name": "radio_used"}, "value": True}]},
        {"id": "npc-qualify", "type": "Interaction2D", "x": 192, "y": 131,
         "on_interaction": [{"type": "script_event", "target": "npc-requirements", "event": "qualify"}]},
    ])
    write(project / manifest["scenes"]["interactions"], scene)
    assert json.loads(checked([preparer, project]))["ok"]
    scheduled = replay("interactions", "--ticks", "45")
    assert scheduled["npcPositions"]["helper"] == [161, 139], scheduled
    save = scratch / "npc.json"
    nearby = replay("interactions", "--interact", "time-dial", "--input", "interact:helper",
                    "--ticks", "45", "--save", save)
    assert nearby["novel"] == "" and nearby["sceneVariables"]["radio_used"], nearby
    assert 23.9 <= sum((a - b) ** 2 for a, b in zip(nearby["player"], nearby["npcPositions"]["helper"])) ** .5 <= 24.1, nearby
    restored = replay("start", "--activate", "quest-resume", "--ticks", "0", "--save", save)
    assert restored["npcPositions"] == nearby["npcPositions"], restored
    dialogue = replay("interactions", "--interact", "time-dial", "--interact", "npc-qualify",
                      "--input", "interact:helper", "--ticks", "0")
    assert dialogue["novel"] == "npc-dialogue" and dialogue["novelText"] == "Ready to report.", dialogue
    locales = project / "Assets/Locales"
    locales.mkdir(exist_ok=True)
    write(locales / "pt.json", {"Ready to report.": "O relatório está pronto."})
    write(locales / "pt-BR.json", {"novel.npc-dialogue.Ready to report.": "Já posso entregar o relatório."})
    localized = replay("interactions", "--lang", "pt-BR", "--novel", "npc-dialogue", "--ticks", "0")
    assert localized["novelText"] == "Já posso entregar o relatório.", localized
    fallback = replay("interactions", "--lang", "pt-PT", "--novel", "npc-dialogue", "--ticks", "0")
    assert fallback["novelText"] == "O relatório está pronto.", fallback


def animation_workflow(preparer, project, manifest, scene, replay):
    arena = scene["objects"][0]
    manifest["variables"]["markers"] = 0
    write(project / "project.cnproj", manifest)
    lua = project / "Assets/Scripts/animation.lua"
    lua.write_text("""
return {
    on_start=function(self, context)
        assert(context.events.on("lantern.flash"))
    end,
    on_event=function(self, context, event, payload)
        if event == "start" then
            assert(context.animation.play("lantern", "flash"))
        else
            assert(payload.object == "lantern" and payload.clip == "flash" and payload.frame == 1)
            return {game={markers=context.game.markers + payload.payload}}
        end
    end
}
""", encoding="utf-8")
    scene["objects"].append({"id": "animation-script", "type": "Object",
                            "script": {"asset": str(lua.relative_to(project)), "mode": "gameplay"}})
    layer_art = "Assets/Art/Medical/animation-layer.png"
    shutil.copyfile(project / "Assets/Art/Medical/alpina.png", project / layer_art)
    layer = {"asset": layer_art, "size": [12, 16], "source": [0, 0, 12, 16]}
    arena["children"].extend([
        {"id": "lantern", "type": "Object", "x": 180, "y": 123,
         "animation": {"clips": {"flash": {"frames": [
             {"seconds": 0.05, "layers": [layer]},
             {"seconds": 0.05, "layers": [layer, dict(layer, offset=[-2, -18])],
              "event": "lantern.flash", "payload": 7}]}}},
         "on_interaction": [{"type": "wait", "seconds": 0.1},
                            {"type": "play_animation", "target": "lantern", "clip": "flash"}]},
        {"id": "lua-lantern", "type": "Interaction2D", "x": 192, "y": 131,
         "on_interaction": [{"type": "script_event", "target": "animation-script", "event": "start"}]},
    ])
    write(project / manifest["scenes"]["interactions"], scene)
    prepared = json.loads(checked([preparer, project]))
    assert prepared["ok"] and layer_art in prepared["files"], prepared
    paused_sequence = replay("interactions", "--interact", "lantern", "--ticks", "5")
    assert not paused_sequence["animations"] and paused_sequence["gameVariables"]["markers"] == 0, paused_sequence
    for action in ("lantern", "lua-lantern"):
        played = replay("interactions", "--interact", action, "--ticks", "20", "--frames", "12")
        assert played["animations"]["lantern"] == {"clip": "flash", "frame": 1}, played
        assert played["gameVariables"]["markers"] == 7, played


def effects_and_input_workflow(preparer, project, manifest, scene, replay):
    arena = scene["objects"][0]
    scene["weather"] = {"kind": "rain", "rate": 60, "fog": "#7C93AB30", "wind": -24, "phases": ["night"]}
    manifest["input"] = {"keyboard": {"interact": "J"}, "gamepad": {"interact": "leftshoulder"}}
    write(project / "project.cnproj", manifest)
    arena["children"].insert(0, {"id": "test-effect", "type": "Interaction2D", "x": 192, "y": 130,
                                 "width": 10, "height": 18, "reach": 2,
                                 "on_interaction": [{"type": "spawn_particles", "count": 9, "lifetime": 0.1}]})
    write(project / manifest["scenes"]["interactions"], scene)
    assert json.loads(checked([preparer, project]))["ok"]
    for button in ("key:J", "pad:leftshoulder"):
        burst = replay("interactions", "--input", button, "--ticks", "0")
        assert burst["particles"] == 9, burst
    before = replay("interactions", "--input", "key:E", "--ticks", "0")
    assert before["particles"] == 0, before
    expired = replay("interactions", "--input", "key:J", "--ticks", "15")
    assert expired["particles"] == 0, expired
    night = replay("interactions", "--debug-console", "--input", "debug:time 3 35",
                   "--input", "debug:give bag kit 2 3", "--input", "debug:quest.signal repair 3",
                   "--input", "debug:teleport 186 139", "--input", "debug:quest repairs", "--ticks", "12")
    assert night["particles"] == 12 and night["clock"]["phase"] == "night" and night["player"] == [186, 139], night
    assert json.loads(night["debugResult"])["stage"] == "report", night
    bags = night["itemContainers"]["containers"]["bag"]["slots"]
    assert sum(slot["count"] for slot in bags if slot and slot["item"] == "kit" and slot["quality"] == 3) == 2, night


def drag_workflow(preparer, project, manifest, scene, replay, scratch):
    arena = scene["objects"][0]
    arena["children"].append({"id": "test-crate", "type": "Object", "x": 180, "y": 148, "collider": True,
                             "portable": {"reach": 24, "speedFactor": 0.6}, "width": 8, "height": 8})
    write(project / manifest["scenes"]["interactions"], scene)
    assert json.loads(checked([preparer, project]))["ok"]
    save = scratch / "drag.json"
    moved = replay("interactions", "--input", "key:G", "--input", "move:10,0", "--ticks", "0", "--save", save)
    assert moved["player"] == [206, 139] and moved["mapObjects"]["test-crate"] == [190, 148], moved
    assert moved["grabbedProp"] == "test-crate"
    loaded = replay("start", "--activate", "quest-resume", "--ticks", "0", "--save", save)
    assert loaded["mapObjects"] == moved["mapObjects"] and loaded["grabbedProp"] == "", loaded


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
        container_workflow(preparer, project, manifest, scene, hud, replay, scratch / "containers.json")
        progression_workflow(preparer, project, manifest, scene, hud, replay, scratch)
        global_events(preparer, project, manifest, scene, hud, replay)
        npc_workflow(preparer, project, manifest, scene, replay, scratch)
        animation_workflow(preparer, project, manifest, scene, replay)
        effects_and_input_workflow(preparer, project, manifest, scene, replay)
        drag_workflow(preparer, project, manifest, scene, replay, scratch)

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
