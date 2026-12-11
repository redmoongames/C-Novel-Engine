"""Exercise the real RmlUi input, localized history, profile flags and large backgrounds."""

import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import wave
import zlib


def write_json(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False), encoding="utf-8")


def png_chunk(kind, data):
    body = kind + data
    return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))


def write_test_background(path, color=(30, 180, 90)):
    width, height = 1280, 720
    rows = (b"\x00" + bytes(color) * width) * height
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
                     + png_chunk(b"IDAT", zlib.compress(rows)) + png_chunk(b"IEND", b""))


def bitmap_pixel(bitmap, x, y):
    pixels_at = struct.unpack_from("<I", bitmap, 10)[0]
    width, height = struct.unpack_from("<ii", bitmap, 18)
    depth = struct.unpack_from("<H", bitmap, 28)[0]
    stride = ((width * depth + 31) // 32) * 4
    offset = pixels_at + (abs(height) - y - 1 if height > 0 else y) * stride + x * (depth // 8)
    return bitmap[offset:offset + 3]


player, prepare, tutorial, font = map(Path, sys.argv[1:])
with tempfile.TemporaryDirectory(prefix="cne-novel-interactive-") as directory:
    root = Path(directory)
    project = root / "Project"
    shutil.copytree(tutorial, project)
    assets = project / "Assets"
    manifest_file = project / "project.cnproj"
    manifest = json.loads(manifest_file.read_text(encoding="utf-8"))
    manifest["profileVariables"] = {"pilot_ending": False}
    manifest["novelTextStyles"] = {"wine": "#F2A4C5"}
    write_json(manifest_file, manifest)
    for name in ("startup", "portraits", "phone"):
        scene_file = assets / f"Scenes/{name}.scene"
        scene = json.loads(scene_file.read_text(encoding="utf-8"))
        scene["variables"] = {"player_name": ""}
        write_json(scene_file, scene)

    background = assets / "Art/test-background.png"
    background.parent.mkdir(exist_ok=True)
    write_test_background(background)
    audio = assets / "PilotAudio"
    audio.mkdir()
    for name in ("window", "depart", "knock", "voice-ah"):
        with wave.open(str(audio / f"{name}.wav"), "wb") as clip:
            clip.setparams((1, 2, 22050, 0, "NONE", "not compressed"))
            clip.writeframes(b"\x00\x00" * 22050)
    story = assets / "Novels/story.novel"
    story.write_text('''image room "Assets/Art/test-background.png"
label start:
    scene room
    bgm "Assets/PilotAudio/window.wav"
    "Welcome" id pilot_start
    input scene.player_name "Your name?"
    "[b]Hello[/b], {scene.player_name}." id pilot_hello
    if profile.pilot_ending:
        "You have been here before."
    menu:
        "Stay":
            set game.light_on = true
        "Go, {scene.player_name}." id pilot_go:
            set game.light_on = false
            set profile.pilot_ending = true
            bgm "Assets/PilotAudio/depart.wav"
            sfx "Assets/PilotAudio/knock.wav"
    set scene.player_name = "Changed"
    "We should go."
    bgm stop
    load_scene "ending"
''', encoding="utf-8")
    layout = assets / "UI/story.ui"
    input_form = """<div data-if="novel_input">
      <input id="novel-answer" type="text" maxlength="256" data-value="novel_input_draft"
             data-event-change="edit_novel_input()" />
      <button id="novel-submit" data-key="Return" data-event-click="submit_novel_input()">Confirm</button>
      <button id="novel-cancel" data-action="novel.cancel_input">Cancel</button>
    </div>"""
    layout.write_text(layout.read_text(encoding="utf-8").replace(
        '<button id="next"', input_form + '\n      <button id="next"', 1), encoding="utf-8")
    locale = assets / "Locales/ru.json"
    translations = json.loads(locale.read_text(encoding="utf-8"))
    translations.update({"novel.pilot_hello": "{scene.player_name}, [style=wine]привет[/style]!",
                         "novel.pilot_go": "Уходим, {scene.player_name}."})
    write_json(locale, translations | {"novel.pilot_hello": "Привет, [style=missing]{scene.player_name}[/style]!"})
    invalid = subprocess.run([prepare, manifest_file], capture_output=True, text=True, timeout=15)
    assert invalid.returncode != 0 and "Unknown novel text style: missing" in invalid.stdout + invalid.stderr, invalid.stdout + invalid.stderr
    write_json(locale, translations)
    prepared = subprocess.run([prepare, manifest_file], capture_output=True, text=True, timeout=15)
    assert prepared.returncode == 0, prepared.stdout + prepared.stderr
    files = json.loads(prepared.stdout)["files"]
    assert all(any(name.endswith("/" + asset) for name in files) for asset in ("depart.wav", "knock.wav")), files

    save = root / "game.json"
    state_path = root / "state.json"

    def run(*inputs, shot=None, size="1280x720", language="ru", denied=False, frames=1, scene=None):
        args = [value for command in inputs for value in ("--input", command)]
        screenshot = ["--shot", shot] if shot else []
        start_scene = ["--scene", scene] if scene else []
        result = subprocess.run([player, "--project", project, "--font", font, "--lang", language, "--frames", str(frames),
                                 "--window-size", size, "--state", state_path, "--save", save, *start_scene, *screenshot, *args],
                                capture_output=True, text=True, timeout=20)
        if denied:
            assert result.returncode != 0 and "Unavailable dialogue choice" in result.stderr, result.stderr
            return None
        assert not result.returncode, result.stdout + result.stderr
        return json.loads(state_path.read_text(encoding="utf-8"))

    start = ("activate:new-game", "activate:next")
    name = "Мари & Том"
    draft = run(*start, "text:" + name, "key:Escape", "activate:save-game", "activate:slot-1")
    assert draft["novelInput"] and draft["novelInputDraft"] == name, draft
    restored = run("activate:load-game", "activate:slot-1")
    assert restored["novelInput"] and restored["novelInputDraft"] == name, restored
    assert restored["novelMusic"].endswith("window.wav"), restored

    greeting = run("activate:load-game", "activate:slot-1", "key:Return")
    assert greeting["novelText"] == name + ", привет!", greeting
    assert greeting["sceneVariables"]["player_name"] == name, greeting
    assert greeting["novelHistory"][-1]["arguments"]["scene.player_name"] == name, greeting

    translations["novel.pilot_hello"] = "Привет, {scene.player_name}!"
    write_json(locale, translations)
    changed_locale = run("activate:load-game", "activate:slot-1", "activate:novel-submit", "activate:next", "choose:2")
    assert changed_locale["novelProfile"]["pilot_ending"] is True, changed_locale
    assert changed_locale["novelHistory"][-3]["arguments"]["scene.player_name"] == name, changed_locale
    assert changed_locale["sceneVariables"]["player_name"] == "Changed", changed_locale
    assert changed_locale["novelMusic"].endswith("depart.wav"), changed_locale

    rewind = run(*start, "activate:novel-cancel", "activate:next", "activate:next", "choose:2", "activate:novel-rollback")
    assert rewind["novelProfile"]["pilot_ending"] is True and rewind["gameVariables"]["light_on"] is True, rewind
    assert rewind["novelMusic"].endswith("window.wav"), rewind
    from_old_slot = run("activate:load-game", "activate:slot-1", "activate:novel-submit", "activate:next")
    assert from_old_slot["novelText"] == "You have been here before.", from_old_slot

    shot = root / "background.bmp"
    run("activate:new-game", shot=shot)
    background_pixel = bitmap_pixel(shot.read_bytes(), 10, 10)
    assert background_pixel == bytes((90, 180, 30)), background_pixel

    # Gameplay policies stay available with a custom Canvas and no history screen.
    del manifest["historyMenu"]
    write_json(manifest_file, manifest)
    independent = run(*start, "activate:novel-rollback")
    assert independent["novelText"] == "Welcome" and independent["novelProfile"]["pilot_ending"], independent

    paragraph = "[b]" + ("A long line of words, including cafe\u0301 and an unbroken example. " * 13).strip() + "[/b]"
    source = f'label start:\n    "Short first page.[page]{paragraph}" id page_demo\n    "The next line."\n'
    story.write_text(source, encoding="utf-8")
    translations["novel.page_demo"] = "Начало.[page]" + ("Длинный абзац с цветовым акцентом и переносами. " * 18).strip()
    write_json(locale, translations)
    largest = run("activate:open-settings", "activate:text-larger", "activate:text-larger", "key:Escape")
    assert largest["textSize"] == 150, largest
    for slot, size, height, language in ((2, "480x270", 270, "ru"), (3, "960x540", 540, "en")):
        page = run("activate:new-game", size=size, language=language)
        assert page["novelPageCount"] >= 3 and 0 < page["novelDialogueHeight"] <= height / 2 + 1, page
        following = run("activate:new-game", "activate:next", size=size, language=language)
        assert following["novelLine"] == page["novelLine"] and following["novelPageOffset"] > 0, following
        assert 0 < following["novelDialogueHeight"] <= height / 2 + 1, following
        assert len(following["novelHistory"]) == 1, following
        restored = run("activate:new-game", "activate:next", "key:Escape", "key:Tab", "key:Return", f"activate:slot-{slot}",
                       size=size, language=language)
        assert restored["menu"] == "save" and restored["novelPageOffset"] == following["novelPageOffset"], restored
        slot_path = Path(str(save) + ".profile") / "Saves" / f"slot-{slot}.json"
        caption = json.loads(slot_path.read_text(encoding="utf-8"))["caption"]
        prefix = "Длинный абзац" if language == "ru" else "A long line"
        assert caption.startswith(prefix) and "[b]" not in caption and "[page]" not in caption, caption
        loaded = run("activate:load-game", f"activate:slot-{slot}", size=size, language=language)
        assert loaded["novelPageOffset"] == following["novelPageOffset"], loaded
        rolled_back = run("activate:new-game", "activate:next", "activate:novel-rollback", size=size, language=language)
        assert rolled_back["novelPageOffset"] == 0 and rolled_back["novelLine"] == page["novelLine"], rolled_back

    next_background = assets / "Art/test-next-background.png"
    write_test_background(next_background, color=(90, 40, 220))
    story.write_text('''character host "Host"
image room "Assets/Art/test-background.png"
image next_room "Assets/Art/test-next-background.png"
image sprite "Assets/Asset-Store/C-Novel/Visual-Novel/Art/mira.png"
label start:
    scene room
    show host sprite at left
    "First room."
    background next_room with crossfade 5
    "The host is still here."
    scene room with fade .3
    "The set has cleared."
''', encoding="utf-8")
    prepared = subprocess.run([prepare, manifest_file], capture_output=True, text=True, timeout=15)
    assert prepared.returncode == 0 and "test-next-background.png" in prepared.stdout, prepared.stdout + prepared.stderr
    blended = run("activate:new-game", "activate:next")
    assert blended["novelBackground"].endswith("test-next-background.png"), blended
    assert blended["novelPreviousBackground"].endswith("test-background.png") and blended["novelSprites"][0], blended
    cleared = run("activate:new-game", "activate:next", "activate:next")
    assert cleared["novelPreviousBackground"].endswith("test-next-background.png") and not any(cleared["novelSprites"]), cleared
    rolled_back = run("activate:new-game", "activate:next", "activate:novel-rollback")
    assert rolled_back["novelBackground"].endswith("test-background.png") and not rolled_back["novelPreviousBackground"], rolled_back

    save = root / "stage-and-choices.json"
    manifest["profileVariables"]["route_unlocked"] = False
    write_json(manifest_file, manifest)
    declarations = "".join(f'character actor_{i} "Actor {i}"\n' for i in range(5))
    blocking = 'Four entries need room to wrap onto multiple lines, including the final entry below the visible area. ' * 2
    story.write_text(declarations + f'''image room "Assets/Art/test-background.png"
image sprite "Assets/Asset-Store/C-Novel/Visual-Novel/Art/mira.png"
label start:
    scene room
    show actor_0 sprite at 14 92 layer 0
    show actor_1 sprite at 33 91 layer 1 with fade
    show actor_2 sprite at 50 90 layer 1
    show actor_3 sprite at 58 89 layer 1
    show actor_4 sprite at 79 90 layer 3
    "Five."
    hide actor_2 with fade
    jump gate
label gate:
    menu:
        "Unlock this route. {blocking}" id unlock:
            set profile.route_unlocked = true
            jump gate
        "Secret" id secret if profile.route_unlocked:
            "Secret room."
        "Locked. {blocking}" id locked if profile.route_unlocked disable "Find the key.":
            "Locked room."
        "Last. {blocking}" id last:
            "Last room."
    menu:
        "Impossible" id impossible if not game.light_on:
            "Unexpected."
        else:
            "Nothing available." id empty_menu
''', encoding="utf-8")
    placed = run("activate:new-game")
    assert len(placed["novelPlacedActors"]) == 5 and placed["novelPlacedActors"][4]["layer"] == 3, placed
    menu = run("activate:new-game", "activate:next", size="480x270")
    assert menu["novelChoiceIds"] == ["unlock", "locked", "last"] and menu["novelChoiceEnabled"] == [True, False, True], menu
    assert [choice["id"] for choice in menu["novelHiddenChoices"]] == ["secret"], menu
    assert len(menu["novelPlacedActors"]) == 4, menu
    run("activate:new-game", "activate:next", "choose:2", denied=True)
    run("activate:new-game", "activate:next", "key:Escape", "activate:save-game", "activate:slot-1")
    unlocked = run("activate:new-game", "activate:next", "choose:1")
    assert unlocked["novelChoiceIds"] == ["unlock", "secret", "locked", "last"] and all(unlocked["novelChoiceEnabled"]), unlocked
    restored = run("activate:load-game", "activate:slot-1")
    assert restored["novelProfile"]["route_unlocked"] is True and restored["novelChoiceIds"] == menu["novelChoiceIds"], restored
    assert restored["novelHiddenChoices"] == menu["novelHiddenChoices"], restored
    assert restored["novelPlacedActors"] == menu["novelPlacedActors"], restored
    empty_menu = run("activate:load-game", "activate:slot-1", "activate:choice-last", "activate:next", size="480x270")
    assert empty_menu["novelText"] == "Nothing available.", empty_menu

    route_path = root / "story-route.json"
    write_json(route_path, {"schema": 1, "scene": "startup", "novel": "story", "entry": "start",
                            "variables": {"profile": {"route_unlocked": False}},
                            "steps": ["advance-line", "choose-id:last", "advance-line"], "expectLine": "empty_menu"})
    persisted = Path(str(save) + ".profile") / "novel-flags.json"
    before_route = persisted.read_bytes()
    result = subprocess.run([player, "--project", project, "--font", font, "--window-size", "480x270",
                             "--novel-route", route_path, "--frames", "1", "--state", state_path, "--save", save],
                            capture_output=True, text=True, timeout=20)
    assert result.returncode == 0, result.stdout + result.stderr
    replayed = json.loads(state_path.read_text(encoding="utf-8"))
    assert replayed["novelText"] == "Nothing available." and replayed["novelProfile"]["route_unlocked"] is False, replayed
    assert persisted.read_bytes() == before_route
    obsolete = json.loads(route_path.read_text(encoding="utf-8"))
    obsolete["steps"][1] = "choose-id:removed_choice"
    write_json(route_path, obsolete)
    invalid_route = subprocess.run([player, "--project", project, "--font", font, "--window-size", "960x540",
                                    "--novel-route", route_path, "--frames", "1", "--save", save],
                                   capture_output=True, text=True, timeout=20)
    assert invalid_route.returncode and "Unavailable novel choice ID: removed_choice" in invalid_route.stderr, invalid_route.stderr
    assert persisted.read_bytes() == before_route

    save = root / "ending-progress.json"
    manifest["novelEndings"] = {f"ending_{i}": f"Ending {i}" for i in range(10)}
    write_json(manifest_file, manifest)
    story.write_text('''label start:
    "Before ending."
    ending ending_3
    "The ending."
''', encoding="utf-8")
    observed = run("activate:new-game", "key:Escape", "activate:save-game", "activate:slot-1")
    assert observed["novelEndingsSeen"] == [], observed
    completed = run("activate:load-game", "activate:slot-1", "activate:next")
    assert completed["novelEndingsSeen"] == ["ending_3"] and completed["novelCompletedRuns"] == 1, completed
    replay = run("activate:load-game", "activate:slot-1", "activate:next")
    assert replay["novelEndingsSeen"] == ["ending_3"] and replay["novelCompletedRuns"] == 1, replay
    new_run = run("activate:new-game", "activate:next")
    assert new_run["novelEndingsSeen"] == ["ending_3"] and new_run["novelCompletedRuns"] == 2, new_run

    manifest["novelDelivery"] = {
        "default": {"cps": 0, "sound": "Assets/PilotAudio/voice-ah.wav"},
        "novels": {"Assets/Novels/story.novel": {"cps": 0}},
        "characters": {"host": {"cps": 12}},
        "lines": {"slow": {"cps": 1, "sound": ""}, "instant": {"cps": 0}, "host_bounce": {"effect": "bounce"}},
    }
    write_json(manifest_file, manifest)
    story.write_text('''character host "Host"
label start:
    "This starts slowly, including [ruby=東京]Tokyo[/ruby]." id slow
    host "This appears immediately." id instant
    host "The host types this without a line speed override." id host_bounce
    "The narrator inherits the novel speed." id novel_default
''', encoding="utf-8")
    typing = run("activate:new-game")
    assert typing["novelRevealing"] and typing["novelText"].endswith("Tokyo."), typing
    shown = run("activate:new-game", "activate:next")
    assert not shown["novelRevealing"] and shown["novelLine"] == typing["novelLine"], shown
    instant = run("activate:new-game", "activate:next", "activate:next")
    assert instant["novelText"] == "This appears immediately." and not instant["novelRevealing"], instant
    inherited = run("activate:new-game", "advance-line", "advance-line")
    assert inherited["novelRevealing"] and inherited["novelText"].startswith("The host types"), inherited
    narrator = run("activate:new-game", "advance-line", "advance-line", "advance-line")
    assert not narrator["novelRevealing"] and narrator["novelText"] == "The narrator inherits the novel speed.", narrator
    for language, line in (("ar", "السلام عليكم"), ("he", "שלום וברכה")):
        write_json(assets / f"Locales/{language}.json", {"novel.host_bounce": line})
        localized = run("activate:new-game", "advance-line", "advance-line", language=language)
        assert localized["novelText"] == line and not localized["novelRevealing"], localized

    manifest["novelDelivery"]["lines"]["host_bounce"] = {"effect": "bounce", "duration": 1, "cps": 60}
    write_json(manifest_file, manifest)
    story.write_text('label start:\n    "Hi." id host_bounce\n    "Next."\n', encoding="utf-8")
    waiting = run("activate:new-game", "activate:novel-auto", frames=95)
    assert waiting["novelText"] == "Hi." and not waiting["novelRevealing"], waiting

    save = root / "presentation.json"
    manifest.pop("novelDelivery")
    manifest["trackNovelRoutes"] = True
    sprite = "Assets/Asset-Store/C-Novel/Visual-Novel/Art/mira.png"
    manifest["novelCharacters"] = {"keeper": {"name": "Сторож", "aliases": ["Straße"],
                                             "expressions": {"standing": {"sprite": sprite, "portrait": sprite}}}}
    manifest["novelVoices"] = {"accepted": {"ru": "Assets/PilotAudio/voice-ah.wav"}}
    write_json(manifest_file, manifest)
    source = f'''character keeper
image token "{sprite}"
label start:
    scene none
    chapter "The second chapter" id chapter_title for 10
    show keeper standing at 50 90
    call check_answer from returned_from_answer
    menu id direction for 0.2:
        "" id east image token alt "East":
            "The path goes east." id east_line
            ending ending_3
            "Reached the ending."
        timeout:
            "Time ran out." id expired
    return
label check_answer:
    input scene.player_name "Your answer?"
    if scene.player_name matches keeper:
        keeper "Correct." id accepted
    else:
        keeper "Try again." id wrong
    return
'''
    story.write_text(source, encoding="utf-8")
    intro = run("activate:new-game")
    assert intro["novelText"] == "The second chapter" and not intro["novelHistory"], intro
    commands = ("activate:new-game", "activate:chapter-card", "answer:　СТОРОЖ　")
    accepted = run(*commands)
    assert accepted["novelText"] == "Correct." and accepted["novelPlacedActors"][0]["id"] == "keeper", accepted
    assert accepted["novelVoicePlaying"], accepted
    rolled_back = run(*commands, "advance-line", "activate:novel-rollback")
    assert rolled_back["novelText"] == "Correct." and not rolled_back["novelVoicePlaying"], rolled_back
    run(*commands, "key:Escape", "activate:save-game", "activate:slot-1")
    story.write_text(source.replace('"Correct."','"Correct answer."'), encoding="utf-8")
    restored = run("activate:load-game", "activate:slot-1")
    assert restored["novelText"] == "Correct answer." and not restored["novelVoicePlaying"], restored
    menu = run("activate:load-game", "activate:slot-1", "advance-line")
    assert menu["novelChoiceIds"] == ["east"] and menu["novelChoiceTime"] > 0, menu
    timed_out = run("activate:load-game", "activate:slot-1", "advance-line", frames=40)
    assert timed_out["novelText"] == "Time ran out.", timed_out
    done = run("activate:load-game", "activate:slot-1", "advance-line", "activate:choice-east", "advance-line")
    assert len(done["novelRoutes"]) == 1 and done["novelEndingsSeen"] == ["ending_3"], done
    ending_layout = assets / "UI/ending.ui"
    ending_layout.write_text(ending_layout.read_text(encoding="utf-8").replace(
        "</body>", '<button id="routes" data-action="novel.routes">Routes</button></body>'), encoding="utf-8")
    routes = Path(str(save) + ".profile") / "novel-routes.json"
    write_json(routes, {"version": 1, "links": {
        str(number): {"menu": f"Route {number}", "choice": "east", "caption": "East", "target": "Ending"}
        for number in range(44)
    }})
    route_steps = ("activate:routes", "key:Tab")
    top = root / "routes-top.bmp"
    bottom = root / "routes-bottom.bmp"
    opened = run(*route_steps, shot=top, size="480x270", scene="ending")
    assert opened["menu"] == "routes" and len(opened["novelRoutes"]) == 44, opened
    run(*route_steps, "key:End", shot=bottom, size="480x270", scene="ending")
    route_card = bytes((0x55, 0x3B, 0x22))
    top_pixels = top.read_bytes()
    bottom_pixels = bottom.read_bytes()
    for pixels in (top_pixels, bottom_pixels):
        assert any(bitmap_pixel(pixels, 340, y) == route_card for y in range(80, 175)), "Scrollbar leaves no room for route cards"
    assert top_pixels != bottom_pixels, "End should move to the last route"
    catalog = subprocess.run([prepare, "--novel-voices", manifest_file], capture_output=True, text=True, timeout=15)
    assert catalog.returncode == 0, catalog.stdout + catalog.stderr
    recordings = {line["id"]: line["recordings"] for line in json.loads(catalog.stdout)["lines"]}
    assert recordings["accepted"]["ru"].endswith("voice-ah.wav"), recordings

    project = root / "World"
    shutil.copytree(tutorial.parent / "TopDownRPG", project)
    save = root / "moonleaf.json"
    declined = run("interact:keeper", "advance-line", "choose-id:decline_request", "advance-line", scene="narrative_valley")
    assert declined["map"] and not declined["novel"] and not declined["gameVariables"]["errand_started"], declined
    accepted = run("interact:keeper", "advance-line", "choose-id:accept_request", "advance-line", scene="narrative_valley")
    assert accepted["map"] and not accepted["novel"] and accepted["gameVariables"]["errand_started"], accepted
    resumed = run("activate:resume-tutorial", scene="narrative_menu")
    assert resumed["map"] == accepted["map"] and resumed["gameVariables"]["errand_started"], resumed
