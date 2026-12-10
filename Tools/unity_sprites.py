"""Import Unity sprite geometry exported as JSON and pack renderable C-Novels assets."""

import json
import math
import re
import tempfile
from pathlib import Path


def vector(value, length, *, integers=False):
    if not isinstance(value, list) or len(value) != length:
        raise ValueError(f"Expected {length} numeric coordinates")
    if any(type(number) not in (int, float) or not math.isfinite(number) or abs(number) > 65536
           or (integers and type(number) is not int) for number in value):
        raise ValueError("Invalid sprite coordinate")
    return value


def sprite_id(value):
    if not isinstance(value, str) or not re.fullmatch(r"[a-z0-9][a-z0-9_-]{0,79}", value):
        raise ValueError(f"Invalid sprite or prefab ID {value!r}")
    return value


def sprite_geometry(Image, base, sheet_cache, entry):
    path = (base / entry["image"]).resolve()
    if not path.is_relative_to(base):
        raise ValueError("Sprite image must be relative to the import bundle")
    if path not in sheet_cache:
        with Image.open(path) as source:
            if source.width > 8192 or source.height > 8192:
                raise ValueError("Sprite source image exceeds 8192 pixels")
            sheet_cache[path] = source.convert("RGBA")
    sheet = sheet_cache[path]
    x, y, width, height = vector(entry["rect"], 4, integers=True)
    if entry.get("origin", "unity") == "unity":
        y = sheet.height - y - height
    elif entry["origin"] != "top-left":
        raise ValueError("Sprite rect origin must be unity or top-left")
    if min(x, y) < 0 or min(width, height) < 1 or x + width > sheet.width or y + height > sheet.height:
        raise ValueError(f"Sprite {entry['id']} rect is outside its image")
    cropped = sheet.crop((x, y, x + width, y + height))
    if entry.get("rotated", False):
        cropped = cropped.transpose(Image.Transpose.ROTATE_90)
    original = vector(entry.get("originalSize", list(cropped.size)), 2, integers=True)
    trim = vector(entry.get("trimOffset", [0, 0]), 2, integers=True)
    if min(original) < 1 or min(trim) < 0 or any(a + b > c for a, b, c in zip(trim, cropped.size, original)):
        raise ValueError("Trim rectangle is outside the untrimmed sprite")
    pivot_x, pivot_y = vector(entry.get("pivot", [0.5, 0.5]), 2)
    if not (0 <= pivot_x <= 1 and 0 <= pivot_y <= 1):
        raise ValueError("Unity sprite pivot must be normalized")
    offset = trim[0] - pivot_x * original[0], trim[1] - (1 - pivot_y) * original[1]
    return trim_alpha(cropped, offset)


def trim_alpha(image, offset):
    box = image.getchannel("A").getbbox() or (0, 0, 1, 1)
    return image.crop(box), (offset[0] + box[0], offset[1] + box[1])


def composite_prefab(Image, sprites, prefab, limit):
    parts = prefab["parts"]
    if not 1 <= len(parts) <= 128:
        raise ValueError("Prefab must contain 1 to 128 sprite parts")
    layers = []
    for part in sorted(parts, key=lambda part: part.get("order", 0)):
        image, offset = sprites[sprite_id(part["sprite"])]
        a, b, c, d, x, y = vector(part["transform"], 6)
        determinant = a * d - b * c
        if abs(determinant) < 1e-8:
            raise ValueError("Prefab sprite transform is singular")
        x += a * offset[0] + b * offset[1]
        y += c * offset[0] + d * offset[1]
        corners = [(a * u + b * v + x, c * u + d * v + y)
                   for u in (0, image.width) for v in (0, image.height)]
        left, top = (math.floor(min(axis)) for axis in zip(*corners))
        right, bottom = (math.ceil(max(axis)) for axis in zip(*corners))
        if right - left > limit or bottom - top > limit:
            raise ValueError("A transformed prefab part exceeds the atlas size")
        # Pillow samples with the inverse of the Unity-to-Player transform.
        inverse = d / determinant, -b / determinant, -c / determinant, a / determinant
        ia, ib, ic, id_ = inverse
        layer = image.transform((right - left, bottom - top), Image.Transform.AFFINE,
                                (ia, ib, ia * (left - x) + ib * (top - y),
                                 ic, id_, ic * (left - x) + id_ * (top - y)),
                                resample=Image.Resampling.NEAREST)
        layers.append((layer, left, top))
    left = min(x for _, x, _ in layers)
    top = min(y for _, _, y in layers)
    width = max(x + layer.width for layer, x, _ in layers) - left
    height = max(y + layer.height for layer, _, y in layers) - top
    if width > limit or height > limit:
        raise ValueError("Prefab artwork exceeds the atlas size")
    result = Image.new("RGBA", (width, height))
    for layer, x, y in layers:
        result.alpha_composite(layer, (x - left, y - top))
    return trim_alpha(result, (left, top))


