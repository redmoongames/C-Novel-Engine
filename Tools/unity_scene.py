"""Import placements for Unity prefab artwork already present in the project."""

import copy
from contextlib import contextmanager
import math
import os
from pathlib import Path
import shutil
import tempfile

from unity_sprites import sprite_id, vector


BUILTIN_LAYERS = {'Default': 0, 'TransparentFX': 1, 'Ignore Raycast': 2, 'Water': 4, 'UI': 5}


@contextmanager
def publish_lock(root):
    path = root / '.cnovels' / 'UnitySceneImport.lock'
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open('a+b') as lock:
        if os.name == 'nt':
            import msvcrt
            lock.seek(0)
            msvcrt.locking(lock.fileno(), msvcrt.LK_LOCK, 1)
        else:
            import fcntl
            fcntl.flock(lock.fileno(), fcntl.LOCK_EX)
        yield


def sorting_indices(manifest, entries, ordered):
    seen = list(dict.fromkeys(entry.get('sortingLayer', 'Default') for entry in entries))
    if ordered is None:
        ordered = ['Default', *(name for name in seen if name != 'Default')]
    if (not isinstance(ordered, list) or not all(isinstance(name, str) and name.strip() and name == name.strip() and
                                               not any(c in name for c in '\t\r\n') for name in ordered) or
            len(set(ordered)) != len(ordered) or any(name not in ordered for name in seen)):
        raise ValueError('sortingLayers must list each sorting layer once, in draw order')
    user_layers = manifest.setdefault('layers', {})
    slots = {**BUILTIN_LAYERS, **{name: int(slot) for slot, name in user_layers.items()}}
    available = iter(sorted(set(range(8, 32)) - set(slots.values())))
    for name in seen:
        if name not in slots:
            slot = next(available, None)
            if slot is None:
                raise ValueError(f'No project layer slot is available for Unity layer {name}')
            user_layers[str(slot)] = name
            slots[name] = slot
    zero = ordered.index('Default') if 'Default' in ordered else 0
    return {name: (slots[name], ordered.index(name) - zero) for name in seen}


def prefab_art(root, identifier, presets, read, within):
    reference = presets.get(identifier)
    if reference is None:
        matches = [path for extension in ('.furniture', '.prefab')
                   for path in (root / 'Assets').rglob(identifier + extension)]
        if not matches:
            raise ValueError(f'Unknown Unity prefab: {identifier}')
        if len(matches) != 1:
            raise ValueError(f'Ambiguous Unity prefab {identifier}. Set its asset in prefabs.')
        reference = matches[0].relative_to(root).as_posix()
    asset = within(root, reference)
    data = read(asset)
    if asset.suffix == '.prefab':
        obj = data['object']
        sprite = copy.deepcopy(obj['sprite'])
        sprite.setdefault('width', obj.get('width', 16))
        sprite.setdefault('height', obj.get('height', 16))
        sprite['offsetX'] = sprite.get('offsetX', -sprite.get('anchorX', 0))
        sprite['offsetY'] = sprite.get('offsetY', -sprite.get('anchorY', 0))
        return sprite
    if asset.suffix == '.furniture':
        view = data['views'][data.get('defaultView', 'front')]
        width, height = view['width'], view['height']
        x, y = view.get('offset', [0, 0])
        sprite = {'asset': view['image'], 'width': width, 'height': height, 'offsetX': x, 'offsetY': y}
        for field in ('spriteRegion', 'flipX'):
            if field in view:
                sprite[field] = view[field]
        return sprite
    raise ValueError(f'Unity prefab {identifier} must reference a .furniture or .prefab file')


def rotated_bounds(box, sx, sy, angle):
    x, y, width, height = box
    rotation = math.radians(angle)
    c, s = math.cos(rotation), math.sin(rotation)
    points = [(a * sx * c - b * sy * s, a * sx * s + b * sy * c)
              for a in (x, x + width) for b in (y, y + height)]
    horizontal, vertical = zip(*points)
    left, top = min(horizontal), min(vertical)
    return [round(value, 9) for value in (left, top, max(horizontal) - left, max(vertical) - top)]


