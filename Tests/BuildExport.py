"""Check cross-exported desktop archives and Linux menu registration with a stand-in Player."""
import json
import hashlib
import os
from pathlib import Path
import platform
import shlex
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import zipfile


def export(cli, prepare, project, *options, succeeds=True):
    env = dict(os.environ, CNOVELS_PREPARE=prepare)
    process = subprocess.run([sys.executable, cli, "build", project, *options], env=env,
                             capture_output=True, encoding="utf-8", timeout=60)
    report = json.loads(process.stdout)
    assert (process.returncode == 0) == succeeds and report["ok"] == succeeds, report
    return report


def windows_fixture(path):
    """Minimal PE32+ fixture with a neutral reserve and a separate application manifest."""
    manifest = b"<assembly>existing manifest</assembly>"
    reserve = b"CNOVELS_WINDOWS_RESOURCES_v1"+bytes(393216)
    manifest_offset = 160+len(reserve)
    resource_size = manifest_offset+len(manifest)
    file_size = (resource_size+511) & ~511
    header = bytearray(512)
    header[:2] = b"MZ"
    struct.pack_into("<I", header, 60, 64)
    struct.pack_into("<4sHHIIIHH", header, 64, b"PE\0\0", 0x8664, 1, 0, 0, 0, 240, 0x22)
    optional = 88
    struct.pack_into("<H", header, optional, 0x20b)
    struct.pack_into("<2I", header, optional+32, 4096, 512)
    struct.pack_into("<2I", header, optional+56, (4096+file_size+4095)&~4095, 512)
    struct.pack_into("<H", header, optional+68, 3)
    struct.pack_into("<I", header, optional+108, 16)
    struct.pack_into("<2I", header, optional+128, 4096, resource_size)
    struct.pack_into("<8s6I2HI", header, 328, b".rsrc", resource_size, 4096, file_size, 512, 0, 0, 0, 0, 0x40000040)
    resources = bytearray(file_size)
    struct.pack_into("<H4I", resources, 14, 2, 10, 0x80000020, 24, 0x80000050)
    for location, name, child in ((32, 18981, 0x80000038), (56, 0, 128),
                                  (80, 1, 0x80000068), (104, 0x409, 144)):
        struct.pack_into("<H2I", resources, location+14, 1, name, child)
    struct.pack_into("<4I", resources, 128, 4096+160, len(reserve), 0, 0)
    struct.pack_into("<4I", resources, 144, 4096+manifest_offset, len(manifest), 0, 0)
    resources[160:manifest_offset] = reserve
    resources[manifest_offset:resource_size] = manifest
    path.write_bytes(header+resources)


def windows_resource(data, *name):
    """Read an integer resource path in windows_fixture's single resource section."""
    offset = 0
    for identifier in name:
        _, count = struct.unpack_from("<2H", data, 512+offset+12)
        entries = struct.iter_unpack("<2I", data[512+offset+16:512+offset+16+count*8])
        offset = dict(entries)[identifier] & 0x7fffffff
    rva, length = struct.unpack_from("<2I", data, 512+offset)
    start = 512+rva-4096
    return data[start:start+length]


def write_kit(directory, target, version):
    directory.mkdir()
    info = {"schema": 1, "engineVersion": version, "platform": target, "architecture": "x86_64"}
    (directory/"kit.json").write_text(json.dumps(info), encoding="utf-8")
    (directory/"RmlUi-LICENSE.txt").write_text("Fixture license\n", encoding="utf-8")

    # The fixture only describes the target format. Native Player checks use real executables in CI.
    header = bytearray(64)
    if target == "windows":
        windows_fixture(directory/"cnovels_player.exe")
        (directory/"cnovels_player.pdb").write_bytes(b"fixture symbols")
        (directory/"SDL3.dll").write_bytes(b"fixture dependency")
    else:
        header[:6] = b"\x7fELF\x02\x01"
        header[18:20] = (62).to_bytes(2, "little")
        (directory/"cnovels_player").write_bytes(header)
        (directory/"libSDL3.so.0").write_bytes(b"fixture dependency")
    return info


