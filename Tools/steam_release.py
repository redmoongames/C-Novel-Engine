"""Generate upload manifests and Auto-Cloud settings for a C-Novel release."""

import json
from pathlib import Path
import plistlib
import re
from tempfile import NamedTemporaryFile


PLATFORMS = ("windows", "macos", "linux")
STEAM_LIBRARIES = {"windows": "steam_api64.dll", "macos": "Contents/Frameworks/libsteam_api.dylib",
                   "linux": "libsteam_api.so"}
STEAM_ARCHITECTURES = {"windows": {"x86_64"}, "macos": {"arm64", "x86_64"}, "linux": {"x86_64"}}
STEAM_RECEIPT = "steam-build.json"


def steam_id(value, label):
    if type(value) is not int or not 1 <= value <= 0xffffffff:
        raise ValueError(f"{label} must be a positive 32-bit integer")
    return value


def app_id(manifest):
    settings = manifest.get("steam")
    if not isinstance(settings, dict):
        raise ValueError("Add Steam settings with an appId to project.cnproj")
    return steam_id(settings.get("appId"), "Steam App ID")


def require_package(root, package, component=None):
    marker = root / "Assets/Asset-Store/C-Novel" / package / "package.json"
    if not marker.is_file():
        raise ValueError(f"Install C-Novel / {package} from the Asset Store in this project")
    installed = json.loads(marker.read_text(encoding="utf-8"))
    if (installed.get("schema"), installed.get("publisher"), installed.get("id")) != (1, "C-Novel", package):
        raise ValueError(f"Invalid installed C-Novel / {package} package: {marker}")
    if component and installed.get("components", {}).get(component) != 1:
        raise ValueError(f"C-Novel / {package} requires component API 1")


def achievement_mappings(manifest):
    entries = manifest.get("modules", {}).get("achievements", {}).get("entries", {})
    names = manifest["steam"].get("achievements", {key: entry["steam"] for key, entry in entries.items() if "steam" in entry})
    if not isinstance(names, dict) or set(names) - set(entries):
        raise ValueError("Steam achievement mappings must reference existing game achievement IDs")
    if any(not isinstance(name, str) or not name or "\0" in name for name in names.values()):
        raise ValueError("Each Steam achievement needs a valid API Name")
    if len(set(names.values())) != len(names):
        raise ValueError("Each Steam achievement needs a unique API Name")
    return {key: (entries[key]["variable"], name) for key, name in names.items()}


def release_settings(root, manifest):
    require_package(root, "Steam-Publishing")
    app = app_id(manifest)
    mappings = achievement_mappings(manifest)
    if mappings:
        require_package(root, "Achievements", "achievements")
    return app, mappings


def build_receipt(app, platform, architecture, profile=None):
    receipt = {"schema": 1, "appId": app, "platform": platform, "architecture": architecture}
    if profile:
        receipt["profile"] = profile["id"]
    return receipt


def cloud_rules(manifest):
    files = []
    if manifest.get("saveGame"):
        files.append(("", "save.json"))
    if manifest.get("saveMenu"):
        files.append(("/Saves", "slot-*.json"))
    if manifest.get("historyMenu"):
        files.append(("", "read-novel-lines.json"))
    if manifest.get("profileVariables"):
        files.append(("", "novel-flags.json"))
    if manifest.get("novelEndings"):
        files.append(("", "novel-endings.json"))
    if manifest.get("trackNovelRoutes"):
        files.append(("", "novel-routes.json"))
    if not files:
        return []
    package = manifest.get("packageName", "")
    if package in {".", ".."} or not re.fullmatch(r"[A-Za-z0-9._-]+", package):
        raise ValueError("Steam Auto-Cloud requires a stable packageName, e.g. my-novel")
    if profile := manifest.get("buildProfile"):
        package += "/BuildProfiles/" + profile["id"]
    return [{"root": "WinAppDataRoaming", "subdirectory": f"C-Novels/{package}{suffix}",
             "pattern": pattern, "recursive": False, "osRestriction": "Cross-Platform"}
            for suffix, pattern in files]


def quote(value):
    value = str(value)
    if any(ord(character) < 32 or character in '\\"' for character in value):
        raise ValueError(f"SteamPipe cannot represent this value: {value!r}")
    return f'"{value}"'


def vdf(name, fields, depth=0):
    indent = "\t" * depth
    lines = [indent + quote(name), indent + "{"]
    for key, value in fields.items():
        if isinstance(value, dict):
            lines.extend(vdf(key, value, depth + 1))
        else:
            lines.append(indent + "\t" + quote(key) + "\t" + quote(value))
    lines.append(indent + "}")
    return lines


