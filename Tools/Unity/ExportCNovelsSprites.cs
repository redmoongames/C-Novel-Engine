using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.RegularExpressions;
using UnityEditor;
using UnityEditor.Sprites;
using UnityEditor.U2D;
using UnityEngine;
using UnityEngine.U2D;
using Object = UnityEngine.Object;

public static class ExportCNovelsSprites
{
    [Serializable]
    private sealed class SpriteRecord
    {
        public string id, image;
        public int[] rect;
        public float[] pivot;
    }

    [Serializable]
    private sealed class Part
    {
        public string sprite;
        public float[] transform;
        public int order;
    }

    [Serializable]
    private sealed class PrefabRecord
    {
        public string id;
        public List<Part> parts = new List<Part>();
    }

    [Serializable]
    private sealed class Bundle
    {
        public int version = 1;
        public List<SpriteRecord> sprites = new List<SpriteRecord>();
        public List<PrefabRecord> prefabs = new List<PrefabRecord>();
    }

    [MenuItem("Assets/Export Sprite Geometry for C-Novels")]
    private static void Export()
    {
        string parent = EditorUtility.OpenFolderPanel("Export C-Novels sprite bundle", "", "");
        if (string.IsNullOrEmpty(parent)) return;
        string path = Path.Combine(parent, "CNovelsSprites-" + Guid.NewGuid().ToString("N").Substring(0, 8));
        Directory.CreateDirectory(path);
        var export = new Writer(path);
        foreach (var asset in Selection.objects)
            export.Add(asset);
        export.Save();
        Debug.Log("C-Novels sprite bundle: " + path);
    }

    private sealed class Writer
    {
        private readonly string directory;
        private readonly Bundle bundle = new Bundle();
        private readonly HashSet<string> ids = new HashSet<string>(StringComparer.Ordinal);
        private readonly HashSet<Object> seen = new HashSet<Object>();
        private readonly Dictionary<Sprite, SpriteRecord> sprites = new Dictionary<Sprite, SpriteRecord>();
        private readonly Dictionary<Texture2D, string> sheets = new Dictionary<Texture2D, string>();

        public Writer(string directory) { this.directory = directory; }

        public void Add(Object asset)
        {
            if (!asset || !seen.Add(asset)) return;
            if (asset is Sprite sprite) AddSprite(sprite);
            else if (asset is SpriteAtlas atlas)
            {
                var master = atlas.GetMasterAtlas();
                if (master) Add(master);
                foreach (var packable in atlas.GetPackables()) Add(packable);
            }
            else if (asset is GameObject prefab && PrefabUtility.IsPartOfPrefabAsset(prefab)) AddPrefab(prefab);
            else
            {
                var path = AssetDatabase.GetAssetPath(asset);
                if (AssetDatabase.IsValidFolder(path))
                {
                    foreach (var guid in AssetDatabase.FindAssets("t:Texture2D", new[] {path}).OrderBy(value => value))
                        Add(AssetDatabase.LoadMainAssetAtPath(AssetDatabase.GUIDToAssetPath(guid)));
                }
                else if (asset is Texture2D)
                    foreach (var child in AssetDatabase.LoadAllAssetsAtPath(path).OfType<Sprite>()) Add(child);
            }
        }

        private string Id(string name)
        {
            var start = Regex.Replace(name.ToLowerInvariant(), "[^a-z0-9_-]+", "-").Trim('-', '_');
            if (start.Length == 0) start = "sprite";
            if (start.Length > 70) start = start.Substring(0, 70);
            var id = start;
            for (int i = 2; !ids.Add(id); ++i) id = start + "-" + i;
            return id;
        }

        private SpriteRecord AddSprite(Sprite sprite)
        {
            if (sprites.TryGetValue(sprite, out var saved)) return saved;
            var texture = SpriteUtility.GetSpriteTexture(sprite, false);
            if (!texture) throw new InvalidOperationException("Missing source texture for " + sprite.name);
            if (!sheets.TryGetValue(texture, out var image))
            {
                image = "sheet-" + sheets.Count + ".png";
                WriteTexture(texture, Path.Combine(directory, image));
                sheets.Add(texture, image);
            }
            var rect = sprite.rect;
            var record = new SpriteRecord
            {
                id = Id(sprite.name),
                image = image,
                rect = new[] {Mathf.RoundToInt(rect.x), Mathf.RoundToInt(rect.y),
                              Mathf.RoundToInt(rect.width), Mathf.RoundToInt(rect.height)},
                pivot = new[] {sprite.pivot.x / rect.width, sprite.pivot.y / rect.height}
            };
            sprites.Add(sprite, record);
            bundle.sprites.Add(record);
            return record;
        }

        private void AddPrefab(GameObject prefab)
        {
            var renderers = prefab.GetComponentsInChildren<SpriteRenderer>()
                .Where(renderer => renderer.enabled && renderer.sprite && renderer.drawMode == SpriteDrawMode.Simple)
                .OrderBy(renderer => SortingLayer.GetLayerValueFromID(renderer.sortingLayerID))
                .ThenBy(renderer => renderer.sortingOrder).ToArray();
            if (renderers.Length == 0) return;
            var result = new PrefabRecord {id = Id(prefab.name)};
            float pixelsPerUnit = renderers[0].sprite.pixelsPerUnit;
            foreach (var renderer in renderers)
            {
                var matrix = prefab.transform.worldToLocalMatrix * renderer.transform.localToWorldMatrix;
                float xScale = (renderer.flipX ? -1 : 1) * pixelsPerUnit / renderer.sprite.pixelsPerUnit;
                float yScale = (renderer.flipY ? -1 : 1) * pixelsPerUnit / renderer.sprite.pixelsPerUnit;
                result.parts.Add(new Part
                {
                    sprite = AddSprite(renderer.sprite).id,
                    order = result.parts.Count,
                    transform = new[] {matrix.m00 * xScale, -matrix.m01 * yScale,
                                       -matrix.m10 * xScale, matrix.m11 * yScale,
                                       matrix.m03 * pixelsPerUnit, -matrix.m13 * pixelsPerUnit}
                });
            }
            bundle.prefabs.Add(result);
        }

        public void Save()
        {
            if (bundle.sprites.Count == 0) throw new InvalidOperationException("Select Sprites, a Sprite Atlas or a 2D Prefab.");
            File.WriteAllText(Path.Combine(directory, "sprites.json"), JsonUtility.ToJson(bundle, true));
        }
    }

    private static void WriteTexture(Texture2D texture, string path)
    {
        var target = RenderTexture.GetTemporary(texture.width, texture.height, 0, RenderTextureFormat.ARGB32);
        var previous = RenderTexture.active;
        var copy = new Texture2D(texture.width, texture.height, TextureFormat.RGBA32, false);
        try
        {
            Graphics.Blit(texture, target);
            RenderTexture.active = target;
            copy.ReadPixels(new Rect(0, 0, texture.width, texture.height), 0, 0);
            copy.Apply();
            File.WriteAllBytes(path, copy.EncodeToPNG());
        }
        finally
        {
            Object.DestroyImmediate(copy);
            RenderTexture.active = previous;
            RenderTexture.ReleaseTemporary(target);
        }
    }
}