def check_linux_menu(archive, root, name, icon, launcher):
    installer = Path("Resources/install-menu-entry")
    assert archive.getmember(f"{name}/{installer.as_posix()}").mode & 0o111 == 0o111
    if os.name == "nt":
        return

    extracted = root/"Распаковка 75% 'test'"
    # This archive was created from the test fixture above.
    archive.extractall(extracted)
    game = (extracted/name).resolve()
    player = game/name
    player.write_text('#!/bin/sh\ntest -f project.cnproj && test -f libSDL3.so.0 || exit 1\n'
                      'printf "%s\\n" "$PWD" "$LD_LIBRARY_PATH" "$SDL_APP_ID" > launch.tmp\n'
                      'mv launch.tmp launch.log\n', encoding="utf-8")
    env = dict(os.environ, XDG_DATA_HOME=str(root/"Menu data"), LD_LIBRARY_PATH="")
    entries = Path(env["XDG_DATA_HOME"])/"applications"

    def install(game):
        subprocess.run([game/installer], env=env, check=True, capture_output=True, timeout=5)
        entry, = entries.glob("*.desktop")
        return entry, entry.read_text(encoding="utf-8")

    def verify_launch(entry, game, desktop):
        # Native CI verifies the same Exec through GIO's desktop loader.
        command = next(line[5:] for line in desktop.splitlines() if line.startswith("Exec="))
        subprocess.run(shlex.split(command), cwd=game, env=env, check=True, capture_output=True, timeout=5)
        log = game/"launch.log"
        assert log.read_text(encoding="utf-8").splitlines() == [str(game), str(game), entry.stem]
        log.unlink()

    entry, data = install(game)
    assert "Name=Готовая\\sигра\n" in data and "Comment=Packaging\\stest\n" in data, data
    assert "Icon="+str(game/icon).replace(" ", "\\s")+"\n" in data, data
    verify_launch(entry, game, data)

    moved = root.resolve()/"Moved game = $HOME \\ %f"
    game.rename(moved)
    updated, data = install(moved)
    assert updated == entry
    escaped = str(moved).replace("\\", "\\\\").replace(" ", "\\s")
    escaped_icon = icon.replace(" ", "\\s")
    assert f"Path={escaped}\nTryExec={escaped}/{launcher}\n" in data, data
    assert f"Icon={escaped}/{escaped_icon}\n" in data, data
    verify_launch(updated, moved, data)

    (moved/icon).unlink()
    assert "Icon=applications-games\n" in install(moved)[1]
    subprocess.run([moved/installer, "--remove"], env=env, check=True, capture_output=True, timeout=5)
    assert not list(entries.iterdir())


