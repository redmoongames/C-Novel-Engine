import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


player, tutorial, font = sys.argv[1:]
with tempfile.TemporaryDirectory(prefix="cne-novel-slots-") as directory:
    root = Path(directory)
    project = root / "Tutorial"
    shutil.copytree(tutorial, project)
    for id in ("startup", "portraits", "phone"):
        scene_file = project / f"Assets/Scenes/{id}.scene"
        scene = json.loads(scene_file.read_text(encoding="utf-8"))
        scene.setdefault("variables", {})["lamp_changed"] = False
        scene_file.write_text(json.dumps(scene, ensure_ascii=False), encoding="utf-8")
    story = project / "Assets/Novels/story.novel"
    # Put the branch dialogue inside a call to verify that the return address survives a restart.
    original = story.read_text(encoding="utf-8")
    branch = '        nika "Пойдём. Расскажешь мне по дороге."'
    assert branch in original
    story.write_text(
        original.replace(branch, "        call test_reply")
        .replace("            set game.light_on = false", "            set game.light_on = false\n            set scene.lamp_changed = true")
        + '\nlabel test_reply:\n'
        '    nika "Пойдём. Расскажешь мне по дороге."\n    return\n',
        encoding="utf-8",
    )
    save = root / "auto.json"
    slots = root / "auto.json.profile" / "Saves"
    state_file = root / "state.json"

    def run(*inputs, succeeds=True, frames=1, language=None):
        args = [value for command in inputs for value in ("--input", command)]
        locale = ["--lang", language] if language is not None else []
        result = subprocess.run(
            [player, "--project", str(project), "--font", font, "--window-size", "480x270", "--frames", str(frames),
             "--state", str(state_file), "--save", str(save), *locale, *args],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, timeout=12,
        )
        if not succeeds:
            assert result.returncode != 0 and "Canvas button not found or blocked" in result.stderr, result.stderr
            return None
        assert result.returncode == 0, result.stderr
        return json.loads(state_file.read_text(encoding="utf-8"))

    def button(id):
        return "activate:" + id

    initial = run()
    assert initial["scene"] == "menu" and not initial["novel"], initial
    opening = run(button("new-game"))
    assert opening["novelText"].startswith("The last bus had gone"), opening
    opening_ru = run(button("new-game"), language="ru")
    assert opening_ru["novelText"].startswith("Последний автобус ушёл"), opening_ru
    run(button("load-game"), button("slot-3"), succeeds=False)

    settings = run(button("open-settings"), button("text-larger"), button("volume-lower"), "key:Escape")
    assert settings["scene"] == "menu" and not settings["menu"], settings
    settings = run()
    assert settings["textSize"] == 125 and settings["masterVolume"] == 90, settings

    run(button("new-game"), button("novel-rollback"), succeeds=False)
    run(button("new-game"), button("novel-skip"), succeeds=False)
    second = run(button("new-game"), button("next"))
    assert len(second["novelHistory"]) == 2 and not second["novelCanSkip"], second
    skipped = run(button("new-game"), button("novel-skip"), frames=40)
    assert skipped["novelLine"] == second["novelLine"] and not skipped["novelPlayback"], skipped
    assert skipped["novelHistory"] == second["novelHistory"] and not skipped["novelCanSkip"], skipped

    reading = run(button("new-game"), button("novel-auto"), button("novel-history"), frames=205)
    assert reading["menu"] == "history" and reading["novelPlayback"] == "auto", reading
    assert len(reading["novelHistory"]) == 1 and not reading["novelChoices"], reading
    auto = run(button("new-game"), button("novel-auto"), frames=330)
    assert len(auto["novelChoices"]) == 2 and not auto["novelPlayback"], auto
    assert len(auto["novelHistory"]) == 2, auto
    skip = run(button("new-game"), button("novel-skip"), frames=50)
    assert skip["novelChoices"] == auto["novelChoices"] and not skip["novelPlayback"], skip

    for action, expected in (("play-portraits", "portraits"), ("play-phone", "phone")):
        variant = run(button(action), button("next"), button("next"))
        assert variant["scene"] == expected and len(variant["novelChoices"]) == 2, variant
        assert variant["novelHistory"][-1]["speakerId"] == "nika", variant
        branch_view = run(button(action), button("next"), button("next"), "key:2", button("novel-rollback"))
        assert branch_view["novelChoices"] == variant["novelChoices"], branch_view
        assert branch_view["novelHistory"] == variant["novelHistory"], branch_view

    start = (button("new-game"), button("next"), button("next"))
    save_menu = ("key:Escape", button("save-game"))
    waiting = run(*start, *save_menu, button("slot-1"))
    assert waiting["menu"] == "save" and waiting["pauseMenuOpen"] and len(waiting["novelChoices"]) == 2, waiting
    assert (slots / "slot-1.json").is_file()
    loaded = run(button("load-game"), button("slot-1"))
    for key in ("scene", "novel", "novelLine", "novelChoices", "novelBackground", "novelSprites", "gameVariables", "novelHistory"):
        assert loaded[key] == waiting[key], (key, loaded, waiting)
    assert not loaded["pauseMenuOpen"] and not loaded["menu"], loaded
    history = run(button("load-game"), button("slot-1"), button("novel-history"))
    assert history["menu"] == "history" and history["novelChoices"] == waiting["novelChoices"], history
    assert history["novelHistory"] == waiting["novelHistory"], history

    branch = run(button("load-game"), button("slot-1"), "key:2", *save_menu, button("slot-2"))
    assert branch["gameVariables"]["light_on"] is False and branch["novelSprites"][2].endswith("nika-surprised.png"), branch
    assert branch["sceneVariables"]["lamp_changed"] is True, branch
    assert [entry["choice"] for entry in branch["novelHistory"]] == [False, False, True, False], branch
    translations = json.loads((project / "Assets/Locales/en.json").read_text(encoding="utf-8"))
    assert translations[branch["novelHistory"][2]["text"]] == waiting["novelChoices"][1], branch
    loaded_branch = run(button("load-game"), button("slot-2"))
    for key in ("novelLine", "novelText", "novelSprites", "gameVariables", "novelHistory"):
        assert loaded_branch[key] == branch[key], (key, loaded_branch, branch)
    continued = run(button("load-game"), button("slot-2"), button("next"))
    assert continued["novelText"].startswith("On the stairs"), continued

    rollback = button("novel-rollback")
    dark_branch = (*start, "key:2", button("next"), button("novel-auto"))
    rewound_line = run(*dark_branch, rollback)
    for key in ("novelLine", "novelText", "novelSprites", "gameVariables", "sceneVariables", "novelHistory"):
        assert rewound_line[key] == branch[key], (key, rewound_line, branch)
    assert rewound_line["novelCanRollback"] and not rewound_line["novelPlayback"], rewound_line

    rewound_choice = run(*dark_branch, rollback, rollback)
    for key in ("novelLine", "novelChoices", "novelBackground", "novelSprites", "gameVariables", "sceneVariables", "novelHistory"):
        assert rewound_choice[key] == waiting[key], (key, rewound_choice, waiting)
    alternate = run(*dark_branch, rollback, rollback, "key:1", *save_menu, button("slot-3"))
    assert alternate["novelText"].startswith("Wait."), alternate
    assert alternate["gameVariables"] == waiting["gameVariables"] and alternate["sceneVariables"] == waiting["sceneVariables"], alternate
    assert alternate["novelSprites"] == waiting["novelSprites"], alternate
    assert alternate["novelHistory"][:2] == waiting["novelHistory"], alternate
    assert translations[alternate["novelHistory"][2]["text"]] == waiting["novelChoices"][0], alternate
    assert [entry["choice"] for entry in alternate["novelHistory"]] == [False, False, True, False], alternate
    assert branch["novelText"] not in [entry["text"] for entry in alternate["novelHistory"]], alternate
    loaded_alternate = run(button("load-game"), button("slot-3"))
    for key in ("novelText", "novelSprites", "gameVariables", "sceneVariables", "novelHistory"):
        assert loaded_alternate[key] == alternate[key], (key, loaded_alternate, alternate)
    run(button("load-game"), button("slot-2"), rollback, succeeds=False)

    original_slot = (slots / "slot-1.json").read_bytes()
    overwrite = (button("load-game"), button("slot-2"), *save_menu, button("slot-1"))
    warning = run(*overwrite)
    assert warning["menuNotice"] and (slots / "slot-1.json").read_bytes() == original_slot, warning
    run(*overwrite, button("slot-1"))
    assert (slots / "slot-1.json").read_bytes() != original_slot

    old_slot = json.loads((slots / "slot-2.json").read_text(encoding="utf-8"))
    del old_slot["novelHistory"]
    del old_slot["novel"]["session"]["compatibility"]
    (slots / "slot-3.json").write_text(json.dumps(old_slot), encoding="utf-8")
    old = run(button("load-game"), button("slot-3"))
    assert old["novelText"] == branch["novelText"] and len(old["novelHistory"]) == 1, old

    (slots / "slot-3.json").write_text("{ broken", encoding="utf-8")
    broken = run(*start, "key:Escape", button("load-game"), button("slot-3"), "key:Escape", "key:Escape")
    assert broken["novelChoices"] == waiting["novelChoices"] and not broken["pauseMenuOpen"], broken
    patched = 'Выйдем. Объяснишь мне по дороге.'
    story.write_text("# Copy edit\n" + story.read_text(encoding="utf-8").replace(
        'Пойдём. Расскажешь мне по дороге.', patched), encoding="utf-8")
    resumed_with_edit = run(button("load-game"), button("slot-2"), language="ru")
    assert resumed_with_edit["novelText"] == patched and resumed_with_edit["sceneVariables"]["lamp_changed"], resumed_with_edit
    assert resumed_with_edit["novelHistory"] == branch["novelHistory"], resumed_with_edit
    story.write_text(original, encoding="utf-8")
    slot = slots / "slot-2.json"
    before_failed_restore = slot.read_bytes()
    stale = run(button("load-game"), button("slot-2"))
    assert stale["scene"] == "menu" and stale["menu"] == "load" and stale["menuNotice"], stale
    assert slot.read_bytes() == before_failed_restore
