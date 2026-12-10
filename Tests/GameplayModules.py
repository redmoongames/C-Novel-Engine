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
    item = project / "Assets/wood.item"
    write(item, {"schema": 1, "id": "wood", "name": "Wood", "tags": ["material"], "stackLimit": 4,
                 "quality": 1, "icon": "Art/Medical/alpina.png", "worldSprite": "Art/Medical/room.png"})
    manifest["items"] = {"kit": {"name": "Kit", "stackLimit": 1}}
    manifest["containers"] = {"bag": {"capacity": 2}, "box": {"capacity": 1, "allowedTags": ["material"]},
                              "starter": {"capacity": 1, "initialSlots": [{"item": "wood", "count": 2}]}}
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
    assert prepared["ok"] and {"Assets/wood.item", "Assets/Art/Medical/alpina.png",
                                "Assets/Art/Medical/room.png"}.issubset(prepared["files"]), prepared
    write(project / "Assets/duplicate.item", load(item))
    duplicate = subprocess.run([preparer, project], capture_output=True, text=True, timeout=15)
    assert duplicate.returncode == 1 and "Duplicate Item ID: wood" in duplicate.stdout, duplicate.stdout
    (project / "Assets/duplicate.item").unlink()
    before = replay("interactions", "--activate", "fill-bag", "--input", "activate:open-bag", "--save", save)
    inventory = before["itemContainers"]
    assert before["gameVariables"]["inventory_events"] == "+-+!", before
    assert inventory["containers"]["bag"]["slots"] == [
        {"item": "wood", "count": 1, "quality": 1}, {"item": "kit", "count": 1, "quality": 0}], inventory
    assert inventory["containers"]["starter"]["slots"] == [{"item": "wood", "count": 2, "quality": 1}]
    assert inventory["containers"]["box"]["selected"] == 1 and before["openCanvases"][-1] == "containers", before
    restored = replay("start", "--activate", "quest-resume", "--save", save)
    assert restored["itemContainers"] == inventory, restored
    used = load(save)
    used["itemContainers"]["containers"]["starter"]["slots"] = [None]
    write(save, used)
    restored_used = replay("start", "--activate", "quest-resume", "--save", save)
    assert restored_used["itemContainers"]["containers"]["starter"]["slots"] == [None], restored_used
    closed = replay("interactions", "--activate", "open-bag", "--input", "activate:inventory-grid-close")
    assert "containers" not in closed["openCanvases"], closed


