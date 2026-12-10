"""Exercise the grid command through a synthetic project and the native loaders."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data), encoding='utf-8')


def read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def main(cli, prepare, player, font, demo):
    with tempfile.TemporaryDirectory() as directory:
        scratch = Path(directory)
        project = scratch / 'source'
        assets = project / 'Assets'
        assets.mkdir(parents=True)
        image = next((Path(demo) / 'Assets').rglob('*.png'))
        shutil.copyfile(image, assets / 'art.png')
        write(project / 'project.cnproj', {'schema': 1, 'name': 'Grid test', 'packageName': 'grid-test',
              'startup': {'scene': 'game'}, 'scenes': {'game': 'Assets/game.scene'}})
        write(assets / 'tiles.tsj', {'name': 'atlas', 'tilewidth': 64, 'tileheight': 64, 'tilecount': 1,
              'columns': 1, 'image': 'art.png', 'imagewidth': 64, 'imageheight': 64, 'tileoffset': {'x': 4, 'y': -4}})
        write(assets / 'game.tmj', {'width': 8, 'height': 8, 'tilewidth': 64, 'tileheight': 64,
              'tilesets': [{'firstgid': 1, 'source': 'tiles.tsj'}], 'layers': [
                  {'type': 'tilelayer', 'name': 'floor', 'width': 8, 'height': 8, 'data': [1] * 64},
                  {'type': 'objectgroup', 'name': 'collision', 'objects': [{'id': 1, 'x': 256, 'y': 256, 'width': 64, 'height': 64}]},
                  {'type': 'objectgroup', 'name': 'spawns', 'objects': [{'id': 2, 'name': 'start', 'x': 128, 'y': 192}]},
              ]})
        write(assets / 'prop.furniture', {'schema': 1, 'footprint': [1, 2], 'views': {'front': {
            'image': 'Assets/art.png', 'width': 64, 'height': 80, 'offset': [0, -16]}}})
        write(assets / 'prop.prefab', {'schema': 1, 'object': {'type': 'Object', 'sprite': {
            'asset': 'Assets/art.png', 'width': 64, 'height': 64}}})
        write(assets / 'game.scene', {'schema': 1, 'id': 'game', 'objects': [
            {'id': 'world', 'type': 'TopDownMechanic', 'tileSize': 64, 'mainCamera': 'camera', 'children': [
                {'id': 'camera', 'type': 'Object', 'x': 240, 'y': 192, 'camera': {'width': 480, 'height': 270}},
                {'id': 'player', 'type': 'Object', 'useMapSpawn': True, 'x': 64, 'y': 128,
                 'player': {'footWidth': 16, 'footHeight': 12, 'footAnchorY': .5}, 'movement': {'speed': 96},
                 'sprite': {'asset': 'Assets/art.png', 'width': 32, 'height': 32, 'spriteRegion': [0, 0, 32, 32]}},
                {'id': 'map', 'type': 'Map2D', 'tileSize': 64, 'asset': 'Assets/game.tmj',
                 'spawnPoints': {'entry': [128, 128]}, 'children': [
                     {'id': 'prop', 'type': 'Object', 'x': 192, 'y': 160, 'reach': 48, 'collider': True,
                      'sprite': {'asset': 'Assets/art.png', 'width': 64, 'height': 80},
                      'state': 'broken', 'states': [{'id': 'broken', 'sprite': {'asset': 'Assets/art.png',
                          'width': 64, 'height': 80, 'anchorX': 32, 'offsetY': -4}}]},
                 ]},
            ]},
        ]})
        env = dict(os.environ, CNOVELS_PREPARE=prepare, SDL_VIDEODRIVER='dummy', SDL_RENDER_DRIVER='software',
                   SDL_AUDIODRIVER='dummy')

        def run(*args):
            result = subprocess.run([sys.executable, cli, *args], env=env, capture_output=True, text=True)
            assert result.returncode == 0, (result.stdout, result.stderr)
            return json.loads(result.stdout)

        def files(path):
            return {item.relative_to(path): item.read_bytes() for item in path.rglob('*') if item.is_file()}

        original = files(project)
        output, report = scratch / 'migrated', scratch / 'grid.json'
        command = ('migrate-grid', project, '--from', '64', '--to', '48')
        plan = run(*command, '--output', output, '--report', report, '--dry-run')
        assert plan['dryRun'] and not output.exists() and not report.exists() and files(project) == original
        assert run(*command)['dryRun'] and files(project) == original
        checked = run(*command, '--output', output, '--report', report)
        assert files(project) == original and checked == read(report)
        assert checked['counts'] == {'scenes': 1, 'maps': 1, 'tilesets': 1, 'prefabs': 1, 'furniture': 1,
                                     'objects': 6, 'colliders': 2, 'spawns': 2}, checked
        assert read(output / 'project.cnproj')['packageName'] == 'grid-test-grid-48'
        assert read(output / 'Assets/tiles.tsj')['tilewidth'] == 48
        assert read(output / 'Assets/tiles.tsj')['tileoffset'] == {'x': 3, 'y': -3}
        tiled = read(output / 'Assets/game.tmj')
        assert tiled['tilewidth'] == tiled['tileheight'] == 48 and tiled['width'] == 8
        assert tiled['layers'][1]['objects'][0] == {'id': 1, 'x': 192, 'y': 192, 'width': 48, 'height': 48}
        map_node = read(output / 'Assets/game.scene')['objects'][0]
        camera, hero, map_data = map_node['children']
        assert (camera['x'], camera['y'], camera['camera']['width']) == (180, 144, 480)
        assert hero['x'] == 48 and hero['movement']['speed'] == 72 and hero['player']['footWidth'] == 12
        assert hero['sprite']['spriteRegion'] == [0, 0, 32, 32]
        assert map_data['spawnPoints']['entry'] == [96, 96]
        assert map_data['children'][0]['states'][0]['sprite']['offsetY'] == -3
        assert read(output / 'Assets/prop.furniture')['footprint'] == [1, 2]
        assert read(output / 'Assets/prop.prefab')['object']['sprite']['width'] == 48
        assert files(output)[Path('Assets/art.png')] == original[Path('Assets/art.png')]
        assert not run('migrate-grid', output, '--from', '64', '--to', '48')['files']
        assert not run('migrate-grid', output, '--from', '64', '--to', '48', '--output', output)['files']
        for path, spawn in [(project, [128, 192]), (output, [96, 144])]:
            run('validate', path)
            state = scratch / 'state.json'
            result = subprocess.run([player, '--project', path, '--font', font, '--frames', '2', '--state', state],
                                    env=env, capture_output=True, text=True)
            assert result.returncode == 0 and read(state)['player'] == spawn, (result.stdout, result.stderr)


if __name__ == '__main__':
    main(*sys.argv[1:])