def inspect_export(artifact, platform, manifest, expected_id, mappings):
    macos = platform == "macos"
    if not artifact.is_dir() or (macos and artifact.suffix != ".app"):
        raise ValueError(f"Choose an exported {platform} directory or app bundle: {artifact}")
    resources = artifact / "Contents/Resources" if macos else artifact
    staged = json.loads((resources / "project.cnproj").read_text(encoding="utf-8"))
    staged_app, staged_mappings = release_settings(resources, staged)
    if staged_app != expected_id:
        raise ValueError(f"Exported Steam App ID {staged_app} does not match expected App ID {expected_id}: {artifact}")
    if any(staged.get(key) != manifest.get(key) for key in ("packageName", "name", "buildProfile")):
        raise ValueError(f"Exported game does not match this Steam project or build profile: {artifact}")
    if staged_mappings != mappings or cloud_rules(staged) != cloud_rules(manifest):
        raise ValueError(f"Steam achievements or saves changed since export. Rebuild the game: {artifact}")
    if any(path.name.lower() == "steam_appid.txt" for path in artifact.rglob("*")):
        raise ValueError(f"Remove the local steam_appid.txt from your release artifact: {artifact}")
    if macos:
        info = artifact / "Contents/Info.plist"
        if not info.is_file():
            raise ValueError(f"Missing macOS app information: {artifact}")
        executable = plistlib.loads(info.read_bytes()).get("CFBundleExecutable", "")
        if not executable or Path(executable).name != executable or not (artifact / "Contents/MacOS" / executable).is_file():
            raise ValueError(f"Missing macOS app executable: {artifact}")
        name = artifact.name
    else:
        name = re.sub(r"[^\w.-]+", "-", manifest.get("packageName", manifest["name"])).strip("-.") or "Game"
        if platform == "windows":
            name += ".exe"
        else:
            wrapper = "launch-game" if name == "run" else "run"
            if (artifact / wrapper).is_file():
                name = wrapper
        if not (artifact / name).is_file():
            raise ValueError(f"Missing {platform} launch file {name}: {artifact}")
    receipt = resources / STEAM_RECEIPT
    native = False
    if receipt.is_file():
        build = json.loads(receipt.read_text(encoding="utf-8"))
        arch = build.get("architecture")
        if arch not in STEAM_ARCHITECTURES[platform] or build != build_receipt(expected_id, platform, arch, manifest.get("buildProfile")):
            raise ValueError(f"Steam build receipt does not match the selected platform or App ID: {artifact}")
        if not (artifact / STEAM_LIBRARIES[platform]).is_file():
            raise ValueError(f"Missing the packaged Steamworks library: {artifact / STEAM_LIBRARIES[platform]}")
        native = True
    return name, native


def prepare(args, root, manifest, write):
    app, mappings = release_settings(root, manifest)
    depots = manifest["steam"].get("depots", {})
    if not isinstance(depots, dict) or set(depots) - set(PLATFORMS):
        raise ValueError("Steam depots can be configured for windows, macos and linux")
    depot_ids = {platform: steam_id(value, f"{platform} Depot ID") for platform, value in depots.items()}
    if len(set(depot_ids.values())) != len(depot_ids):
        raise ValueError("Each Steam platform must have a distinct Depot ID")
    out = args.output.expanduser().resolve() if args.output else root / "Output/SteamPipe" / str(app)
    scripts_dir = out / "preview" if args.preview else out
    rules = cloud_rules(manifest)
    overrides = {"macos": ("macOS", "MacAppSupport"), "linux": ("Linux", "LinuxXdgDataHome")}
    cloud = {"appId": app, "rootPaths": rules, "rootOverrides": [
        {"originalRoot": "WinAppDataRoaming", "os": os, "newRoot": new_root}
        for platform, (os, new_root) in overrides.items() if rules and platform in depot_ids
    ]}
    launch_options = {}
    depot_files = {}
    scripts = {}
    sdk_platforms = []
    blockers = []
    for item in args.artifact:
        platform, equals, path = item.partition("=")
        if platform not in depot_ids or not equals or not path or platform in launch_options:
            raise ValueError(f"Supply one PLATFORM=PATH per artifact and configure its Depot ID: {item}")
        artifact = Path(path).expanduser().resolve()
        if out.is_relative_to(artifact):
            raise ValueError("Put SteamPipe scripts and build logs outside the game artifact")
        launch_options[platform], native = inspect_export(artifact, platform, manifest, app, mappings)
        if native:
            sdk_platforms.append(platform)
        elif mappings:
            blockers.append({"platform": platform, "message": "Steam achievements require a Release build with --steam-sdk"})
        depot = depot_ids[platform]
        depot_file = scripts_dir / f"depot_build_{depot}.vdf"
        scripts[depot_file] = vdf("DepotBuild", {"DepotID": depot, "ContentRoot": artifact.as_posix(),
            "FileMapping": {"LocalPath": "*", "DepotPath": artifact.name if platform == "macos" else ".", "Recursive": 1}})
        depot_files[str(depot)] = depot_file.as_posix()

    result = {"ok": True, "appId": app, "autoCloud": cloud, "launchOptions": launch_options,
              "preflight": {"uploadConfigReady": bool(depot_files) and not blockers,
                            "steamworksPlatforms": sdk_platforms, "blockers": blockers}}
    if blockers and not args.preview:
        return dict(result, ok=False, error="SteamPipe upload configuration blocked. Review preflight.blockers.")
    if depot_files:
        app_file = scripts_dir / f"app_build_{app}.vdf"
        fields = {"AppID": app, "Desc": f"C-Novel Steam build {app}", "BuildOutput": (scripts_dir / "logs").as_posix()}
        if args.preview:
            fields["Preview"] = 1
        fields["Depots"] = depot_files
        scripts[app_file] = vdf("AppBuild", fields)
        result.update(appBuild=str(app_file), depotBuilds=list(depot_files.values()), preview=args.preview)
    out.mkdir(parents=True, exist_ok=True)
    if scripts:
        (scripts_dir / "logs").mkdir(parents=True, exist_ok=True)
    for path, lines in scripts.items():
        temp = None
        try:
            with NamedTemporaryFile(mode="w", encoding="utf-8", newline="\n", dir=scripts_dir, delete=False) as handle:
                temp = Path(handle.name)
                handle.write("\n".join(lines) + "\n")
            temp.replace(path)
        finally:
            if temp is not None:
                temp.unlink(missing_ok=True)
    cloud_file = out / "steam-auto-cloud.json"
    write(cloud_file, cloud)
    result["autoCloudFile"] = str(cloud_file)
    return result
