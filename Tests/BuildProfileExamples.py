"""Build and run the actual packages with the CLI from a deployed Studio."""
import hashlib
import json
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def write(path, data):
    path.write_text(json.dumps(data), encoding="utf-8")


def main(cli, fixtures):
    cli = Path(cli).resolve()
    native = {"Windows": "windows", "Darwin": "macos", "Linux": "linux"}[platform.system()]

    def command(*args, expected=True):
        result = subprocess.run([sys.executable, cli, *args], text=True, capture_output=True, timeout=90)
        report = json.loads(result.stdout)
        assert report["ok"] == expected and (result.returncode == 0) == expected, (report, result.stderr)
        return report

    with tempfile.TemporaryDirectory(prefix="cne-profile-packages-") as directory:
        root = Path(directory)
        for genre, full_only in (("RPG", "Assets/Maps/full.map"), ("Novel", "Assets/Novels/second.novel")):
            project = shutil.copytree(Path(fixtures)/genre, root/genre)
            profiles_path = project/"build-profiles.json"
            profiles = read(profiles_path)
            for profile in profiles["profiles"]:
                profile["platform"] = native
            write(profiles_path, profiles)
            command("validate", project)
            for edition, profile in zip(("demo", "full"), profiles["profiles"]):
                identifier = profile["id"]
                expected = f'/gameVariables/edition="{edition}"'
                command("play", project, "--profile", identifier, "--frames", "4", "--strict", "--expect-state", expected)
                report = command("build", project, "--profile", identifier)
                assert report["smoke"]["status"] == "passed", report
                archive = Path(report["archive"])
                assert hashlib.sha256(archive.read_bytes()).hexdigest() == report["archiveSha256"]
                files = {file["path"]: file for file in read(Path(report["buildReport"]))["files"]}
                assert (full_only in files) == (edition == "full"), files
                assert "Assets/Scripts/edition.lua" in files
                if genre == "RPG":
                    assert files["Assets/Prefabs/barricade.prefab"]["reason"] == "explicit profile file"
                    assert files["Assets/Art/barricade.png"]["reason"] == "detected project dependency"
                detached = root/f"{genre}-{edition}-unpacked"
                detached.mkdir()
                if native == "macos":
                    subprocess.run(["ditto", "-x", "-k", archive, detached], check=True, timeout=30)
                elif native == "linux":
                    with tarfile.open(archive) as handle:
                        handle.extractall(detached, filter="data")
                else:
                    with zipfile.ZipFile(archive) as handle:
                        handle.extractall(detached)
                package = detached/Path(report["artifact"]).name
                resources = package/"Contents/Resources" if native == "macos" else package
                assert (resources/full_only).is_file() == (edition == "full")
                launch = package if native == "macos" else package/Path(report["launcher"]).name
                command("play", launch, "--exported", "--frames", "4", "--strict", "--expect-state", expected)
                if genre == "RPG":
                    command("play", launch, "--exported", "--frames", "6", "--strict",
                            "--input", "activate:proceed", "--expect-scene", "start" if edition == "demo" else "full")
            assert "buildProfile" not in read(project/"project.cnproj")
            if genre == "RPG":
                profiles["profiles"][0]["excludeAssets"] = ["Assets/Art/barricade.png"]
                write(profiles_path, profiles)
                result = command("build", project, "--profile", profiles["profiles"][0]["id"], expected=False)
                assert any(issue["code"] == "build.excluded_asset" for issue in result["issues"]), result

if __name__ == "__main__":
    main(*sys.argv[1:])
