import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


player, project, font = sys.argv[1:]
base = [player, "--project", project, "--font", font]
story = Path(project) / "Assets/Novels/medical.novel"

with tempfile.TemporaryDirectory(prefix="cne-novel-workflow-") as work:
    session = Path(work)
    state_file = session / "state.json"
    (session / "scenes.json").write_text("{}", encoding="utf-8")

    def snapshot(*args, frames=2, hold_right=False):
        if hold_right:
            # SDL_SCANCODE_D is the same packet the embedded Studio viewport sends.
            (session / "input-0.json").write_text('[{"kind":"down","key":7}]', encoding="utf-8")
            args += ("--preview", work, "--embedded-preview", "1")
        result = subprocess.run(
            [*base, "--frames", str(frames), "--state", str(state_file), *args],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, timeout=12,
        )
        assert result.returncode == 0, result.stderr
        return json.loads(state_file.read_text(encoding="utf-8"))

    intro = snapshot("--activate", "medical-episode")
    assert intro["scene"] == "medical-prologue" and not intro["map"], intro
    assert intro["novelBackground"] and sum(bool(asset) for asset in intro["novelSprites"]) == 2, intro
    second = snapshot("--scene", "medical-prologue", "--activate", "next")
    assert second["novelText"] != intro["novelText"] and second["novelSprites"] == intro["novelSprites"], second
    assert second["novelBackground"] == intro["novelBackground"], second
    entered = snapshot("--scene", "medical-prologue", "--advance", "3")
    assert entered["scene"] == "medical-ward" and not entered["novel"], entered

    ward = ("--scene", "medical-ward")
    conversation = ("--interact", "operator")
    menu = (*ward, *conversation, "--input", "key:Return")
    waiting = snapshot(*menu, "--input", "key:Return")
    assert len(waiting["novelChoices"]) == 2 and not waiting["doors"]["medical-door"], waiting
    assert waiting["novelSprites"][0], waiting
    declined = snapshot(*menu, "--input", "choose:2")
    assert not declined["doors"]["medical-door"], declined
    accepted = snapshot(*menu, "--input", "choose:1")
    assert accepted["gameVariables"]["medical_door_open"] and accepted["doors"]["medical-door"], accepted
    assert accepted["novelSprites"][0] != waiting["novelSprites"][0], accepted

    baseline = snapshot(*ward, frames=25, hold_right=True)
    frozen = snapshot(*ward, "--novel", "medical-conversation", frames=25, hold_right=True)
    assert frozen["player"] == entered["player"] and baseline["player"][0] > frozen["player"][0], frozen
    released = snapshot(*ward, "--novel", "medical-conversation", "--advance", "1",
                        "--input", "choose:1", "--input", "advance", frames=25, hold_right=True)
    assert released["player"][0] > frozen["player"][0] and not released["novel"], released

    on_air = snapshot(*ward, "--interact", "medical-handset", frames=25, hold_right=True)
    assert on_air["player"][0] > frozen["player"][0] and on_air["novelVoicePlaying"], on_air
    assert on_air["sceneVariables"]["radio_used"] and on_air["novel"] == "medical-broadcast", on_air
    pause_project = session / "pause-project"
    shutil.copytree(project, pause_project)
    manifest_path = pause_project / "project.cnproj"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    manifest["pauseMenu"] = "Assets/UI/test-pause.ui"
    manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
    (pause_project / manifest["pauseMenu"]).write_text(
        '<rml version="2" role="rpg" input="modal" focus="resume">'
        '<body><button id="resume" data-action="pause.resume">Resume</button></body></rml>',
        encoding="utf-8",
    )
    pause_args = (*ward, "--project", str(pause_project), "--interact", "medical-handset", "--input", "key:Escape")
    paused_line = snapshot(*pause_args)
    assert paused_line["pauseMenuOpen"] and paused_line["novelVoicePlaying"], paused_line
    resumed_line = snapshot(*pause_args, "--input", "key:Escape")
    assert not resumed_line["pauseMenuOpen"] and resumed_line["novelVoicePlaying"], resumed_line
    assert resumed_line["novel"] == paused_line["novel"] and resumed_line["novelLine"] == paused_line["novelLine"], resumed_line
    passed_input = snapshot(*ward, "--novel", "medical-broadcast", "--input", "key:E")
    assert passed_input["novel"] == "medical-conversation", passed_input
    radio_branch = snapshot(*menu, "--input", "choose:1", "--input", "advance",
                            "--input", "interact:medical-handset", frames=170)
    assert radio_branch["novelText"] == "Дверь уже открыта, можешь проходить.", radio_branch
    ended = snapshot(*ward, "--novel", "medical-broadcast", frames=385)
    assert not ended["novel"], ended

    original = story.read_text(encoding="utf-8")
    draft = original + '\nlabel preview_only:\n    call draft_line\n    return\n\nlabel draft_line:\n    "Unsaved draft."\n    return\n'
    (session / "novel-sources.json").write_text(
        json.dumps({"Assets/Novels/medical.novel": draft}), encoding="utf-8"
    )
    preview = snapshot(*ward, "--preview", work, "--novel", "medical-conversation", "--novel-entry", "preview_only")
    assert preview["novelText"] == "Unsaved draft." and preview["novelBlock"] == "preview_only", preview
    finished = snapshot(*ward, "--preview", work, "--novel", "medical-conversation", "--novel-entry", "preview_only",
                        "--input", "advance")
    assert not finished["novel"] and story.read_text(encoding="utf-8") == original, finished

    legacy = snapshot("--scene", "prologue", "--input", "advance")
    assert legacy["scene"] == "mansion", legacy
    legacy_radio = snapshot("--scene", "interactions", "--interact", "radio")
    assert legacy_radio["novel"] == "radio-response" and legacy_radio["doors"]["medical-door"], legacy_radio