def check_target(cli, prepare, project, root, target, version):
    kit = root/f"{target}-kit"
    info = write_kit(kit, target, version)
    original = (project/"project.cnproj").read_bytes()
    options = ["--platform", target, "--player-kit", kit, "--startup-scene", "battle",
               "--version", "1.2.3", "--output", root/f"{target} builds"]
    options += ["--windows-symbols"] if target == "windows" else ["--linux-archive", "xz"]
    if target == "windows":
        source = kit/"cnovels_player.exe"
        original_exe = source.read_bytes()
    result = export(cli, prepare, project, *options)
    artifact = Path(result["artifact"])
    snapshot = json.loads((artifact/"project.cnproj").read_text(encoding="utf-8"))
    before = json.loads(original)
    assert snapshot["startup"] == {**before["startup"], "scene": "battle"}, snapshot["startup"]
    assert snapshot["application"] == result["application"] == before["application"], result
    assert snapshot.get("packageName") == before.get("packageName"), snapshot
    icon = before["application"]["icon"]
    assert (artifact/icon).read_bytes() == (project/icon).read_bytes()
    assert (project/"project.cnproj").read_bytes() == original
    assert result["architecture"] == "x86_64" and not result["canRun"], result
    assert result["smoke"]["status"] == "skipped" and result["smoke"]["startupScene"] == "battle", result
    launcher = Path(result["launcher"]).name
    profile_id = "4e852071-b332-45fc-9ca4-c3c0736b73af"
    profile_file = project/"build-profiles.json"
    profile_file.write_text(json.dumps({"schema": 1, "profiles": [{"id": profile_id, "name": "Test profile",
        "platform": target, "version": "1.2.3", "startupScene": "battle",
        **({"windowsSymbols": True} if target == "windows" else {"linuxArchive": "xz"})}]}), encoding="utf-8")
    named = export(cli, prepare, project, "--profile", profile_id, "--player-kit", kit,
                   "--output", root/f"{target} builds")
    assert named["buildProfile"]["id"] == profile_id and named["gameVersion"] == "1.2.3", named
    profiled_manifest = json.loads((artifact/"project.cnproj").read_text(encoding="utf-8"))
    assert profiled_manifest.pop("buildProfile") == {"id": profile_id, "flags": {}}
    assert profiled_manifest == snapshot
    profile_data = json.loads(profile_file.read_text(encoding="utf-8"))
    profile_data["profiles"][0]["scenes"] = ["intro", "battle", "aftermath"]
    profile_data["profiles"][0]["includeAssets"] = ["Assets/dynamic-only.txt"]
    profile_data["profiles"][0]["flags"] = {"DEMO": True}
    profile_file.write_text(json.dumps(profile_data), encoding="utf-8")
    selected = export(cli, prepare, project, "--profile", profile_id, "--player-kit", kit,
                      "--output", root/f"{target} builds")
    assert (artifact/"Assets/dynamic-only.txt").is_file() and not (artifact/"Assets/full-only.txt").exists()
    assert not (artifact/"Assets/Scenes/full-only.scene").exists()
    staged = json.loads((artifact/"project.cnproj").read_text(encoding="utf-8"))
    assert "full-only" not in staged["scenes"] and staged["buildProfile"]["flags"]["DEMO"] is True
    inputs = json.loads(Path(selected["inputManifest"]).read_text(encoding="utf-8"))
    assert any(item["path"] == "Assets/dynamic-only.txt" and item["reason"] == "explicit profile file" for item in inputs["files"])
    profile_data["profiles"][0]["excludeAssets"] = [icon]
    profile_file.write_text(json.dumps(profile_data), encoding="utf-8")
    failed = export(cli, prepare, project, "--profile", profile_id, "--player-kit", kit,
                    "--output", root/f"{target} builds", succeeds=False)
    assert any(issue["code"] == "build.excluded_asset" and issue["path"] == icon for issue in failed["issues"]), failed
    assert hashlib.sha256(Path(selected["archive"]).read_bytes()).hexdigest() == selected["archiveSha256"]
    assert json.loads((artifact/"project.cnproj").read_text(encoding="utf-8")) == staged
    profile_file.unlink()
    if target == "windows":
        assert result["windowsResources"] == "embedded", result
        assert source.read_bytes() == original_exe, "Export changed the original Player kit"
        with zipfile.ZipFile(result["archive"]) as archive:
            members = set(archive.namelist())
            assert {f"{artifact.name}/{file}" for file in ("SDL3.dll", launcher, Path(launcher).stem + ".pdb")} <= members
            data = archive.read(f"{artifact.name}/{launcher}")
        version_info = windows_resource(data, 16, 1, 0x409)
        for value in ("Готовая игра", "Example Studio", "Packaging test", "1.2.3.23"):
            assert (value+"\0").encode("utf-16-le") in version_info
        group = windows_resource(data, 14, 1, 0x409)
        assert struct.unpack_from("<3H", group) == (0, 1, 4)
        for index, size in enumerate((16,32,48,256)):
            width, height, _, _, planes, bits, length, identifier = struct.unpack_from("<BBBBHHIH", group, 6+14*index)
            dib = windows_resource(data, 3, identifier, 0x409)
            assert (width, height, planes, bits, length) == (size % 256, size % 256, 1, 32, len(dib))
            assert struct.unpack_from("<3I", dib) == (40, size, size*2)
        assert windows_resource(data, 24, 1, 0x409) == windows_resource(original_exe, 24, 1, 0x409)
        marker = b"CNOVELS_WINDOWS_RESOURCES_v1"
        source.write_bytes(original_exe.replace(marker, b"\0"*len(marker), 1))
        failed = export(cli, prepare, project, *options, succeeds=False)
        assert "Rebuild the Windows Player kit" in failed["error"], failed
        assert (artifact/launcher).read_bytes() == data
        source.write_bytes(original_exe)
    else:
        with tarfile.open(result["archive"], "r:xz") as archive:
            assert archive.getmember(f"{artifact.name}/{launcher}").mode & 0o111
            assert archive.getmember(f"{artifact.name}/libSDL3.so.0").isfile()
            check_linux_menu(archive, root, artifact.name, icon, launcher)

    (kit/"kit.json").write_text(json.dumps({**info, "engineVersion": "0.0.0"}), encoding="utf-8")
    failed = export(cli, prepare, project, *options, succeeds=False)
    assert "Use a Player kit" in failed["error"], failed
    assert (artifact/"project.cnproj").is_file() and Path(result["archive"]).is_file()


def main(cli, prepare, template):
    engine = Path(cli).resolve().parent.parent
    version = (engine/"VERSION").read_text(encoding="ascii").strip()
    native = {"Windows": "windows", "Linux": "linux"}.get(platform.system())
    with tempfile.TemporaryDirectory(prefix="cne-cross-export-") as directory:
        root = Path(directory)
        project = shutil.copytree(template, root/"Project")
        path = project/"project.cnproj"
        manifest = json.loads(path.read_text(encoding="utf-8"))
        manifest["startup"]["showEngineLogo"] = False
        manifest["scenes"]["full-only"] = "Assets/Scenes/full-only.scene"
        (project/"Assets/Scenes/full-only.scene").write_text(json.dumps({"schema": 1, "id": "full-only", "objects": []}), encoding="utf-8")
        (project/"Assets/dynamic-only.txt").write_text("dynamic", encoding="utf-8")
        (project/"Assets/full-only.txt").write_text("full", encoding="utf-8")
        icon = "Assets/Release Icon.png"
        shutil.copyfile(engine/"Assets/Studio/AppIcon.png", project/icon)
        manifest["application"] = {"displayName": "Готовая игра", "publisher": "Example Studio",
                                   "description": "Packaging test", "buildNumber": 23, "icon": icon}
        path.write_text(json.dumps(manifest), encoding="utf-8")
        for target in ("windows", "linux"):
            if target != native:
                check_target(cli, prepare, project, root, target, version)


if __name__ == "__main__":
    main(*sys.argv[1:])