def world_storage_workflow(preparer, player, font, project):
    scenes = {name: f"Assets/{name}.scene" for name in ("menu", "outside", "inside")}
    (project / "Assets").mkdir(parents=True)
    write(project / "project.cnproj", {"schema": 1, "name": "World storage", "startup": {"scene": "menu"},
          "scenes": scenes, "items": {"wood": {"stackLimit": 64, "quality": 2}},
          "containers": {"bag": {"capacity": 4}, "cellar": {"capacity": 4},
                         "unrelated": {"capacity": 4, "initialSlots": [{"item": "wood", "count": 2}]}}})

    def container_point(name, x, target="", owned=None):
        point = {"id": name, "type": "Object", "x": x, "y": 64,
                 "containerWorld": {"reach": 26, "target": target}}
        if owned:
            point["container"] = owned
        return point

    def portal(name, target):
        return {"id": name, "type": "Interaction2D", "x": 72, "y": 70, "reach": 24, "placeholder": False,
                "on_interaction": [{"type": "load_scene", "target": target}]}

    def world(name, props):
        actor = {"id": "hero", "type": "Object", "x": 72, "y": 64, "player": {}, "movement": {},
                 "container": {"target": "bag"}}
        # A nearby actor with a different Container must not determine the contents of the Canvas.
        other = {"id": "other", "type": "Object", "x": 65, "y": 64, "container": {"target": "unrelated"}}
        write(project / scenes[name], {"schema": 1, "id": name, "objects": [
            {"id": "map", "type": "Map2D", "tileGrid": {"width": 24, "height": 16, "tilewidth": 16, "tileheight": 16},
             "children": [actor, other, *props]}]})

    chest = {"capacity": 2, "initialSlots": [{"item": "wood", "count": 3}]}
    world("outside", [container_point("chest-a", 62, owned=chest), container_point("chest-b", 78, owned=chest),
                      container_point("cellar-near", 67, "cellar"), portal("enter", "inside")])
    world("inside", [container_point("cellar-far", 67, "cellar"), portal("exit", "outside")])
    write(project / scenes["menu"], {"schema": 1, "id": "menu",
          "objects": [{"id": "menu-canvas", "type": "Interface", "asset": "Assets/menu.ui"}]})
    (project / "Assets/menu.ui").write_text(
        '<rml version="2" role="rpg"><body><button id="resume" data-action="continue">Continue</button></body></rml>',
        encoding="utf-8")

    rejected = subprocess.run([preparer, project], capture_output=True, encoding="utf-8", timeout=15)
    assert rejected.returncode == 1 and "Missing Asset Store dependency C-Novel / Container World" in rejected.stdout
    source = Path(__file__).resolve().parents[1] / "Assets/Asset-Store/C-Novel/Container-World/0.1.0"
    package = project / "Assets/Asset-Store/C-Novel/Container-World"
    shutil.copytree(source / "Content", package)
    shutil.copyfile(source / "package.json", package / "package.json")
    prepared = json.loads(checked([preparer, project]))
    assert prepared["ok"] and {str((package / file).relative_to(project).as_posix())
                               for file in ("package.json", "transfer.ui")}.issubset(prepared["files"])

    canvas = package / "transfer.ui"
    markup = canvas.read_text(encoding="utf-8")
    canvas.write_text(markup.replace("</section>",
        '<button id="outside-pair" data-action="items.move @storage 1 unrelated 1">Invalid target</button>'
        '<button id="raw-source" data-action="items.move unrelated 1 @storage 2">Invalid source</button>'
        '</section>'), encoding="utf-8")
    save, state = project / "save.json", project / "state.json"

    def replay(scene, *inputs):
        checked([player, "--project", project, "--font", font, "--frames", "1",
                 "--scene", scene, "--state", state, "--save", save,
                 *(argument for action in inputs for argument in ("--input", action))])
        return load(state)

    close = "activate:world-storage-close"
    bag = "activate:world-slot-@bag-1"
    storage = "activate:world-slot-@storage-1"
    opened = replay("outside", "interact:chest-a", "activate:outside-pair", "activate:raw-source")
    first = opened["worldStorage"]["storage"]
    assert opened["worldStorage"]["bag"] == "bag"
    inventory = opened["itemContainers"]["containers"]
    assert inventory["bag"]["slots"] == [None] * 4
    assert inventory["unrelated"]["slots"] == [{"item": "wood", "count": 2, "quality": 2}, None, None, None]
    assert inventory[first]["slots"][0] == {"item": "wood", "count": 3, "quality": 2}

    transferred = replay("outside", "interact:chest-a", storage, bag, close, "interact:chest-b")
    second = transferred["worldStorage"]["storage"]
    inventory = transferred["itemContainers"]["containers"]
    assert first != second and inventory[first]["slots"] == [None, None]
    assert inventory["bag"]["slots"][0] == inventory[second]["slots"][0] == {"item": "wood", "count": 3, "quality": 2}

    across = replay("outside", "interact:chest-a", storage, bag, "key:Escape",
                    "interact:cellar-near", bag, storage, close, "interact:enter", "interact:cellar-far")
    assert across["scene"] == "inside" and across["worldStorage"]["storage"] == "cellar"
    inventory = across["itemContainers"]["containers"]
    assert inventory["cellar"]["slots"][0] == {"item": "wood", "count": 3, "quality": 2}

    scene = load(project / scenes["outside"])
    scene["objects"][0]["children"][2]["editorName"] = "Renamed chest"
    write(project / scenes["outside"], scene)
    resumed = replay("menu", "activate:resume")
    assert resumed["scene"] == "inside" and resumed["worldStorage"] is None
    assert resumed["itemContainers"]["containers"] == inventory
    returned = replay("menu", "activate:resume", "interact:cellar-far", storage, bag, close,
                      "interact:exit", "interact:chest-a")
    assert returned["worldStorage"]["storage"] == first
    assert returned["itemContainers"]["containers"][first]["slots"] == [None, None]
    assert returned["itemContainers"]["containers"][second]["slots"] == inventory[second]["slots"]
    assert returned["itemContainers"]["containers"]["cellar"]["slots"] == [None] * 4


