"""Prepare the acceptance chapter and exercise the unpacked Windows Player."""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from ReleaseNovel import STARTER, prepare


VOICE = "Listen while the full recording plays."
FIRST_PAGE = "Café. The pink word lands first."
SECOND_PAGE = "Second page. Tokyo stays together."
PACKAGE = STARTER.parents[2] / "Assets/Asset-Store/C-Novel/Visual-Novel/0.5.0/Content"


def materialize(output):
    prepare(STARTER, output)
    assets = output / "Assets"
    shutil.copyfile(PACKAGE / "Audio/voice-ah.wav", assets / "Audio/typing.wav")
    shutil.copyfile(PACKAGE / "Audio/LICENSE.txt", assets / "Audio/LICENSE.txt")
    shutil.copyfile(PACKAGE / "UI/reading-story.ui", assets / "UI/story.ui")
    script = assets / "Novels/story.novel"
    declarations = script.read_text(encoding="utf-8").split("label start:", 1)[0]
    script.write_text(declarations + '''label start:
    scene room
    show mira mira_waiting at left
    show nika nika_waiting at right
    mira "[style=wine]Café[/style]. The pink word lands first.[page]Second page. [ruby=とうきょう]Tokyo[/ruby] stays together." id qa_delivery
    voice "Assets/Audio/release-voice.wav"
    nika "Listen while the full recording plays." id qa_voice

    menu id qa_decision:
        "Stay by the window." id qa_stay:
            set game.light_on = true
        "Go home." id qa_leave:
            set game.light_on = false
    load_scene "ending"
''', encoding="utf-8")
    manifest = output / "project.cnproj"
    project = json.loads(manifest.read_text(encoding="utf-8"))
    project.update(
        name="Visual Novel Acceptance",
        packageName="visual-novel-acceptance",
        novelTextStyles={"wine": "#F2A4C5"},
        novelDelivery={"lines": {
            "qa_delivery": {"cps": 11, "effect": "bounce", "duration": .25, "height": 14, "accentFlash": .4,
                            "sound": "Assets/Audio/typing.wav", "soundEvery": 2, "soundGain": .55, "pitchVariation": .1},
            "qa_voice": {"cps": 16, "waitVoice": True}
        }},
    )
    manifest.write_text(json.dumps(project, indent=2) + "\n", encoding="utf-8")
    locale = assets / "Locales/ru.json"
    translations = json.loads(locale.read_text(encoding="utf-8"))
    translations.update({
        "novel.qa_delivery": "[style=wine]Кафе́[/style]. Розовое слово падает первым.[page]Вторая страница. [ruby=とうきょう]東京[/ruby] появляется целиком.",
        "novel.qa_voice": "Послушайте полную запись.",
        "novel.qa_stay": "Остаться у окна.",
        "novel.qa_leave": "Пойти домой.",
    })
    locale.write_text(json.dumps(translations, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def verify(player, project, work):
    state = work / "state.json"
    save = work / "qa.json"
    environment = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software", SDL_AUDIODRIVER="dummy")
    player = player.resolve()

    def run(*inputs, frames=4):
        command = [player, "--window-size", "480x270", "--lang", "en", "--frames", str(frames),
                   "--state", state, "--save", save]
        if project is not None:
            command.extend(("--project", project.resolve()))
        for event in inputs:
            command.extend(("--input", event))
        result = subprocess.run(command, cwd=work, env=environment, capture_output=True, timeout=30)
        if result.returncode:
            raise RuntimeError(result.stderr.decode("utf-8", errors="replace"))
        return json.loads(state.read_text(encoding="utf-8"))

    first = ("activate:new-game",)
    second = (*first, "key:Return", "key:Return")
    menu = ("key:Escape", "key:Tab", "key:Return")
    revealing = run(*first)
    assert revealing["novelRevealing"] and revealing["novelPageOffset"] == 0, revealing
    assert revealing["novelText"].startswith(FIRST_PAGE), revealing
    paused = run(*second, "key:Escape")
    assert paused["novelRevealing"] and paused["novelPageOffset"] > 0, paused
    saved = run(*second, *menu, "activate:slot-1")
    assert saved["menu"] == "save" and saved["novelPageOffset"] == paused["novelPageOffset"], saved
    restored = run("activate:load-game", "activate:slot-1")
    assert restored["novelPageOffset"] == saved["novelPageOffset"] and not restored["novelRevealing"], restored
    slot_path = Path(str(save) + ".profile") / "Saves/slot-1.json"
    assert json.loads(slot_path.read_text(encoding="utf-8"))["caption"] == SECOND_PAGE

    voiced = run(*first, "advance-line", *menu, "activate:slot-2")
    assert voiced["menu"] == "save" and voiced["novelText"] == VOICE and voiced["novelVoicePlaying"], voiced
    restored_voice = run("activate:load-game", "activate:slot-2")
    assert restored_voice["novelText"] == VOICE and not restored_voice["novelVoicePlaying"], restored_voice
    branch = run("activate:load-game", "activate:slot-2", "activate:next", "choose-id:qa_leave")
    assert branch["scene"] == "ending" and branch["gameVariables"]["light_on"] is False, branch
    print("Unpacked Visual Novel Player passed: reveal, pause, page caption, restore, voice and choice")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    setup = commands.add_parser("prepare")
    setup.add_argument("output", type=Path)
    check = commands.add_parser("verify")
    check.add_argument("player", type=Path)
    check.add_argument("--project", type=Path)
    args = parser.parse_args()
    if args.command == "prepare":
        materialize(args.output)
    else:
        with tempfile.TemporaryDirectory(prefix="cne-vn-acceptance-") as work:
            verify(args.player, args.project, Path(work))


if __name__ == "__main__":
    main()
