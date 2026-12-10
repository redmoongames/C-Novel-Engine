"""Import placements without replacing existing authored scenes."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def main(cli, prepare, player, font, demo):
    with tempfile.TemporaryDirectory() as directory:
        scratch = Path(directory)
        project = Path(shutil.copytree(demo, scratch / 'project'))
        manifest = project / 'project.cnproj'
        original_manifest = json.loads(manifest.read_text(encoding='utf-8'))
        originals = {path: path.read_bytes() for path in project.rglob('*.scene')}
        art = next((project / 'Assets').rglob('*.png')).relative_to(project).as_posix()
        prefab = project / 'Assets/grave.furniture'
        prefab.write_text(json.dumps({'footprint': [1, 1], 'views': {'front': {
            'image': art, 'width': 24, 'height': 32, 'offset': [-12, -32], 'spriteRegion': [0, 0, 24, 32]}}}), encoding='utf-8')
        export = scratch / 'instances.json'
        bundle = {'version': 1, 'scene': 'imported-yard', 'sortingLayers': ['Ground', 'Default', 'Overhead'],
                  'instances': [
                      {'id': 'grave-a', 'prefab': 'grave', 'x': 64, 'y': 80, 'sortingLayer': 'Ground', 'sortingOrder': -5,
                       'rotation': 90, 'scale': [2, 1], 'collider': {'x': -2, 'y': -4, 'width': 4, 'height': 8}},
                      {'id': 'grave-b', 'prefab': 'grave', 'x': 168, 'y': 143, 'sortingLayer': 'Default', 'collider': True},
                      {'id': 'grave-c', 'prefab': 'unknown', 'x': 160, 'y': 192, 'sortingLayer': 'Overhead', 'active': False},
                  ]}
        env = dict(os.environ, CNOVELS_PREPARE=prepare, SDL_VIDEODRIVER='dummy', SDL_RENDER_DRIVER='software',
                   SDL_AUDIODRIVER='dummy')

        def run(*args, expected=0):
            result = subprocess.run([sys.executable, cli, *args], env=env, capture_output=True, text=True)
            assert result.returncode == expected, (result.stdout, result.stderr)
            return json.loads(result.stdout)

        export.write_text(json.dumps(bundle), encoding='utf-8')
        manifest_before = manifest.read_bytes()
        error = run('import-unity-scene', project, export, expected=1)
        assert 'Unknown Unity prefab: unknown' in error['error'], error
        assert manifest.read_bytes() == manifest_before and not list(project.rglob('imported-yard.scene'))
        bundle['instances'][2]['prefab'] = 'grave'
        export.write_text(json.dumps(bundle), encoding='utf-8')
        result = run('import-unity-scene', project, export)
        assert result['instances'] == 3 and not result['warnings'], result
        assert all(path.read_bytes() == content for path, content in originals.items())
        updated = json.loads(manifest.read_text(encoding='utf-8'))
        assert updated['startup'] == original_manifest['startup']
        assert all(updated['scenes'][key] == value for key, value in original_manifest['scenes'].items())
        data = json.loads((project / result['path']).read_text(encoding='utf-8'))
        a, b, c = data['objects'][0]['children']
        assert [node['sprite']['sortingLayer'] for node in (a, b, c)] == [-1, 0, 1]
        assert len({node['layer'] for node in (a, b, c)}) == 3
        assert (a['x'], a['y'], a['sprite']['rotation'], a['sprite']['sortingOrder']) == (64, 80, 90, -5)
        assert a['sprite']['width'] == 48 and a['sprite']['offsetX'] == -24 and a['sprite']['spriteRegion'] == [0, 0, 24, 32]
        assert a['colliderBounds'] == [-4, -4, 8, 8] and b['colliderBounds'] == [-12, -32, 24, 32]
        assert not c['enabled']
        run('validate', project)
        result = subprocess.run([player, '--project', project, '--font', font, '--frames', '2',
                                 '--scene', 'imported-yard', '--expect-scene', 'imported-yard'],
                                env=env, capture_output=True, text=True)
        assert result.returncode == 0, result.stderr
        run('import-unity-scene', project, export, expected=1)


if __name__ == '__main__':
    main(*sys.argv[1:])