def ground_inventory_workflow(preparer, player, font, project):
    names = ("menu", "ground", "magnets", "separate", "hands", "salvage")
    scenes = {name: f"Assets/{name}.scene" for name in names}
    (project / "Assets").mkdir(parents=True)
    pack = Path(__file__).resolve().parents[1] / "Assets/Asset-Store/C-Novel/Container-World/0.1.0"
    package = project / "Assets/Asset-Store/C-Novel/Container-World"
    shutil.copytree(pack / "Content", package)
    shutil.copyfile(pack / "package.json", package / "package.json")
    shutil.copyfile(pack / "Content/token.png", project / "Assets/twig.png")
    write(project / "Assets/twig.item", {"schema": 1, "id": "twig", "name": "Twig",
          "stackLimit": 64, "worldSprite": "twig.png"})
    manifest = {"schema": 1, "name": "Ground inventory", "startup": {"scene": "menu"}, "scenes": scenes,
                "items": {"log": {"stackLimit": 1}, "ore": {"stackLimit": 64}},
                "containers": {"bag": {"capacity": 1, "initialSlots": [{"item": "twig", "count": 63}]},
                               "left": {"capacity": 1}, "right": {"capacity": 1},
                               "hands": {"capacity": 1, "stackLimit": 1}, "salvage": {"capacity": 2},
                               "full": {"capacity": 1, "initialSlots": [{"item": "log", "count": 1}]},
                               "empty": {"capacity": 1}}}
    write(project / "project.cnproj", manifest)
    write(project / scenes["menu"], {"schema": 1, "id": "menu",
          "objects": [{"id": "menu-canvas", "type": "Interface", "asset": "Assets/menu.ui"}]})
    (project / "Assets/menu.ui").write_text(
        '<rml version="2" role="rpg"><body><button id="resume" data-action="continue">Continue</button></body></rml>',
        encoding="utf-8")

    def node(id, x, y, **components):
        return {"id": id, "type": "Object", "x": x, "y": y, **components}

    def world(name, props, bag="bag", carry=False):
        hero = node("hero", 96, 96, player={}, movement={}, container={"target": bag})
        if carry:
            hero["carry"] = {"target": "hands"}
        write(project / scenes[name], {"schema": 1, "id": name, "objects": [
            {"id": "map", "type": "Map2D", "tileGrid": {"width": 24, "height": 16, "tilewidth": 16, "tileheight": 16},
             "children": [hero, *props]}]})

    world("ground", [node("a", 97, 96, itemWorld={"item": "twig", "count": 50}),
                     node("b", 107, 96, itemWorld={"item": "twig", "count": 30}),
                     node("quality", 102, 97, itemWorld={"item": "twig", "count": 2, "quality": 1})])

    def magnet(id, x, target):
        return node(id, x, 130, inventoryMagnet={"target": target, "radius": 72, "contactRadius": 6, "speed": 120})

    piles = [node(f"twig-{i}", 120 if i < 5 else 260, 128 + i % 5,
                  itemWorld={"item": "twig", "mergeRadius": 0}) for i in range(10)]
    world("magnets", [magnet("a", 160, "bag"), magnet("b", 220, "bag"), *piles])
    world("separate", [magnet("a", 160, "left"), magnet("b", 220, "right"), *piles])
    world("hands", [
        node("log-a", 99, 96, itemWorld={"item": "log", "pickup": "carry", "reach": 8}),
        node("log-b", 115, 96, itemWorld={"item": "log", "pickup": "carry", "reach": 8}),
        node("full-storage", 133, 96, containerWorld={"target": "full", "acceptCarry": True, "reach": 9}),
        node("empty-storage", 176, 96, containerWorld={"target": "empty", "acceptCarry": True, "reach": 9})
    ], carry=True)
    world("salvage", [node("crate", 96, 110, health={"max": 1}, containerWorld={},
          container={"capacity": 2, "dropOnDefeat": True, "initialSlots": [{"item": "ore", "count": 9, "quality": 3}]})],
          bag="salvage")

    prepared = json.loads(checked([preparer, project]))
    assert prepared["ok"] and {"Assets/twig.item", "Assets/twig.png"}.issubset(prepared["files"]), prepared
    state = project / "state.json"

    def replay(scene, *inputs, ticks=0, save="workflow"):
        checked([player, "--project", project, "--font", font, "--frames", "1", "--ticks", str(ticks),
                 "--scene", scene, "--state", state, "--save", project / f"{save}.json",
                 *(argument for action in inputs for argument in ("--input", action))])
        return load(state)

    def contents(state, container):
        return state["itemContainers"]["containers"][container]["slots"]

    def ground(state):
        return state["worldItems"]["items"]

    merged = replay("ground", ticks=1)
    assert [ground(merged)[i]["count"] for i in ("a", "b", "quality")] == [64, 16, 2]
    restored = replay("menu", "activate:resume", "interact:b", ticks=1)
    assert contents(restored, "bag")[0]["count"] == 64
    assert [ground(restored)[i]["count"] for i in ("a", "b", "quality")] == [64, 15, 2]
    assert ground(replay("menu", "activate:resume")) == ground(restored)

    flight = replay("magnets", ticks=5, save="flight")
    assert sum(entry["count"] for entry in ground(flight).values()) == 10
    assert ground(flight)["twig-0"]["position"][0] > 120 and ground(flight)["twig-5"]["position"][0] < 260
    settled = replay("magnets", ticks=35)
    assert contents(settled, "bag")[0]["count"] == 64
    assert sum(entry["count"] for entry in ground(settled).values()) == 9
    assert ground(settled)["twig-2"]["count"] == 0
    assert ground(replay("menu", "activate:resume", ticks=30, save="flight")) == ground(settled)
    assert ground(replay("magnets", ticks=160)) == ground(settled)
    assert ground(replay("menu", "activate:resume", ticks=160)) == ground(settled)

    independent = replay("separate", ticks=60)
    assert contents(independent, "left")[0]["count"] == contents(independent, "right")[0]["count"] == 5
    assert sum(item["count"] for item in ground(independent).values()) == 0

    carried = replay("hands", "interact:log-a", "move:16,0", "key:E", "move:24,0", "key:E", save="hands")
    log = {"item": "log", "count": 1, "quality": 0}
    assert contents(carried, "hands") == contents(carried, "full") == [log]
    assert ground(carried)["log-b"]["count"] == 1
    dropped = replay("menu", "activate:resume", "key:G", save="hands")
    assert contents(dropped, "hands") == [None] and ground(dropped)["@drop.1"]["pickup"] == "carry"
    handed_over = replay("menu", "activate:resume", "interact:@drop.1", "move:42,0",
                         "interact:empty-storage", save="hands")
    assert contents(handed_over, "hands") == [None] and contents(handed_over, "empty") == [log]
    assert "@drop.1" not in ground(handed_over)

    destroyed = replay("salvage", "move:12,16", "strike", ticks=1, save="crate")
    assert destroyed["worldItems"]["spilled"] == ["crate"]
    assert ground(destroyed)["@drop.1"]["quality"] == 3 and ground(destroyed)["@drop.1"]["count"] == 9
    restored_drop = replay("menu", "activate:resume", ticks=10, save="crate")
    assert ground(restored_drop) == ground(destroyed)
    recovered = replay("menu", "activate:resume", "interact:@drop.1", ticks=10, save="crate")
    assert contents(recovered, "salvage") == [{"item": "ore", "count": 9, "quality": 3}, None]
    assert ground(replay("menu", "activate:resume", ticks=10, save="crate")) == {}