def pack(Image, sprites, limit, destination):
    page, x, y, row = 0, 1, 1, 0
    sheet = Image.new("RGBA", (limit, limit))
    used_width, used_height = 0, 0

    def save_page():
        sheet.crop((0, 0, used_width, used_height)).save(destination / f"atlas-{page}.png")

    for name in sorted(sprites, key=lambda name: (-sprites[name][0].height, name)):
        image, offset = sprites[name]
        width, height = image.size
        if width + 2 > limit or height + 2 > limit:
            raise ValueError(f"{name} cannot fit the atlas size {limit}")
        if x + width + 1 > limit:
            x, y, row = 1, y + row + 2, 0
        if y + height + 1 > limit:
            save_page()
            page, x, y, row = page + 1, 1, 1, 0
            sheet = Image.new("RGBA", (limit, limit))
            used_width, used_height = 0, 0
        sheet.paste(image, (x, y))
        used_width = max(used_width, x + width + 1)
        used_height = max(used_height, y + height + 1)
        yield name, f"atlas-{page}.png", [x, y, width, height], offset
        x += width + 2
        row = max(row, height)
    save_page()


def import_unity(root, source, output, limit):
    try:
        from PIL import Image
    except ImportError as error:
        raise RuntimeError("The Unity importer requires Pillow for Python 3") from error
    source = source.expanduser().resolve()
    output = (root / output).resolve()
    if not output.is_relative_to(root / "Assets") or output == root / "Assets":
        raise ValueError("Import output must be a new directory inside Assets")
    if output.exists():
        raise ValueError("Import output already exists")
    if not 64 <= limit <= 4096:
        raise ValueError("Atlas size must be between 64 and 4096")
    data = json.loads(source.read_text(encoding="utf-8-sig"))
    if data["version"] != 1 or not 1 <= len(data["sprites"]) <= 4096:
        raise ValueError("Expected Unity sprite bundle version 1 with 1 to 4096 sprites")
    sprites, sheets = {}, {}
    for entry in data["sprites"]:
        name = sprite_id(entry["id"])
        if name in sprites:
            raise ValueError(f"Duplicate sprite {name}")
        sprites[name] = sprite_geometry(Image, source.parent, sheets, entry)
    artwork = dict(sprites)
    for entry in data.get("prefabs", []):
        name = sprite_id(entry["id"])
        if name in artwork:
            raise ValueError(f"Duplicate sprite or prefab {name}")
        artwork[name] = composite_prefab(Image, sprites, entry, limit)

    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".unity-import-", dir=output.parent) as scratch:
        staged = Path(scratch) / "assets"
        staged.mkdir()
        definitions = {}
        relative = output.relative_to(root)
        for name, sheet, rect, offset in pack(Image, artwork, limit, staged):
            definition = {"footprint": [1, 1], "defaultView": "front", "solid": True, "views": {
                "front": {"image": (relative / sheet).as_posix(), "spriteRegion": rect,
                          "width": rect[2], "height": rect[3], "offset": offset}}}
            file = f"{name}.furniture"
            (staged / file).write_text(json.dumps(definition, indent=2) + "\n", encoding="utf-8")
            definitions[name] = (relative / file).as_posix()
        if output.exists():
            raise ValueError("Import output already exists")
        staged.rename(output)
    return {"ok": True, "output": str(output), "sprites": definitions}
