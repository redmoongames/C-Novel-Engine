"""Prepare and verify the voiced VisualNovelTest release scenario."""

import argparse
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import wave


STARTER = Path(__file__).resolve().parents[1] / "Templates/Tutorials/VisualNovelTest"
BRANCH_LINE = "Пойдём. Расскажешь мне по дороге."
CHOICE = "Погасим лампу. Уже пора."
LAST_LINE = "На лестнице мы услышали, как за дверью впервые за вечер стих дождь."


def prepare(template, destination):
    template = template.resolve()
    destination = destination.resolve()
    if destination.is_relative_to(template):
        raise ValueError("Choose a destination outside the template")
    story = Path("Assets/Novels/story.novel")
    text = (template / story).read_text(encoding="utf-8")
    dialogue = f'        nika "{BRANCH_LINE}"'
    if text.count(dialogue) != 1:
        raise ValueError("The VisualNovelTest branch line was not found exactly once")

    shutil.copytree(template, destination, ignore=shutil.ignore_patterns(".cnovels", "Output"))
    relative_voice = "Assets/Audio/release-voice.wav"
    voice = destination / relative_voice
    voice.parent.mkdir(parents=True, exist_ok=True)
    sample_rate = 8000
    frames = bytearray()
    for index in range(2 * sample_rate):
        time = index / sample_rate
        envelope = min(1., time * 10, (2 - time) * 10)
        amplitude = int(4000 * envelope * math.sin(2 * math.pi * 440 * time))
        frames.extend(struct.pack("<h", amplitude))
    with wave.open(str(voice), "wb") as stream:
        stream.setparams((1, 2, sample_rate, 0, "NONE", "not compressed"))
        stream.writeframes(frames)
    (destination / story).write_text(
        text.replace(dialogue, f'        voice "{relative_voice}"\n{dialogue}'), encoding="utf-8")
    return destination


def verify(player, project, font, work):
    state_file = work / "state.json"
    save = work / "autosave.json"
    command = [player.resolve(), "--window-size", "480x270", "--frames", "2",
               "--state", state_file, "--save", save]
    if project is not None:
        command.extend(("--project", project.resolve()))
    if font is not None:
        command.extend(("--font", font.resolve()))
    environment = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software", SDL_AUDIODRIVER="dummy")

    def run(*inputs):
        state_file.unlink(missing_ok=True)
        arguments = [value for instruction in inputs for value in ("--input", instruction)]
        result = subprocess.run([*command, *arguments], cwd=work, env=environment,
                                stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, timeout=12)
        if result.returncode:
            raise RuntimeError(f"Player exited with {result.returncode} for {inputs}: {result.stderr}")
        return json.loads(state_file.read_text(encoding="utf-8"))

    open_choice = ("activate:new-game", "activate:next", "activate:next")
    waiting = run(*open_choice, "key:Escape", "activate:save-game", "activate:slot-2")
    assert waiting["menu"] == "save" and len(waiting["novelChoices"]) == 2, waiting
    load_choice = ("activate:load-game", "activate:slot-2")
    reopened = run(*load_choice)
    for key in ("scene", "novel", "novelLine", "novelChoices", "novelBackground", "novelSprites"):
        assert reopened[key] == waiting[key], (key, reopened)

    kept = run(*load_choice, "choose:1", "activate:next", "activate:next")
    assert kept["scene"] == "ending" and not kept["novel"] and kept["gameVariables"]["light_on"] is True, kept
    assert kept["novelHistory"][-1]["text"] == "Мы остались у окна, пока не начал падать снег.", kept

    branch_inputs = (*load_choice, "choose:2")
    branch = run(*branch_inputs)
    assert branch["scene"] == "startup" and not branch["map"] and branch["novel"] == "story", branch
    assert branch["novelText"] == "Let’s go. You can tell me on the way." and branch["novelVoicePlaying"], branch
    assert branch["gameVariables"]["light_on"] is False, branch
    choices = [entry["text"] for entry in branch["novelHistory"] if entry["choice"]]
    assert choices == [CHOICE], branch

    saved = run(*branch_inputs, "key:Escape", "activate:save-game", "activate:slot-1")
    slot = save.with_suffix(".json.profile") / "Saves/slot-1.json"
    assert saved["menu"] == "save" and slot.is_file(), saved
    load = ("activate:load-game", "activate:slot-1")
    resumed = run(*load)
    for key in ("scene", "novel", "novelLine", "novelText", "novelSprites", "gameVariables", "novelHistory"):
        assert resumed[key] == branch[key], (key, resumed)
    assert resumed["novelVoicePlaying"] and not resumed["menu"], resumed

    last = run(*load, "activate:next")
    assert last["novelText"] == "On the stairs, we heard the rain outside the door ease for the first time that evening." and not last["novelVoicePlaying"], last
    ending = run(*load, "activate:next", "activate:next", "activate:novel-history")
    assert ending["scene"] == "ending" and not ending["novel"] and ending["menu"] == "history", ending
    assert ending["gameVariables"]["light_on"] is False and not ending["novelVoicePlaying"], ending
    assert ending["novelHistory"][:-1] == branch["novelHistory"], ending
    assert ending["novelHistory"][-1]["text"] == LAST_LINE, ending
    print("Release novel passed: restore open choice, both endings, voice, choice history, branch resume")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    materialize = commands.add_parser("prepare", help="copy the tutorial and generate its test audio")
    materialize.add_argument("output", type=Path)
    materialize.add_argument("--template", type=Path, default=STARTER)
    check = commands.add_parser("verify", help="run a prepared or packaged project with the given Player")
    check.add_argument("player", type=Path)
    project_source = check.add_mutually_exclusive_group()
    project_source.add_argument("--project", type=Path, help="already prepared project or manifest")
    project_source.add_argument("--template", type=Path, help="make a temporary voiced copy of this tutorial")
    check.add_argument("--font", type=Path, help="use only for the unbundled Player")
    args = parser.parse_args()
    if args.command == "prepare":
        print(prepare(args.template, args.output))
        return
    with tempfile.TemporaryDirectory(prefix="cne-release-novel-") as directory:
        work = Path(directory)
        project = prepare(args.template, work / "project") if args.template else args.project
        verify(args.player, project, args.font, work)


if __name__ == "__main__":
    main()
