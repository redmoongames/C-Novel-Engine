# Build Profiles examples

Copy either project to a writable folder and open it in Studio. In Build, choose Windows Demo or Windows Full. For another platform change the profile platform. In the RPG, the gate loads the second map in Full. The Lua script also assembles a path to the barricade prefab. Both profiles declare that prefab in `includeAssets`; the exporter finds its sprite by following the prefab reference. The second map and its scene belong to Full.

The novel opens with the same chapter in both editions. The second chapter is a separate scene and file present in Full. The game variable `edition` records what Lua received from the profile.

Run `Tests/BuildProfileExamples.py` with the CLI path inside a deployed Studio package and this directory to test Play, archive contents, and the extracted Player on the host platform.
