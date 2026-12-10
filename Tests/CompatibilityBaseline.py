"""Replay release projects and saved checkpoints in the current Player."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile


ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "Tests/Fixtures/Compatibility"
OLD_DEMO = Path("Tests/Fixtures/Interaction-Demo")
OLD_STARTER = Path("Templates/Starter")
FONT = ROOT / "Assets/Fonts/Montserrat-Regular.ttf"
ENVIRONMENT = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software",
                   SDL_AUDIODRIVER="dummy")

RELEASES = {
    "0.1.3": "24c38b6d9496ffa216c229243e0d2b522ef50bd2",
    "0.1.4": "d721b5b5cea31a6037cade3c7375bba2dbcf04d1",
}
MEDICAL_BRANCH = ("advance", "advance", "advance", "interact:operator", "advance", "choose:1")
VISUAL_NOVEL_BRANCH = ("activate:new-game", "activate:next", "activate:next", "key:2")
SAVE_SLOT = ("key:Escape", "activate:save-game", "activate:slot-1")
LOAD_SLOT = ("activate:load-game", "activate:slot-1")


def run(*arguments):
    result = subprocess.run(arguments, cwd=ROOT, env=ENVIRONMENT, capture_output=True,
                            text=True, encoding="utf-8", timeout=15)
    if result.returncode:
        command = " ".join(map(str, arguments))
        raise RuntimeError(f"{command} exited with {result.returncode}\n{result.stdout}{result.stderr}")
    return result.stdout


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def expect(label, state, expected):
    actual = {field: state[field] for field in expected}
    if actual != expected:
        raise AssertionError(f"{label}\nExpected {expected}\nActual   {actual}")
    return actual


def play(player, project, scratch, *options, inputs=()):
    state = scratch / "state.json"
    state.unlink(missing_ok=True)
    events = [argument for event in inputs for argument in ("--input", event)]
    run(player, "--project", project, "--font", FONT, "--window-size", "480x270", "--frames", "1",
        "--state", state, *options, *events)
    return read_json(state)


def validate(project):
    result = json.loads(run(sys.executable, ROOT / "Tools/cnovels", "validate", project))
    if not result["ok"]:
        raise AssertionError(f"{project} rejected\n{result['issues']}")


def archive_release(revision, destination):
    # Copy only regular historical project files from the exact release commit.
    # Do not use the working tree for any historical project asset.
    archive_path = destination / "release.tar"
    run("git", "archive", "--format=tar", "--output", archive_path, revision,
        OLD_STARTER.as_posix(), OLD_DEMO.as_posix())
    with tarfile.open(archive_path) as archive:
        for member in archive:
            name = Path(member.name)
            if not member.isfile() or name.is_absolute() or ".." in name.parts:
                continue
            target = destination / name
            target.parent.mkdir(parents=True, exist_ok=True)
            with archive.extractfile(member) as source, target.open("wb") as output:
                shutil.copyfileobj(source, output)
    archive_path.unlink()


def world_fields(save, doors):
    return {"scene": save["scene"], "map": save["map"], "player": save["player"],
            "gameVariables": save["game"], "sceneVariables": save["scenes"][save["scene"]],
            "health": save["health"], "doors": doors}


def check_release_projects(player, scratch, version, starter, demo):
    validate(starter)
    validate(demo)
    unopened = play(player, starter, scratch, "--move", "32,0")
    opened = play(player, starter, scratch, "--activate", "start-playing", "--move", "32,0")
    starter_closed = expect(f"{version} Starter before opening the menu", unopened,
                            {"scene": "startup", "map": "room", "player": [240, 192]})
    starter_open = expect(f"{version} Starter after the start button", opened,
                          {"scene": "startup", "map": "room", "player": [272, 192]})

    if version == "0.1.3":
        save = FIXTURES / "0.1.3-radio-door.json"
        state = play(player, demo, scratch, "--scene", "interactions", "--interact", "radio")
        world = world_fields(read_json(save), {"medical-door": True, "narrow-door": False, "wide-door": False})
        branch = {"novel": "radio-response"}
    else:
        save = FIXTURES / "0.1.4-medical-branch.json"
        state = play(player, demo, scratch, "--scene", "medical-prologue", inputs=MEDICAL_BRANCH)
        world = world_fields(read_json(save), {"medical-door": True})
        branch = {"novel": "medical-conversation", "novelText": "Готово. Если потеряешься, вызови меня по рации."}
    fresh = expect(f"{version} Interaction-Demo route", state, {**world, **branch})

    # The release sample has no Continue button. Add a test entry point to its scratch copy.
    menu = demo / "Assets/UI/main-menu.rml"
    original = menu.read_text(encoding="utf-8")
    if "</body>" not in original:
        raise AssertionError(f"{version} menu has no closing body tag")
    button = '<button id="baseline-resume" x="142" y="270" width="196" height="34" onclick="continue">Resume</button>'
    menu.write_text(original.replace("</body>", button + "\n</body>", 1), encoding="utf-8")
    save_copy = scratch / "release-save.json"
    shutil.copyfile(save, save_copy)
    resumed = play(player, demo, scratch, "--scene", "start", "--activate", "baseline-resume", "--save", save_copy)
    restored = expect(f"{version} authentic save", resumed, world)
    return starter_closed, starter_open, fresh, restored


def migrate_copy(project, destination):
    args = (sys.executable, ROOT / "Tools/cnovels", "migrate-maps")
    migrated = json.loads(run(*args, project, "--output", destination))
    assert migrated["ok"], migrated
    plan = json.loads(run(*args, destination))
    assert plan["ok"] and not plan["files"], plan
    return destination


def check_release(player, scratch, version):
    scratch.mkdir()
    archive_release(RELEASES[version], scratch)
    starter, demo = scratch / OLD_STARTER, scratch / OLD_DEMO
    migrated_starter = migrate_copy(starter, scratch / "migrated-starter")
    migrated_demo = migrate_copy(demo, scratch / "migrated-demo")
    original = check_release_projects(player, scratch, version, starter, demo)
    migrated = check_release_projects(player, scratch, version, migrated_starter, migrated_demo)
    assert original == migrated, (version, original, migrated)
    upgraded = []
    for source in (migrated_starter, migrated_demo):
        output = scratch / f"v2-{source.name}"
        command = (sys.executable, ROOT / "Tools/cnovels", "migrate-scene-model")
        result = json.loads(run(*command, source, "--output", output))
        assert result["ok"] and result["changed"] == result["scenes"], result
        assert json.loads(run(*command, output))["changed"] == 0
        upgraded.append(output)
    assert check_release_projects(player, scratch, version, *upgraded) == original
    return original


def check_novel(player, scratch):
    project = scratch / "VisualNovelTest"
    shutil.copytree(ROOT / "Templates/Tutorials/VisualNovelTest", project,
                    ignore=shutil.ignore_patterns(".cnovels", "Output"))
    fresh = play(player, project, scratch, "--lang", "ru", inputs=VISUAL_NOVEL_BRANCH)
    branch = {"scene": "startup", "novel": "story", "gameVariables": {"light_on": False},
              "novelText": "Пойдём. Расскажешь мне по дороге.", "novelChoices": [],
              "novelSprites": ["Assets/Asset-Store/C-Novel/Visual-Novel/Art/mira.png", "",
                               "Assets/Asset-Store/C-Novel/Visual-Novel/Art/nika-surprised.png"]}
    played = expect("VisualNovelTest branch", fresh, branch)

    # Retain the authentic source alongside the slot and exercise Windows and Unix checkouts.
    story = project / "Assets/Novels/story.novel"
    source = (FIXTURES / "visual-novel-story.novel").read_bytes().replace(b"\r\n", b"\n")
    shutil.copytree(project / "Assets/Asset-Store/C-Novel/Visual-Novel/Art", project / "Assets/Art")
    branch["novelSprites"] = ["Assets/Art/mira.png", "", "Assets/Art/nika-surprised.png"]
    save = scratch / "novel-autosave.json"
    slot = scratch / "novel-autosave.json.profile/Saves/slot-1.json"
    slot.parent.mkdir(parents=True)
    shutil.copyfile(FIXTURES / "visual-novel-branch-slot.json", slot)
    reference = read_json(slot)
    for label, newline in (("LF", b"\n"), ("CRLF", b"\r\n")):
        story.write_bytes(source.replace(b"\n", newline))
        resumed = play(player, project, scratch, "--lang", "ru", "--save", save, inputs=LOAD_SLOT)
        restored = expect(f"VisualNovelTest authentic slot ({label})", resumed,
                          {**branch, "novelLine": reference["novel"]["line"],
                           "novelHistory": reference["novelHistory"]})
    continued = play(player, project, scratch, "--lang", "ru", "--save", save, inputs=(*LOAD_SLOT, "activate:next"))
    continuation = expect("VisualNovelTest advance after loading", continued,
                          {**branch, "novelText": "На лестнице мы услышали, как за дверью впервые за вечер стих дождь."})
    relative_slot = Path(".cnovels/PlaytestProfile/Saves/slot-1.json")
    (project / relative_slot).parent.mkdir(parents=True)
    shutil.copyfile(FIXTURES / "visual-novel-branch-slot.json", project / relative_slot)
    output = scratch / "v2-visual-novel"
    result = json.loads(run(sys.executable, ROOT / "Tools/cnovels", "migrate-scene-model", project, "--output", output))
    assert result["ok"] and (output / relative_slot).read_bytes() == (project / relative_slot).read_bytes(), result
    preview = scratch / "v2-novel-preview"
    preview.mkdir()
    copied_slot = play(player, output, scratch, "--lang", "ru", "--preview", preview, inputs=LOAD_SLOT)
    expect("VisualNovelTest loads migrated Playtest slot", copied_slot, restored)
    return played, restored, continuation


def check_map_props(player, scratch):
    project = scratch / "CratesAndBarricades"
    shutil.copytree(ROOT / "Templates/Tutorials/CratesAndBarricades", project,
                    ignore=shutil.ignore_patterns(".cnovels", "Output"))
    authored_map = project / "Assets/Maps/yard.map"
    original = authored_map.read_bytes()
    save = scratch / "yard-autosave.json"
    changes = ("activate:push-crate", "activate:build-barricade")
    played = play(player, project, scratch, "--save", save, inputs=(*changes, *SAVE_SLOT))
    resumed = play(player, project, scratch, "--save", save, inputs=("key:Escape", *LOAD_SLOT))
    state = {"scene": "yard", "map": "yard-map", "player": [96, 184],
             "mapObjects": {"crate": [128, 176], "barricade": [224, 96]}}
    if authored_map.read_bytes() != original:
        raise AssertionError("CratesAndBarricades changed the authored map during Play")
    return (expect("CratesAndBarricades Lua actions", played, state),
            expect("CratesAndBarricades restored map objects", resumed, state))


def replay(player, historical):
    with tempfile.TemporaryDirectory(prefix="cne-compatibility-") as temporary:
        scratch = Path(temporary)
        results = {version: check_release(player, scratch / version, version) for version in historical}
        results["VisualNovelTest"] = check_novel(player, scratch)
        results["CratesAndBarricades"] = check_map_props(player, scratch)
        return results


def main():
    if len(sys.argv) != 2:
        raise SystemExit(f"Usage: {Path(__file__).name} <cnovels_player>")
    player = Path(sys.argv[1]).resolve(strict=True)
    historical = RELEASES if (ROOT / ".git").exists() else ()
    if not historical:
        print("SKIP historical projects and 0.1.x saves: source distribution has no Git history.", flush=True)
    else:
        for revision in RELEASES.values():
            try:
                run("git", "cat-file", "-e", f"{revision}^{{commit}}")
            except RuntimeError as error:
                raise RuntimeError("Compatibility checks require a checkout with release history.") from error
    first, second = replay(player, historical), replay(player, historical)
    expect("Compatibility replays in two fresh directories", second, first)
    print(f"Two identical compatibility replays passed: {', '.join(first)}")


if __name__ == "__main__":
    main()
