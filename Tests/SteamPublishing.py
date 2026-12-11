"""Exercise achievement authoring and Steam delivery configuration without a Steam login."""

import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import tempfile


def write(path, data):
    path.write_text(json.dumps(data), encoding="utf-8")


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


cli, preparer, player, template, font = map(Path, sys.argv[1:])


def install_package(root, package):
    destination = root / "Assets/Asset-Store/C-Novel" / package
    destination.mkdir(parents=True)
    metadata = {"schema": 1, "publisher": "C-Novel", "id": package, "version": "0.1.0"}
    if package == "Achievements":
        metadata["components"] = {"achievements": 1}
    write(destination / "package.json", metadata)


with tempfile.TemporaryDirectory(prefix="cne-steam-test-") as directory:
    work = Path(directory)
    project = work / "project"
    shutil.copytree(template, project)
    manifest_path = project / "project.cnproj"
    manifest = read(manifest_path)
    manifest["saveGame"] = True
    manifest["profileVariables"] = {"returned": False}
    manifest["novelEndings"] = {"first": "First ending"}
    manifest["trackNovelRoutes"] = True
    achievements = {name: {"variable": f"earned_{name}"} for name in ("novel", "lua", "ui")}
    mappings = {name: f"ACH_{name.upper()}" for name in achievements}
    manifest["modules"] = {"achievements": {"version": 1, "entries": achievements}}
    manifest["variables"].update({entry["variable"]: False for entry in achievements.values()})
    write(manifest_path, manifest)

    story = project / "Assets/Novels/story.novel"
    story.write_text(story.read_text(encoding="utf-8").replace("label start:\n",
                     'label start:\n    action achievement.unlock "novel"\n', 1), encoding="utf-8")
    scene_path = project / manifest["scenes"]["startup"]
    scene = read(scene_path)
    scene["objects"].append({"id": "achievement-script", "type": "Object",
                            "script": {"asset": "Assets/Scripts/achievement.lua", "mode": "gameplay"}})
    write(scene_path, scene)
    script = project / "Assets/Scripts/achievement.lua"
    script.parent.mkdir(exist_ok=True)
    script.write_text('return {on_start=function() return {actions={{type="achievement.unlock",target="lua"}}} end}',
                      encoding="utf-8")
    menu = project / "Assets/UI/menu.ui"
    menu.write_text(menu.read_text(encoding="utf-8").replace("</body>",
                    '<button id="achievement-test" data-action="achievement.unlock ui">Award</button></body>', 1),
                    encoding="utf-8")

    env = dict(os.environ, CNOVELS_PREPARE=str(preparer))

    def command(name, *arguments, ok=True):
        result = subprocess.run([sys.executable, cli, name, project, *arguments], capture_output=True,
                                text=True, timeout=12, env=env)
        report = json.loads(result.stdout)
        assert report["ok"] == ok, (report, result.stderr)
        assert (result.returncode == 0) == ok, report
        return report

    def play(*arguments):
        state = work / "state.json"
        result = subprocess.run([player, "--project", project, "--font", font, "--frames", "2", "--state", state,
                                *arguments], capture_output=True, text=True, timeout=12)
        assert result.returncode == 0, result.stderr
        return read(state)["gameVariables"]

    command("validate")
    assert "Steam-Publishing" in command("steam", ok=False)["error"]
    assert "Steam-Publishing" in command("build", "--steam-sdk", work / "SDK", ok=False)["error"]
    variables = play("--scene", "startup")
    assert variables["earned_novel"] and variables["earned_lua"] and not variables["earned_ui"], variables
    variables = play("--scene", "menu", "--activate", "achievement-test")
    assert variables["earned_ui"] and not variables["earned_novel"], variables

    install_package(project, "Steam-Publishing")
    assert "appId" in command("steam", ok=False)["error"]
    manifest["steam"] = {"appId": 1234560, "depots": {"windows": 1234561, "macos": 1234562, "linux": 1234563}}
    write(manifest_path, manifest)
    command("steam")
    cloud_only = work / "Cloud Only"
    cloud_only.mkdir()
    (cloud_only / (manifest["packageName"] + ".exe")).touch()
    install_package(cloud_only, "Steam-Publishing")
    write(cloud_only / "project.cnproj", manifest)
    report = command("steam", "--artifact", f"windows={cloud_only}", "--output", work / "cloud-only")
    assert report["preflight"]["uploadConfigReady"] and not report["preflight"]["steamworksPlatforms"], report
    manifest["steam"]["achievements"] = mappings
    write(manifest_path, manifest)
    assert "Achievements" in command("steam", ok=False)["error"]
    install_package(project, "Achievements")
    # One world scene uses the three package families through their normal runtime paths.
    assert (project / "Assets/Asset-Store/C-Novel/Visual-Novel/package.json").is_file()
    fixtures = Path(__file__).resolve().parent / "Fixtures/Gameplay-Packages"
    package_root = "Assets/Asset-Store/C-Novel"
    for package in ("Inventory", "Container-World", "Construction"):
        source = fixtures / package / "0.1.0"
        destination = project / package_root / package
        shutil.copytree(source / "Content", destination)
        shutil.copyfile(source / "package.json", destination / "package.json")
    manifest["scenes"]["field"] = "Assets/Scenes/field.scene"
    manifest["containers"] = {"bag": {"capacity": 4}}
    write(manifest_path, manifest)
    dialogue = "Assets/Novels/field.novel"
    (project / dialogue).write_text(
        'label start:\n    action achievement.unlock "novel"\n    "The settlement is safe."\n    return\n',
        encoding="utf-8")
    write(project / manifest["scenes"]["field"], {
        "schema": 1, "id": "field", "objects": [
            {"id": "map", "type": "Map2D", "tileGrid": {"width": 24, "height": 16, "tilewidth": 16, "tileheight": 16},
             "children": [
                 {"id": "hero", "type": "Object", "x": 72, "y": 64, "player": {}, "movement": {},
                  "container": {"target": "bag"}},
                 {"id": "chest", "type": "Object", "x": 60, "y": 64, "containerWorld": {"reach": 26},
                  "container": {"capacity": 2, "initialSlots": [{"item": "cne.inventory.token", "count": 1}]}},
                 {"id": "zone", "type": "Object", "x": 96, "y": 48,
                  "buildZone": {"width": 96, "height": 64, "grid": 16,
                                "blueprints": [f"{package_root}/Construction/garden-bench.blueprint"]}},
                 {"id": "desk", "type": "Object", "x": 71, "y": 77, "buildDesk": {"zone": "zone"}},
                 {"id": "warden", "type": "Interaction2D", "x": 84, "y": 64, "reach": 26, "placeholder": False,
                  "on_interaction": [{"type": "start_novel", "target": "field-dialogue"}]},
             ]},
            {"id": "field-dialogue", "type": "VisualNovel", "mode": "modal", "asset": dialogue,
             "packageComponent": "visualNovel"},
        ]})
    prepared = subprocess.run([preparer, project], capture_output=True, text=True, timeout=12)
    assert prepared.returncode == 0, (prepared.stdout, prepared.stderr)
    found = json.loads(prepared.stdout)["files"]
    required = {f"{package_root}/{package}/package.json"
                for package in ("Visual-Novel", "Container-World", "Construction")}
    required.update({dialogue, f"{package_root}/Construction/garden-bench.blueprint",
                     f"{package_root}/Container-World/transfer.ui"})
    assert required.issubset(found), required.difference(found)
    assert play("--scene", "field", "--interact", "warden")["earned_novel"]

    command("validate")
    manifest["steam"].pop("achievements")
    for name in achievements:
        achievements[name]["steam"] = mappings[name]
    write(manifest_path, manifest)
    command("validate")
    command("steam")
    for entry in achievements.values():
        entry.pop("steam")
    manifest["steam"]["achievements"] = mappings
    write(manifest_path, manifest)

    windows = work / "Windows Game"
    windows.mkdir()
    (windows / (manifest["packageName"] + ".exe")).touch()
    write(windows / "project.cnproj", manifest)
    macos = work / "Novel.app"
    (macos / "Contents/Resources").mkdir(parents=True)
    (macos / "Contents/MacOS").mkdir()
    (macos / "Contents/MacOS/Novel").touch()
    (macos / "Contents/Info.plist").write_bytes(plistlib.dumps({"CFBundleExecutable": "Novel"}))
    write(macos / "Contents/Resources/project.cnproj", manifest)
    for resources in (windows, macos / "Contents/Resources"):
        install_package(resources, "Steam-Publishing")
        install_package(resources, "Achievements")
    options = ("--artifact", f"windows={windows}", "--artifact", f"macos={macos}")
    report = command("steam", *options, "--preview")
    assert report["launchOptions"] == {"windows": "visual-novel-test.exe", "macos": "Novel.app"}, report
    app_config = Path(report["appBuild"]).read_text(encoding="utf-8")
    assert '"Preview"\t"1"' in app_config and "SetLive" not in app_config, app_config
    mac_config = Path(report["depotBuilds"][1]).read_text(encoding="utf-8")
    assert '"DepotPath"\t"Novel.app"' in mac_config, mac_config
    cloud = read(Path(report["autoCloudFile"]))
    assert {(rule["subdirectory"], rule["pattern"]) for rule in cloud["rootPaths"]} == {
        ("C-Novels/visual-novel-test", "save.json"), ("C-Novels/visual-novel-test/Saves", "slot-*.json"),
        ("C-Novels/visual-novel-test", "read-novel-lines.json"),
        ("C-Novels/visual-novel-test", "novel-flags.json"),
        ("C-Novels/visual-novel-test", "novel-endings.json"),
        ("C-Novels/visual-novel-test", "novel-routes.json")}, cloud
    assert all(rule["osRestriction"] == "Cross-Platform" for rule in cloud["rootPaths"]), cloud
    assert {rule["newRoot"] for rule in cloud["rootOverrides"]} == {"MacAppSupport", "LinuxXdgDataHome"}, cloud
    assert not report["preflight"]["uploadConfigReady"] and len(report["preflight"]["blockers"]) == 2, report
    rejected = command("steam", *options, ok=False)
    assert "appBuild" not in rejected and not rejected["preflight"]["uploadConfigReady"], rejected

    write(windows / "steam-build.json", {"schema": 1, "appId": 1234560, "platform": "windows", "architecture": "x86_64"})
    assert "library" in command("steam", *options, ok=False)["error"]
    (windows / "steam_api64.dll").touch()
    write(macos / "Contents/Resources/steam-build.json",
          {"schema": 1, "appId": 1234560, "platform": "macos", "architecture": "arm64"})
    (macos / "Contents/Frameworks").mkdir()
    (macos / "Contents/Frameworks/libsteam_api.dylib").touch()
    report = command("steam", *options)
    assert report["preflight"]["uploadConfigReady"], report
    assert "Preview" not in Path(report["appBuild"]).read_text(encoding="utf-8"), report
    (windows / "steam_appid.txt").write_text("480", encoding="utf-8")
    assert "steam_appid.txt" in command("steam", *options, ok=False)["error"]

    (windows/"steam_appid.txt").unlink()

    # The same project has distinct App IDs and storage for the two editions.
    demo = {"id": "abe657aa-208e-438c-bd06-0cfbb86e86fc", "name": "Windows Demo",
            "platform": "windows", "flags": {"DEMO": True},
            "steam": {"appId": 2234560, "depots": {"windows": 2234561}}}
    full = {"id": "32b37af8-4ed1-45f1-bf1a-b428dc51e9ef", "name": "Windows Full",
            "platform": "windows", "flags": {"DEMO": False},
            "steam": manifest["steam"]}
    # Keep achievement configuration at the project level.
    full["steam"] = {key: full["steam"][key] for key in ("appId", "depots")}
    write(project/"build-profiles.json", {"schema": 1, "profiles": [demo, full]})
    packaged = {**manifest, "steam": {**manifest["steam"], **demo["steam"]},
                "buildProfile": {"id": demo["id"], "flags": demo["flags"]}}
    write(windows/"project.cnproj", packaged)
    write(windows/"steam-build.json", {"schema": 1, "appId": demo["steam"]["appId"], "platform": "windows",
                                      "architecture": "x86_64", "profile": demo["id"]})
    report = command("steam", "--profile", demo["id"], "--artifact", f"windows={windows}", "--preview")
    assert report["appId"] == demo["steam"]["appId"]
    assert report["preflight"]["steamworksPlatforms"] == ["windows"]
    assert all(f"/BuildProfiles/{demo['id']}" in rule["subdirectory"] for rule in report["autoCloud"]["rootPaths"])
    rejected = command("steam", "--profile", full["id"], "--artifact", f"windows={windows}", "--preview", ok=False)
    assert "App ID" in rejected["error"], rejected
    packaged["buildProfile"]["id"] = full["id"]
    write(windows/"project.cnproj", packaged)
    rejected = command("steam", "--profile", demo["id"], "--artifact", f"windows={windows}", "--preview", ok=False)
    assert "build profile" in rejected["error"], rejected

    mappings["novel"] = mappings["lua"]
    write(manifest_path, manifest)
    report = command("validate", ok=False)
    assert any("unique Steam API Name" in issue["message"] for issue in report["issues"]), report
