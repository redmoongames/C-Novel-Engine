import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

try:
    from PIL import Image
except ImportError:
    sys.exit(77)


def execute(*command):
    result = subprocess.run(command, capture_output=True, text=True, timeout=15, check=False)
    assert result.returncode == 0, (result.stdout, result.stderr)
    return json.loads(result.stdout)


def main(tool, prepare, fixture):
    with tempfile.TemporaryDirectory(prefix="cne-unity-import-") as directory:
        root = Path(directory)
        project = shutil.copytree(fixture, root / "Project")
        image = Image.new("RGBA", (16, 16))
        red, blue = (219, 52, 48, 255), (31, 94, 205, 255)
        image.paste(red, (3, 10, 7, 14))
        image.paste(blue, (8, 0, 10, 3))
        image.save(root / "sheet.png")
        bundle = root / "sprites.json"
        bundle.write_text(json.dumps({"version": 1, "sprites": [
            {"id": "red", "image": "sheet.png", "rect": [0, 0, 8, 8], "pivot": [0.25, 0.25]},
            {"id": "blue", "image": "sheet.png", "rect": [8, 0, 2, 3], "origin": "top-left",
             "rotated": True, "originalSize": [6, 6], "trimOffset": [2, 1], "pivot": [0.5, 0.5]},
        ], "prefabs": [
            {"id": "sign", "parts": [{"sprite": "red", "transform": [1, 0, 0, 1, 0, 0]},
                                      {"sprite": "blue", "transform": [1, 0, 0, 1, 2, 0], "order": 1}]}
        ]}), encoding="utf-8")
        files = execute(tool, "import-unity", project, bundle, "--atlas-size", "64")["sprites"]
        views = {name: json.loads((project / file).read_text())["views"]["front"] for name, file in files.items()}
        assert views["red"]["offset"] == [1, -4] and views["blue"]["offset"] == [-1, -2], views
        assert (views["blue"]["width"], views["blue"]["height"]) == (3, 2), views
        assert len({view["image"] for view in views.values()}) == 1, views
        with Image.open(project / views["sign"]["image"]) as atlas:
            x, y, width, height = views["sign"]["spriteRegion"]
            used = set(atlas.crop((x, y, x + width, y + height)).getdata())
        assert red in used and blue in used, used
        replacement = subprocess.run([tool, "import-unity", project, bundle], capture_output=True, timeout=15)
        assert replacement.returncode == 1
        scene = project / "Assets/Scenes/interactions.scene"
        data = json.loads(scene.read_text())
        data["objects"][0]["children"].append({"id": "imported-sign", "type": "Object", "x": 180, "y": 120,
                                             "sprite": {"asset": files["sign"]}})
        scene.write_text(json.dumps(data), encoding="utf-8")
        checked = execute(prepare, project)
        assert files["sign"] in checked["files"] and views["sign"]["image"] in checked["files"], checked


if __name__ == "__main__":
    main(*sys.argv[1:])
