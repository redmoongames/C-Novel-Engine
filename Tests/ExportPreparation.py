"""Verify an isolated managed export snapshot with the standard Player."""

import json
import os
from pathlib import Path
import re
import runpy
import shutil
import struct
import subprocess
import sys
import tempfile
from unittest.mock import patch


def main(cli, preparer, player, starter):
    tools = runpy.run_path(str(cli))
    bundle_id = tools["macos_bundle_identifier"]
    assert bundle_id("visual-novel-test") == "com.cnovels.visual-novel-test"
    assert bundle_id("episode-one") == "com.cnovels.episode-one"
    assert bundle_id("episode--one") == "com.cnovels.episode--one"
    assert bundle_id("Episode.One") == "com.cnovels.export.2ysbdhzblffwoiqmguesiuaf3ukzmqqoe43lvhyyaccenr7ptoma"
    names = ("Episode.One", "Episode-One", "episode-one", "episode_one",
             "Episode One", "Глава", "Огонёк", "export", "---")
    identifiers = [bundle_id(name) for name in names]
    assert len(set(identifiers)) == len(names), dict(zip(names, identifiers))
    assert all(re.fullmatch(r"com\.cnovels(?:\.[a-z0-9-]{1,63})+", value) for value in identifiers), identifiers

    with tempfile.TemporaryDirectory(prefix="cne-export-test-") as directory:
        work = Path(directory).resolve()
        source = work / "authoring"
        shutil.copytree(starter, source)
        manifest = tools["read"](source / "project.cnproj")
        manifest["name"] = "Selected manifest"
        manifest["application"] = {"displayName": "Release Name", "icon": "Assets/Badge.png", "buildNumber": 42}
        shutil.copyfile(Path(cli).resolve().parent.parent/"Assets/Studio/AppIcon.png", source/"Assets/Badge.png")
        manifest["scenes"] = {"startup": "startup.scene", "chapter": "Chapter/chapter.scene"}
        project_file = source / "selected.cnproj"
        tools["write"](project_file, manifest)
        tools["write"](source / "project.cnproj", {"schema": 1, "name": "Decoy",
            "startup": {"scene": "decoy"}, "scenes": {"decoy": "missing.scene"}})

        scene = tools["read"](source / "Assets/Scenes/startup.scene")
        menu = scene["objects"].pop()
        menu["asset"] = "Presentation/start.ui"
        tools["write"](source / "Chapter/chapter.scene",
                       {"schema": 1, "id": "chapter", "name": "Chapter", "objects": [menu]})
        scene["objects"].append({"id": "redirect", "type": "Object",
                                 "script": {"asset": "Assets/Scripts/redirect.lua", "mode": "gameplay"}})
        tools["write"](source / "startup.scene", scene)
        scripts = source / "Assets/Scripts"
        scripts.mkdir(exist_ok=True)
        (scripts / "redirect.lua").write_text(
            'return {on_start = function() return {load_scene = "chapter"} end}\n', encoding="utf-8")
        (source / "Assets/dynamic.txt").write_text("Kept for dynamic asset use", encoding="utf-8")
        references = source / ".cnovels/MapReferences"
        references.mkdir(parents=True)
        (references / "startup.json").write_text('{"map":{"referenceImage":".cnovels/MapReferences/reference.png"}}', encoding="utf-8")
        (references / "reference.png").write_bytes(b"Editor-only raster")
        if os.name != "nt":
            outside = work / "outside.txt"
            outside.write_text("Outside project", encoding="utf-8")
            (source / "Assets/outside.txt").symlink_to(outside)

        ui = source / "Presentation"
        ui.mkdir()
        source_ui = (source / "Assets/UI/start-menu.ui").read_text(encoding="utf-8")
        (ui / "start.ui").write_text(source_ui.replace("<head>",
            '<head><link type="text/rcss" href="../Style/chapter.rcss" />', 1), encoding="utf-8")
        styles = source / "Style"
        styles.mkdir()
        (styles / "chapter.rcss").write_text("button { color: #ffffff; }\n", encoding="utf-8")

        root, selected = tools["project"](project_file)
        dependencies = set()
        issues = tools["validate_for_tools"](project_file, root, selected, native_tool=preparer,
                                             dependencies=dependencies)
        assert not issues, issues
        if tools["NATIVE"] == "macos":
            icon = work/"Exported.icns"
            tools["macos_application_icon"](source/"Assets/Badge.png", icon, work, work/"icon.log")
            data = icon.read_bytes()
            assert struct.unpack_from(">4sI", data) == (b"icns", len(data)), icon
            output = subprocess.check_output(["/usr/bin/sips", "-g", "pixelWidth", "-g", "pixelHeight", icon], text=True)
            assert "pixelWidth: 1024" in output and "pixelHeight: 1024" in output, output
        external = {"startup.scene", "Chapter/chapter.scene", "Presentation/start.ui", "Style/chapter.rcss", "Assets/Badge.png"}
        assert external <= dependencies, dependencies
        staged = work / "standalone"
        tools["stage_managed_project"](project_file, root, selected, dependencies, staged)
        assert (staged / "project.cnproj").read_bytes() == project_file.read_bytes()
        assert json.loads((staged / "project.cnproj").read_text(encoding="utf-8")) == manifest
        for location in external | {"Assets/dynamic.txt"}:
            assert (staged / location).read_bytes() == (source / location).read_bytes(), location
        assert not (staged / "Assets/outside.txt").exists()
        assert not (staged / ".cnovels/MapReferences").exists()
        inventory = tools["export_input_manifest"](staged)
        paths = {file["path"] for file in inventory["files"]}
        assert external | {"project.cnproj", "Assets/dynamic.txt"} <= paths, inventory
        repeated = work / "repeated"
        tools["stage_managed_project"](project_file, root, selected, dependencies, repeated)
        assert inventory == tools["export_input_manifest"](repeated)
        (repeated / "Assets/dynamic.txt").write_text("Edit after staging", encoding="utf-8")
        assert inventory["revision"] != tools["export_input_manifest"](repeated)["revision"]

        copy_file = shutil.copy2
        edited = source / "Assets/dynamic.txt"

        def copy_with_edit(filename, target):
            copy_file(filename, target)
            if filename == edited:
                edited.write_text("Concurrent edit", encoding="utf-8")

        with patch.object(shutil, "copy2", copy_with_edit):
            try:
                tools["stage_managed_project"](project_file, root, selected, dependencies, work / "racing")
            except RuntimeError as error:
                assert "changed while taking the export snapshot" in str(error), error
            else:
                raise AssertionError("A concurrent project edit was accepted in the export snapshot")
        issues = tools["validate_for_tools"](staged / "project.cnproj", staged, selected, native_tool=preparer)
        assert not issues, issues

        (staged / "Assets/Badge.png").write_bytes(b"Invalid PNG")
        issues = tools["validate_for_tools"](staged / "project.cnproj", staged, selected, native_tool=preparer)
        assert any(issue.get("code") == "application.invalid" for issue in issues), issues
        shutil.copyfile(source/"Assets/Badge.png", staged/"Assets/Badge.png")
        tools["package_legacy_font"](staged / "Assets/Fonts")
        tools["package_ui_fonts"](staged / "Resources")
        executable = staged / player.name
        shutil.copy2(player, executable)
        if os.name == "nt":
            for library in player.parent.glob("*.dll"):
                shutil.copy2(library, staged / library.name)
        shutil.rmtree(source)
        log = work / "smoke.log"
        smoke = tools["smoke_staged_player"](executable, work, manifest, log)
        assert smoke == {"status": "passed", "startupScene": "startup", "reachedScene": "chapter"}, smoke

        (staged / "startup.scene").unlink()
        try:
            tools["smoke_staged_player"](executable, work, manifest, log)
        except subprocess.CalledProcessError:
            assert "startup.scene" in log.read_text(encoding="utf-8"), log
        else:
            raise AssertionError("The export smoke accepted a missing staged startup scene")

        published = work / "published"
        published.mkdir()
        old_game = published / "Game.app"
        old_game.mkdir()
        (old_game / "revision").write_text("old", encoding="utf-8")
        old_archive = published / "Game.zip"
        old_archive.write_text("old", encoding="utf-8")
        new_game = work / old_game.name
        new_game.mkdir()
        (new_game / "revision").write_text("new", encoding="utf-8")
        new_archive = work / old_archive.name
        new_archive.write_text("new", encoding="utf-8")

        rename = Path.rename

        def fail_archive(source, destination):
            if source == new_archive and destination == old_archive:
                raise OSError("Simulated archive publish failure")
            return rename(source, destination)

        outputs = ((new_game, old_game), (new_archive, old_archive))
        with patch.object(Path, "rename", fail_archive):
            try:
                tools["publish"](*outputs)
            except OSError as error:
                assert "Simulated archive publish failure" in str(error), error
            else:
                raise AssertionError("Publishing accepted a failed archive move")
        assert (old_game / "revision").read_text(encoding="utf-8") == "old"
        assert old_archive.read_text(encoding="utf-8") == "old"
        assert tools["publish"](*outputs) == (old_game, old_archive)
        assert (old_game / "revision").read_text(encoding="utf-8") == "new"
        assert old_archive.read_text(encoding="utf-8") == "new"


if __name__ == "__main__":
    main(*map(lambda arg: Path(arg).resolve(), sys.argv[1:]))