def production_workflow(preparer, player, font, project):
    scenes = {name: f"Assets/{name}.scene" for name in ("menu", "workshop")}
    (project / "Assets").mkdir(parents=True)
    pack = Path(__file__).resolve().parents[1] / "Assets/Asset-Store/C-Novel/Container-World/0.1.0"
    package = project / "Assets/Asset-Store/C-Novel/Container-World"
    shutil.copytree(pack / "Content", package)
    shutil.copyfile(pack / "package.json", package / "package.json")
    write(project / "project.cnproj", {"schema": 1, "name": "Production", "startup": {"scene": "menu"}, "scenes": scenes,
        "variables": {"energy": 6}, "items": {"axe": {"tags": ["tool"]}, "wood": {},
            "twig": {"stackLimit": 64, "tags": ["supply"]}, "board": {"stackLimit": 6},
            "beam": {}, "ore": {}, "metal": {}},
        "containers": {"bag": {"capacity": 8}, "hands": {"capacity": 1, "stackLimit": 1},
            "equipment": {"capacity": 1, "allowedTags": ["tool"]},
            "stock": {"capacity": 1}, "out": {"capacity": 1, "initialSlots": [{"item": "board", "count": 6}]},
            "kiln-stock": {"capacity": 1, "initialSlots": [{"item": "ore", "count": 1}]}, "kiln-out": {"capacity": 1}},
        "stations": {"saw-a": {"input": "stock", "output": "out", "manual": True},
            "saw-b": {"input": "stock", "output": "out", "manual": True},
            "bench": {"input": "bag", "output": "bag", "manual": True},
            "kiln": {"input": "kiln-stock", "output": "kiln-out", "automatic": "smelt"}},
        "recipes": {"saw-a": {"station": "saw-a", "seconds": 1.5, "ingredients": {"wood": 1},
                                  "output": {"item": "board", "count": 6}},
            "saw-b": {"station": "saw-b", "seconds": 1.5, "ingredients": {"wood": 1}, "output": {"item": "board", "count": 6}},
            "shape": {"station": "bench", "seconds": 0.5, "ingredients": {"board": 1}, "output": {"item": "beam"}},
            "smelt": {"station": "kiln", "seconds": 0.1, "ingredients": {"ore": 1}, "output": {"item": "metal"}}}})
    write(project / scenes["menu"], {"schema": 1, "id": "menu", "objects": [
        {"id": "menu-canvas", "type": "Interface", "asset": "Assets/menu.ui"}]})
    (project / "Assets/menu.ui").write_text(
        '<rml version="2" role="rpg"><body><button id="resume" data-action="continue">Continue</button></body></rml>',
        encoding="utf-8")

    def node(id, x, y, **components):
        return {"id": id, "type": "Object", "x": x, "y": y, **components}

    resource = {"hits": 3, "tool": "axe", "toolContainer": "equipment", "energy": 1, "energyVariable": "energy", "depletedState": "stump",
                "drops": [{"item": "wood", "pickup": "carry", "x": 20}, {"item": "twig", "count": 3, "y": -10}]}
    objects = [
        node("hero", 96, 96, player={}, movement={}, container={"target": "bag"}, carry={"target": "hands"},
             inventoryMagnet={"allowedTags": ["supply"], "radius": 56, "speed": 480}),
        node("tree", 96, 96, resourceNode=resource, state="standing", states=[{"id": "standing"}, {"id": "stump"}]),
        node("axe", 78, 96, itemWorld={"item": "axe"}),
        node("equipment", 75, 76, containerWorld={"target": "equipment"}),
        node("saw-a", 133, 96, craftStation={"recipe": "saw-a", "workTicks": 30, "acceptCarry": True}),
        node("saw-b", 160, 96, craftStation={"recipe": "saw-b", "workTicks": 30, "acceptCarry": True}),
        node("out", 150, 124, containerWorld={"target": "out"}),
        node("bench", 192, 96, craftStation={"recipe": "shape", "workTicks": 30}),
        node("kiln", 215, 136, craftStation={"recipe": "smelt"}),
    ]
    scene = {"schema": 1, "id": "workshop", "objects": [{"id": "map", "type": "Map2D",
             "tileGrid": {"width": 24, "height": 16, "tilewidth": 16, "tileheight": 16}, "children": objects}]}
    scene_file = project / scenes["workshop"]
    resource["tool"] = "missing-axe"
    write(scene_file, scene)
    invalid = subprocess.run([preparer, project], capture_output=True, encoding="utf-8", timeout=15)
    assert invalid.returncode and "tree: Unknown Resource Node tool: missing-axe" in invalid.stdout
    resource["tool"] = "axe"
    write(scene_file, scene)
    assert json.loads(checked([preparer, project]))["ok"]

    def replay(*inputs, ticks=0, resume=False):
        state = project / "state.json"
        if resume:
            inputs = ("activate:resume", *inputs)
        checked([player, "--project", project, "--font", font, "--frames", "1", "--ticks", str(ticks),
                 "--scene", "menu" if resume else "workshop", "--state", state, "--save", project / "save.json",
                 *(argument for action in inputs for argument in ("--input", action))])
        return load(state)

    def count(state, container, item):
        return sum(stack["count"] for stack in state["itemContainers"]["containers"][container]["slots"]
                   if stack and stack["item"] == item)

    def queue(state, station):
        return state["crafting"]["queues"].get(station, [])

    refused = replay("key:E")
    assert refused["resourceWork"] == {} and refused["gameVariables"]["energy"] == 6
    unequipped = replay("interact:axe", "key:E")
    assert unequipped["resourceWork"] == {} and count(unequipped, "bag", "axe") == 1
    started = replay("interact:axe", "interact:equipment", "activate:world-slot-@bag-1",
                     "activate:world-slot-@storage-1", "activate:world-storage-close", "interact:tree")
    assert count(started, "equipment", "axe") == 1
    assert started["resourceWork"]["tree"] == {"hits": 1, "depleted": False}
    assert started["gameVariables"]["energy"] == 5
    exhausted = replay("interact:tree", "interact:tree", ticks=60, resume=True)
    assert exhausted["resourceWork"]["tree"] == {"hits": 3, "depleted": True}
    assert exhausted["objectStates"]["tree"] == "stump" and exhausted["gameVariables"]["energy"] == 3
    assert count(exhausted, "bag", "twig") == 3 and count(exhausted, "kiln-out", "metal") == 1
    assert len(exhausted["worldItems"]["items"]) == 2

    queued = replay("interact:@drop.1", "move:40,0", "interact:saw-a", "interact:saw-a",
                    "interact:saw-a", "move:24,0", "key:E", ticks=180, resume=True)
    assert queued["resourceWork"] == exhausted["resourceWork"]
    assert count(queued, "hands", "wood") == count(queued, "stock", "wood") == 0
    assert queue(queued, "saw-a")[0]["ticks"] == 60 and not queue(queued, "saw-b")
    stalled = replay(ticks=120, resume=True)
    assert queue(stalled, "saw-a")[0]["ticks"] == 60

    ready = replay("interact:saw-a", "interact:saw-a", ticks=120, resume=True)
    assert queue(ready, "saw-a")[0]["ticks"] == 0 and count(ready, "out", "board") == 6
    waiting = replay(ticks=80, resume=True)
    assert queue(waiting, "saw-a")[0]["ticks"] == 0 and count(waiting, "out", "board") == 6
    released = replay("move:-6,28", "interact:out", "activate:world-slot-@storage-1",
                      "activate:world-slot-@bag-6", "activate:world-storage-close", ticks=2, resume=True)
    assert not queue(released, "saw-a")
    assert count(released, "out", "board") == count(released, "bag", "board") == 6
    beam = replay("move:36,-26", "interact:bench", "interact:bench", ticks=60, resume=True)
    assert count(beam, "bag", "board") == 5 and count(beam, "bag", "beam") == 1
    final = replay(ticks=120, resume=True)
    assert final["resourceWork"] == exhausted["resourceWork"]
    assert count(final, "bag", "beam") == count(final, "kiln-out", "metal") == 1
    assert count(final, "out", "board") == 6 and all(not jobs for jobs in final["crafting"]["queues"].values())