def object_instance(entry, identifier, artwork, layer, rank, index):
    x, y, angle = vector([entry['x'], entry['y'], entry.get('rotation', 0)], 3)
    scale = entry.get('scale', 1)
    sx, sy = vector(scale if isinstance(scale, list) else [scale, scale], 2)
    if min(abs(sx), abs(sy)) < 0.0001 or max(abs(sx), abs(sy)) > 64:
        raise ValueError(f'{identifier}: scale must be nonzero and at most 64 in magnitude')
    order = entry.get('sortingOrder', 0)
    active = entry.get('active', True)
    if type(order) is not int or not -32768 <= order <= 32767 or type(active) is not bool:
        raise ValueError(f'{identifier}: invalid sortingOrder or active flag')
    sprite = artwork.copy()
    left, top, width, height = vector([sprite['offsetX'], sprite['offsetY'], sprite['width'], sprite['height']], 4)
    if min(width, height) <= 0:
        raise ValueError(f'{identifier}: prefab artwork has no dimensions')
    visual = rotated_bounds([left, top, width, height], sx, sy, angle)
    sprite.update(width=width * abs(sx), height=height * abs(sy),
                  offsetX=min(left * sx, (left + width) * sx), offsetY=min(top * sy, (top + height) * sy),
                  rotation=angle % 360, flipX=bool(sprite.get('flipX', False)) != (sx < 0),
                  flipY=bool(sprite.get('flipY', False)) != (sy < 0), sortingLayer=rank, sortingOrder=order)
    node = {'id': sprite_id(entry.get('id', f'{identifier[:65]}-{index}')), 'name': entry.get('name', identifier),
            'type': 'Object', 'x': x, 'y': y, 'enabled': active, 'layer': layer, 'sprite': sprite,
            'snapToGrid': False}
    collider = entry.get('collider', False)
    if collider is True:
        node.update(collider=True, colliderBounds=visual)
    elif isinstance(collider, dict):
        box = vector([collider.get('x', 0), collider.get('y', 0), collider['width'], collider['height']], 4)
        if min(box[2:]) <= 0:
            raise ValueError(f'{identifier}: collider width and height must be positive')
        node.update(collider=True, colliderBounds=rotated_bounds(box, sx, sy, angle))
    elif collider is not False:
        raise ValueError(f'{identifier}: collider must be a boolean or rectangle')
    return node, visual


def import_unity_scene(project_file, original, source, read, write, within, validate):
    root = project_file.parent
    export = read(source.expanduser().resolve())
    entries = export.get('instances')
    if export.get('version') != 1 or not isinstance(entries, list) or not 1 <= len(entries) <= 10000:
        raise ValueError('Expected Unity scene bundle version 1 with 1 to 10000 instances')
    scene_id = sprite_id(export.get('scene', source.stem))
    relative = f'Assets/Scenes/{scene_id}.scene'
    destination = within(root, relative)
    if scene_id in original['scenes'] or destination.exists() or (root / relative).is_symlink():
        raise ValueError(f'Scene already exists: {scene_id}')
    manifest = copy.deepcopy(original)
    layers = sorting_indices(manifest, entries, export.get('sortingLayers'))
    presets = export.get('prefabs', {})
    if not isinstance(presets, dict):
        raise ValueError('prefabs must map Unity prefab IDs to project assets')
    tile = export.get('tileSize', 48)
    if type(tile) is not int or not 8 <= tile <= 128:
        raise ValueError('tileSize must be an integer from 8 to 128')
    used, artwork, nodes = {'scene', 'imported-map', 'imported-camera'}, {}, []
    right, bottom = 480, 270
    warnings = []
    for index, entry in enumerate(entries, 1):
        identifier = sprite_id(entry['prefab'])
        if identifier not in artwork:
            artwork[identifier] = prefab_art(root, identifier, presets, read, within)
        layer, rank = layers[entry.get('sortingLayer', 'Default')]
        node, visual = object_instance(entry, identifier, artwork[identifier], layer, rank, index)
        if node['id'] in used:
            raise ValueError(f'Duplicate Unity instance ID: {node["id"]}')
        used.add(node['id'])
        nodes.append(node)
        bounds = [visual, node.get('colliderBounds', visual)]
        right = max(right, *(node['x'] + box[0] + box[2] for box in bounds))
        bottom = max(bottom, *(node['y'] + box[1] + box[3] for box in bounds))
        if any(node['x'] + box[0] < 0 or node['y'] + box[1] < 0 for box in bounds):
            warnings.append(f'{node["id"]} extends beyond the top or left map edge')
    width, height = math.ceil(right / tile) + 1, math.ceil(bottom / tile) + 1
    if width > 4096 or height > 4096:
        raise ValueError('Imported scene exceeds 4096 grid cells per axis')
    scene = {'schema': 1, 'id': scene_id, 'name': export.get('name', scene_id), 'objects': [
        {'id': 'imported-map', 'type': 'Map2D', 'lighting': False,
         'tileGrid': {'tileSize': tile, 'width': width, 'height': height, 'walls': []}, 'children': nodes},
        {'id': 'imported-camera', 'type': 'Object', 'x': min(right / 2, 1920), 'y': min(bottom / 2, 1080),
         'camera': {'width': min(width * tile, 3840), 'height': min(height * tile, 2160)}},
    ]}
    manifest['scenes'][scene_id] = relative
    with tempfile.TemporaryDirectory(prefix='cn-unity-scene-') as scratch:
        staged = Path(scratch).resolve() / 'project'
        shutil.copytree(root, staged, symlinks=True, ignore=shutil.ignore_patterns('.git', '.cnovels', 'Output', '.DS_Store'))
        write(within(staged, relative), scene)
        staged_manifest = staged / project_file.name
        write(staged_manifest, manifest)
        issues = validate(staged_manifest, staged, manifest)
        if issues:
            return {'ok': False, 'issues': issues}
    with publish_lock(root):
        if read(project_file) != original:
            raise ValueError('The project manifest changed during import. Retry with the updated project.')
        if not write(destination, scene, exclusive=True):
            raise ValueError(f'Scene already exists: {scene_id}')
        try:
            write(project_file, manifest)
        except Exception:
            destination.unlink()
            raise
    return {'ok': True, 'scene': scene_id, 'path': relative, 'instances': len(nodes), 'warnings': warnings}
