"""Plan a world-pixel grid migration without changing the source project."""

import copy
import os
import re
import shutil
import tempfile
from pathlib import Path


RECT = ('x', 'y', 'width', 'height')
SPRITE = ('width', 'height', 'anchorX', 'anchorY', 'offsetX', 'offsetY', 'depthOffset', 'spriteOffset')
TILED_PROPERTIES = {'depth_offset', 'sprite_rise', 'radius', 'radius_y', 'shadow_origin_y', 'reach'}
COUNTS = ('scenes', 'maps', 'tilesets', 'prefabs', 'furniture', 'objects', 'colliders', 'spawns')


class GridMigration:
    def __init__(self, root, source, target, read, within):
        self.root = root
        self.source = source
        self.target = target
        self.read = read
        self.within = within
        self.documents = {}
        self.updates = {}
        self.counts = dict.fromkeys(COUNTS, 0)
        self.atlases = set()
        self.warnings = []
        self.map_ids = {}
        self.used_maps = set()

    def document(self, path):
        path = self.within(self.root, path).relative_to(self.root)
        if path not in self.documents:
            self.documents[path] = self.read(self.root / path)
            asset_id = self.documents[path].get('assetId') if path.suffix == '.map' else None
            if asset_id:
                if asset_id in self.map_ids:
                    raise ValueError(f'Duplicate map assetId {asset_id}: {path} and {self.map_ids[asset_id]}')
                self.map_ids[asset_id] = path
        return path, self.documents[path]

    def update(self, path, original, data, kind):
        if data != original:
            self.updates[path] = data
            self.counts[kind] += 1

    def pixels(self, value):
        if isinstance(value, list):
            return [self.pixels(item) for item in value]
        if type(value) not in (int, float):
            return value
        result = value * self.target / self.source
        return int(result) if result.is_integer() else result

    def fields(self, data, fields):
        for field in fields:
            if field in data:
                data[field] = self.pixels(data[field])

    def integer_fields(self, data, fields, path):
        for field in fields:
            if field in data:
                value = self.pixels(data[field])
                if type(value) is not int:
                    self.warnings.append(f'{path}: rounded {field} from {value} to {round(value)} px')
                    value = round(value)
                data[field] = value

    def map_reference(self, node, source):
        return self.map_ids.get(node.get('mapAssetId'), node.get('mapFile', source.get('asset')))

    def map_size(self, node, visited=frozenset()):
        source = self.tile_source(node)
        reference = self.map_reference(node, source)
        if 'tileSize' in node:
            if reference and 'tileGrid' not in source and 'roomLayout' not in source:
                self.document(reference)
            return (node['tileSize'],) * 2
        if 'roomLayout' in source:
            return (source['roomLayout']['cellSize'],) * 2
        if 'tileGrid' in source:
            return self.grid_size(source['tileGrid'])
        if reference:
            path, data = self.document(reference)
            if path in visited:
                raise ValueError(f'Circular map reference: {path}')
            if data.get('format') == 'cnovels-map' and data.get('schema') == 2:
                return self.map_size(data['object'], visited | {path})
            return self.grid_size(data)
        return None

    @staticmethod
    def grid_size(data):
        if 'tileSize' in data:
            return (data['tileSize'],) * 2
        if 'tilewidth' in data:
            return data['tilewidth'], data['tileheight']
        return None

    @staticmethod
    def tile_source(node):
        if 'asset' in node or 'tileGrid' in node or 'roomLayout' in node:
            return node
        return next((child for child in node.get('children', [])
                     if child.get('type') == 'TileMap2D' and 'asset' in child and 'tileLayer' not in child), node)

    def grids(self, nodes, inherited=None):
        for node in nodes:
            grid = inherited
            if node.get('type') == 'TopDownMechanic' and 'tileSize' in node:
                grid = (node['tileSize'],) * 2
                yield grid
            if node.get('type') == 'Map2D':
                size = self.map_size(node)
                size = grid or size
                if size:
                    yield size
                reference = self.map_reference(node, self.tile_source(node))
                if size == (self.source,) * 2 and reference and 'mapFile' in node:
                    path, data = self.document(reference)
                    if data.get('format') == 'cnovels-map' and data.get('schema') == 2:
                        self.used_maps.add(path)
            yield from self.grids(node.get('children', []), grid)

    def tiled_objects(self, data, colliders=False):
        for obj in data.get('objects', []):
            before = copy.deepcopy(obj)
            self.fields(obj, RECT)
            for key in ('polygon', 'polyline'):
                for point in obj.get(key, []):
                    self.fields(point, ('x', 'y'))
            for prop in obj.get('properties', []):
                if prop.get('name') in TILED_PROPERTIES:
                    self.fields(prop, ('value',))
                    if prop.get('type') == 'int' and type(prop['value']) is float:
                        prop['type'] = 'float'
            if before != obj:
                self.counts['objects'] += 1
                self.counts['colliders'] += colliders or data.get('name') == 'collision'
                self.counts['spawns'] += data.get('name') == 'spawns'
        for layer in data.get('layers', []):
            self.fields(layer, ('offsetx', 'offsety'))
            self.tiled_objects(layer, colliders)

    def atlas(self, data, path):
        self.integer_fields(data, ('tilewidth', 'tileheight', 'imagewidth', 'imageheight', 'spacing', 'margin'), path)
        self.integer_fields(data.get('tileoffset', {}), ('x', 'y'), path)
        for tile in data.get('tiles', []):
            self.integer_fields(tile, ('imagewidth', 'imageheight', 'x', 'y', 'width', 'height'), path)
            self.tiled_objects(tile.get('objectgroup', {}), colliders=True)

    def tilesets(self, data, field, base, path):
        for atlas in data.get(field, []):
            if 'source' in atlas:
                relative, _ = self.document(base / atlas['source'])
                self.atlases.add(relative)
            else:
                self.atlas(atlas, path)

    def tile_grid(self, data, path, tile_base=None):
        self.fields(data, ('tileSize', 'tilewidth', 'tileheight'))
        self.tiled_objects(data)
        self.tilesets(data, 'tilesets', path.parent if tile_base is None else tile_base, path)
        self.tilesets(data.get('tileContent', {}), 'extraTilesets', Path(), path)

    def actions(self, actions):
        for action in actions or []:
            if action.get('type') in ('particles', 'emit_particles', 'spawn_particles'):
                action.setdefault('size', 2)
                action.setdefault('speed', 42)
                action.setdefault('gravity', 60)
                self.fields(action, ('x', 'y', 'size', 'speed', 'gravity', 'offsetX', 'offsetY'))

    def sprite(self, data):
        if isinstance(data, dict):
            self.fields(data, SPRITE)

    def object(self, node, path):
        before = copy.deepcopy({key: value for key, value in node.items() if key != 'children'})
        kind = node.get('type', 'Object')
        is_map = kind == 'Map2D'
        if kind in ('Canvas', 'Interface', 'VisualNovel'):
            return
        self.fields(node, ('x', 'y', 'reach'))
        if kind not in ('Camera', 'Map2D', 'TopDownMechanic') and 'camera' not in node:
            self.fields(node, ('width', 'height'))
        self.fields(node, ('speed', 'footWidth', 'footHeight', 'anchorX', 'anchorY', 'spriteRise',
                           'depthOffset', 'spriteOffset', 'footprint', 'radius', 'radiusX', 'radiusY', 'radius_y',
                           'shadow_origin_y', 'offsetX', 'offsetY', 'colliderBounds'))
        if kind in ('TopDownMechanic', 'Map2D') and node.get('tileSize') == self.source:
            node['tileSize'] = self.target
        if is_map or kind == 'TileMap2D':
            if 'tileGrid' in node and self.grid_size(node['tileGrid']) == (self.source,) * 2:
                base = Path(node.get('mapFile', 'Assets/Map/Map2D.map')).parent if path.suffix == '.scene' else path.parent
                self.tile_grid(node['tileGrid'], path, base)
            if node.get('roomLayout', {}).get('cellSize') == self.source:
                node['roomLayout']['cellSize'] = self.target
            self.tilesets(node, 'extraTilesets', Path(), path)
        self.sprite(node.get('sprite'))
        for key, fields in {
            'movement': ('speed',), 'player': ('footWidth', 'footHeight'),
            'routine': ('speed', 'footprint', 'followDistance'), 'navigationAgent': ('speed', 'footprint', 'sight', 'leash', 'patrol', 'retreatRange'),
            'attack': ('range', 'radius', 'projectileSpeed'),
            'lightSource': ('radius', 'radiusX', 'radiusY', 'radius_y', 'shadow_origin_y', 'offsetX', 'offsetY'),
            'audioSource': ('range', 'radius', 'offsetX', 'offsetY'), 'portable': ('reach',),
            'itemPickup': ('reach',), 'spawner': ('radius', 'range', 'offsetX', 'offsetY'),
            'wall': ('x', 'y', 'width', 'height', 'offsetX', 'offsetY'),
            'particles': ('size', 'speed', 'gravity', 'offsetX', 'offsetY'),
        }.items():
            component = node.get(key)
            if isinstance(component, dict):
                self.fields(component, fields)
        for destination in node.get('routine', {}).get('schedule', []):
            self.fields(destination, ('position',))
        collider = node.get('collider')
        if isinstance(collider, dict):
            self.fields(collider, (*RECT, 'offsetX', 'offsetY', 'footprint'))
        for key, point in node.get('spawnPoints', {}).items():
            migrated = self.pixels(point)
            self.counts['spawns'] += migrated != point
            node['spawnPoints'][key] = migrated
        baseline = node.get('prefab', {}).get('baseline')
        if isinstance(baseline, dict):
            counters = self.counts.copy()
            self.object(baseline, path)
            self.counts = counters
        for key in ('on_interaction', 'on_enter'):
            self.actions(node.get(key))
        for state in node.get('states', []):
            self.sprite(state.get('sprite'))
            if isinstance(state.get('audio'), dict):
                self.fields(state['audio'], ('range', 'radius'))
            self.actions(state.get('interaction'))
        if before != {key: value for key, value in node.items() if key != 'children'}:
            if not is_map and kind != 'TopDownMechanic':
                self.counts['objects'] += 1
            self.counts['colliders'] += bool(collider or node.get('wall') or 'footprint' in node or
                                             any(state.get('collider') for state in node.get('states', [])))
        for child in node.get('children', []):
            self.object(child, path)

    def plan(self, manifest):
        assets = self.root / 'Assets'
        for path in sorted(assets.rglob('*')):
            if path.is_file() and (path.suffix in {'.map', '.tmj', '.tsj', '.furniture', '.prefab'}):
                self.document(path)
        files = dict(self.document(path) for path in manifest['scenes'].values())
        grids = {grid for data in files.values() for grid in self.grids(data.get('objects', []))}
        source_grid = (self.source,) * 2
        if source_grid in grids and grids != {source_grid}:
            raise ValueError(f'Mixed scene grids {sorted(grids)}. Shared world assets need one source grid.')
        if grids and source_grid not in grids:
            return
        has_source = source_grid in grids or any(
            self.grid_size(data) == source_grid or
            (path.suffix == '.map' and isinstance(data.get('object'), dict) and self.map_size(data['object']) == source_grid)
            for path, data in list(self.documents.items()))
        if not has_source:
            return
        for path, original in files.items():
            if not any(self.grids(original.get('objects', []))):
                continue
            data = copy.deepcopy(original)
            self.fields(data.get('weather', {}), ('wind',))
            for node in data.get('objects', []):
                self.object(node, path)
            self.update(path, original, data, 'scenes')
        for path, original in sorted(self.documents.items()):
            data = copy.deepcopy(original)
            if path.suffix in ('.map', '.tmj'):
                if 'object' in data:
                    if path in self.used_maps or self.map_size(data['object']) == source_grid:
                        self.object(data['object'], path)
                elif self.grid_size(data) == source_grid:
                    self.tile_grid(data, path)
                self.update(path, original, data, 'maps')
            elif path.suffix == '.furniture':
                for view in data.get('views', {}).values():
                    self.sprite(view)
                    self.fields(view, ('offset',))
                self.update(path, original, data, 'furniture')
            elif path.suffix == '.prefab' and isinstance(data.get('object'), dict):
                self.object(data['object'], path)
                self.update(path, original, data, 'prefabs')
        for path in sorted(self.atlases | {p for p, d in self.documents.items()
                                         if p.suffix == '.tsj' and self.grid_size(d) == source_grid}):
            original = self.documents[path]
            data = copy.deepcopy(original)
            self.atlas(data, path)
            self.update(path, original, data, 'tilesets')
        if self.updates:
            self.warnings.extend([
                f'Regenerate PNG tile atlases for the {self.target} px grid in the project asset pipeline. Image files and asset paths are unchanged.',
                'Review world coordinates in Lua, Canvas actions and other custom data. The migration handles engine world fields in scenes, maps and prefab assets.',
            ])