def construction_workflow(preparer, player, font, project):
    scenes = {"menu": "Assets/menu.scene", "yard": "Assets/yard.scene"}
    (project / "Assets").mkdir(parents=True)
    pack = Path(__file__).resolve().parents[1] / "Assets/Asset-Store/C-Novel/Container-World/0.1.0"
    shutil.copyfile(pack / "Content/token.png", project / "Assets/trestle.png")
    write(project / "project.cnproj", {"schema": 1, "name": "Construction", "startup": {"scene": "menu"}, "scenes": scenes,
        "items": {"stick": {"stackLimit": 64}, "wood": {}, "board": {"stackLimit": 64}},
        "containers": {"bag": {"capacity": 4, "initialSlots": [{"item": "stick", "count": 20}]},
                       "hands": {"capacity": 1, "stackLimit": 1}, "saw-stock": {"capacity": 1}},
        "stations": {"saw": {"input": "saw-stock", "output": "bag", "manual": True}},
        "recipes": {"saw": {"station": "saw", "ingredients": {"wood": 1}, "seconds": 1,
                            "output": {"item": "board", "count": 6}}}})
    prefab = "Assets/trestle.prefab"
    sprite = {"asset": "Assets/trestle.png", "anchorAtPosition": True, "width": 14, "height": 16}
    write(project / prefab, {"schema": 1, "object": {"type": "Object", "collider": True,
          "colliderBounds": [-5, -4, 10, 8], "sprite": sprite,
          "craftStation": {"recipe": "saw", "reach": 26, "workTicks": 30, "acceptCarry": True}}})
    blueprint = "Assets/trestle.blueprint"
    write(project / blueprint, {"schema": 1, "id": "trestle", "name": "Trestle", "prefab": prefab,
          "steps": 3, "materials": {"stick": 10}, "refund": {"stick": 5}})
    bench = "Assets/bench.blueprint"
    write(project / "Assets/bench.prefab", {"schema": 1, "object": {"type": "Object", "collider": True,
          "colliderBounds": [-7, -2, 14, 4], "sprite": sprite}})
    write(project / bench, {"schema": 1, "id": "bench", "name": "Bench", "prefab": "Assets/bench.prefab",
          "steps": 2, "rotatable": True, "materials": {"stick": 2}})
    write(project / scenes["menu"], {"schema": 1, "id": "menu", "objects": [
        {"id": "menu-canvas", "type": "Interface", "asset": "Assets/menu.ui"}]})
    (project / "Assets/menu.ui").write_text(
        '<rml version="2" role="rpg"><body><button id="resume" data-action="continue">Continue</button></body></rml>',
        encoding="utf-8")

    def node(id, x, y, **components):
        return {"id": id, "type": "Object", "x": x, "y": y, **components}

    zone = node("zone", 96, 48, buildZone={"width": 96, "height": 64, "grid": 16,
                                         "materials": "bag", "blueprints": [blueprint]})
    write(project / scenes["yard"], {"schema": 1, "id": "yard", "objects": [{"id": "map", "type": "Map2D",
        "tileGrid": {"width": 24, "height": 16, "tilewidth": 16, "tileheight": 16}, "children": [
            node("hero", 72, 64, player={}, movement={}, carry={"target": "hands"}), zone,
            node("desk", 71, 62, buildDesk={"zone": "zone"}),
            node("block", 104, 72, collider=True, colliderBounds=[-5, -4, 10, 8], sprite=sprite),
            node("cemetery", 64, 96, buildZone={"width": 64, "height": 48, "grid": 16,
                 "materials": "bag", "blueprints": [bench], "reserved": [[14, 0, 4, 48]]}),
            node("cemetery-desk", 73, 82, buildDesk={"zone": "cemetery"}),
            node("log", 57, 64, itemWorld={"item": "wood", "pickup": "carry"}),
        ]}]})
    missing = subprocess.run([preparer, project], capture_output=True, encoding="utf-8", timeout=15)
    assert missing.returncode and "zone: Missing Asset Store dependency C-Novel / Construction" in missing.stdout, missing.stdout
    bundled = pack.parents[1] / "Construction/0.1.0"
    installed = project / "Assets/Asset-Store/C-Novel/Construction"
    shutil.copytree(bundled / "Content", installed)
    shutil.copyfile(bundled / "package.json", installed / "package.json")
    prepared = json.loads(checked([preparer, project]))
    dependencies = {blueprint, prefab, bench, "Assets/bench.prefab", sprite["asset"],
                    "Assets/Asset-Store/C-Novel/Construction/package.json"}
    assert prepared["ok"] and dependencies.issubset(prepared["files"]), prepared
    assert "Assets/Asset-Store/C-Novel/Container-World/package.json" not in prepared["files"]

    def replay(*inputs, ticks=0, resume=False):
        state = project / "state.json"
        if resume:
            inputs = ("activate:resume", *inputs)
        checked([player, "--project", project, "--font", font, "--frames", "1", "--ticks", str(ticks),
                 "--scene", "menu" if resume else "yard", "--state", state, "--save", project / "save.json",
                 *(argument for action in inputs for argument in ("--input", action))])
        return load(state)

    def count(state, container, item):
        return sum(stack["count"] for stack in state["itemContainers"]["containers"][container]["slots"]
                   if stack and stack["item"] == item)

    for direction in ("Left", "Down"):
        denied = replay("interact:desk", f"key:{direction}", "key:Return")
        assert denied["construction"] is None and denied["buildPreview"] and count(denied, "bag", "stick") == 20
    canceled = replay("interact:desk", "key:Escape")
    assert canceled["construction"] is None and canceled["buildPreview"] is None
    placed = replay("interact:desk", "key:Return", "move:19,0", "interact:@build.1")
    site = placed["construction"]["sites"]["@build.1"]
    assert site["position"] == [104, 56] and site["remaining"] == 2 and count(placed, "bag", "stick") == 10
    restored = replay(resume=True)
    assert restored["construction"] == placed["construction"] and restored["buildPreview"] is None
    assert count(restored, "bag", "stick") == 10
    built = replay("interact:@build.1", "interact:@build.1", resume=True)
    assert built["construction"]["sites"]["@build.1"]["remaining"] == 0
    sawed = replay("move:-16,0", "interact:log", "move:17,0", "interact:@build.1", "interact:@build.1",
                   "interact:@build.1", "interact:@build.1", resume=True)
    assert count(sawed, "bag", "board") == 6 and count(sawed, "hands", "wood") == 0
    assert count(sawed, "saw-stock", "wood") == 0 and not sawed["crafting"]["queues"]
    assert replay(ticks=60, resume=True)["itemContainers"] == sawed["itemContainers"]
    removed = replay("key:Delete", resume=True)
    assert removed["construction"]["sites"] == {} and count(removed, "bag", "stick") == 15
    replanted = replay("interact:desk", "key:Return", resume=True)
    assert replanted["construction"]["sites"]["@build.2"]["remaining"] == 3
    assert count(replanted, "bag", "stick") == 5
    refund = replay("key:Delete", resume=True)
    assert refund["construction"]["sites"] == {} and count(refund, "bag", "stick") == 15

    reserved = replay("interact:cemetery-desk", "key:Tab", "key:Return", resume=True)
    assert reserved["construction"]["sites"] == {} and count(reserved, "bag", "stick") == 15
    assert reserved["buildPreview"]["zone"] == "cemetery"
    assert reserved["buildPreview"]["blueprint"] == bench and reserved["buildPreview"]["quarterTurns"] == 0
    rotated = replay("interact:cemetery-desk", "key:R", "key:Return", "move:-5,20", "interact:@build.3", resume=True)
    site = rotated["construction"]["sites"]["@build.3"]
    assert site["position"] == [72, 104] and site["quarterTurns"] == 1 and site["remaining"] == 1
    assert count(rotated, "bag", "stick") == 13
    built = replay("interact:@build.3", resume=True)
    assert built["construction"]["sites"]["@build.3"] == {**site, "remaining": 0}
    assert replay(resume=True)["construction"] == built["construction"]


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
        world_storage_workflow(preparer, player, font, scratch / "world-storage")
        ground_inventory_workflow(preparer, player, font, scratch / "ground-inventory")
        production_workflow(preparer, player, font, scratch / "production")
        construction_workflow(preparer, player, font, scratch / "construction")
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
