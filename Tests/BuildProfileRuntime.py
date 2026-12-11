"""Check build profile values in gameplay Lua through the real Player."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def main(cli, player, template):
    with tempfile.TemporaryDirectory(prefix="cne-profile-runtime-") as temporary:
        project = shutil.copytree(template, Path(temporary)/"project")
        manifest_path = project/"project.cnproj"
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        manifest["variables"] = {**manifest.get("variables", {}), "profile_result": ""}
        scene_path = project/manifest["scenes"][manifest["startup"]["scene"]]
        scene = json.loads(scene_path.read_text(encoding="utf-8"))
        scene["objects"].append({"id": "profile-test", "type": "Object", "script": {
            "asset": "Assets/Scripts/profile-test.lua", "mode": "gameplay"}})
        scene_path.write_text(json.dumps(scene), encoding="utf-8")
        script = project/"Assets/Scripts/profile-test.lua"
        script.parent.mkdir(parents=True, exist_ok=True)
        script.write_text('''return { on_start = function(self, ctx)
            local flags = ctx.buildFlags
            local value = flags.DEMO == nil and "legacy" or (flags.DEMO and "demo" or "full")
            if flags.DEMO ~= nil then
                assert(flags.NUMBER == 7 and flags.LABEL == "edition")
            end
            flags.DEMO = "local change"
            return {game={profile_result=value}}
        end }''', encoding="utf-8")
        for flags, expected in ((None, "legacy"), ({"DEMO": True, "NUMBER": 7, "LABEL": "edition"}, "demo"),
                                ({"DEMO": False, "NUMBER": 7, "LABEL": "edition"}, "full")):
            if flags is None:
                manifest.pop("buildProfile", None)
            else:
                manifest["buildProfile"] = {"id": "example", "flags": flags}
            manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
            result = subprocess.run([sys.executable, cli, "play", str(project), "--player", player, "--frames", "3",
                                     "--strict", "--expect-state", "/gameVariables/profile_result="+json.dumps(expected)],
                                    text=True, capture_output=True, timeout=30)
            assert result.returncode == 0, (result.stdout, result.stderr)
        manifest.pop("buildProfile")
        manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
        profile_id = "4e852071-b332-45fc-9ca4-c3c0736b73af"
        (project/"build-profiles.json").write_text(json.dumps({"schema": 1, "profiles": [{"id": profile_id,
            "name": "Demo", "platform": "windows", "flags": {"DEMO": True, "NUMBER": 7, "LABEL": "edition"}}]}), encoding="utf-8")
        environment = dict(os.environ, CNOVELS_PREPARE=str(Path(player).resolve().with_name("cnovels_prepare" + Path(player).suffix)))
        result = subprocess.run([sys.executable, cli, "play", str(project), "--player", player, "--profile", profile_id,
                                 "--frames", "3", "--strict", "--expect-state", '/gameVariables/profile_result="demo"'],
                                env=environment, text=True, capture_output=True, timeout=30)
        assert result.returncode == 0, (result.stdout, result.stderr)
        assert "buildProfile" not in json.loads(manifest_path.read_text(encoding="utf-8"))

        # Start the normal Player without --save so it chooses the real default namespace.
        manifest.pop("packageName", None)
        manifest["startup"]["showEngineLogo"] = False
        manifest["saveGame"] = True
        layout = project/"Assets/UI/profile-quit.ui"
        layout.write_text('<rml version="2" role="rpg" input="modal"><body><button id="leave-profile-test" data-action="quit">Quit</button></body></rml>',
                          encoding="utf-8")
        scene["objects"].append({"id": "profile-quit", "type": "Interface", "asset": "Assets/UI/profile-quit.ui"})
        scene_path.write_text(json.dumps(scene), encoding="utf-8")
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software", SDL_AUDIODRIVER="dummy")
        profile_root = project/".cnovels/PlayerProfile/project.cnproj/BuildProfiles"
        for identifier, demo in ((profile_id, True), ("25d57243-499a-4bdb-8692-7f69a0024ed4", False)):
            manifest["buildProfile"] = {"id": identifier, "flags": {"DEMO": demo, "NUMBER": 7, "LABEL": "edition"}}
            manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
            result = subprocess.run([player, "--project", project, "--activate", "leave-profile-test"],
                                    env=env, text=True, capture_output=True, timeout=15)
            assert result.returncode == 0, (result.stdout, result.stderr)
            assert (profile_root/identifier/"save.json").is_file()


if __name__ == "__main__":
    main(*sys.argv[1:])