def migrate_grid(args, project_file, manifest, read, write, within, validate):
    root = project_file.parent
    if not (8 <= args.source <= 128 and 8 <= args.target <= 128 and args.source != args.target):
        raise ValueError('Choose two different grid sizes between 8 and 128 px')
    migration = GridMigration(root, args.source, args.target, read, within)
    migration.plan(manifest)
    if migration.updates:
        name = manifest.get('packageName', manifest['name'])
        name = re.sub(r'[^\w.-]+', '-', name).strip('-.') or 'Game'
        manifest = {**manifest, 'packageName': f'{name}-grid-{args.target}'}
        migration.updates[project_file.relative_to(root)] = manifest
    result = {'ok': True, 'from': args.source, 'to': args.target,
              'dryRun': args.dry_run or not args.output, 'counts': migration.counts,
              'packageName': manifest.get('packageName'), 'files': sorted(map(str, migration.updates)),
              'warnings': migration.warnings}
    if result['dryRun'] or not migration.updates:
        return result
    destination = Path(args.output).expanduser().resolve()
    if destination.exists() or destination.is_relative_to(root):
        raise ValueError('Choose a new output directory outside the source project')
    report = Path(args.report).expanduser().resolve() if args.report else None
    if report and (report.is_relative_to(root) or destination.is_relative_to(report)):
        raise ValueError('Choose a report path outside the source project and output directory path')
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.cn-grid-migration-', dir=destination.parent) as directory:
        staged = Path(directory) / 'project'
        shutil.copytree(root, staged, symlinks=True, ignore=shutil.ignore_patterns('.git', '.cnovels', 'Output', '.DS_Store'))
        for path in staged.rglob('*'):
            if path.is_symlink():
                source_link = within(root, path.relative_to(staged))
                target = staged / source_link.relative_to(root)
                path.unlink()
                path.symlink_to(os.path.relpath(target, path.parent))
        for path, data in migration.updates.items():
            write(within(staged, path), data)
        issues = validate(staged / project_file.name, staged, manifest)
        if issues:
            return {**result, 'ok': False, 'issues': issues}
        staged.rename(destination)
    result['output'] = str(destination / project_file.name)
    if report:
        write(report, result)
    return result
