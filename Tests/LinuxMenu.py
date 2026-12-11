"""Launch an exported Linux archive through its installed desktop entry."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import time


def main(report):
    artifact = Path(report["artifact"])
    launcher_name = Path(report["launcher"]).name
    icon_path = report["application"]["icon"]
    installer = Path("Resources/install-menu-entry")
    with tempfile.TemporaryDirectory(prefix="cne-linux-menu-") as temp:
        root = Path(temp).resolve()
        extract = root/"Original 75% 'archive'"
        with tarfile.open(report["archive"]) as archive:
            archive.extractall(extract, filter="data")
        game = extract/artifact.name
        launcher = game/launcher_name
        launcher.rename(game/".menu-test-launcher")
        # Bound the runtime of the real Player launched by GIO and capture its scene.
        launcher.write_text('#!/bin/sh\nset -e\n./.menu-test-launcher --frames 2 --expect-scene startup '
                            '--state "$CNOVELS_MENU_TEST_STATE"\n'
                            'touch "$CNOVELS_MENU_TEST_STATE.done"\n', encoding="utf-8")
        launcher.chmod(0o755)

        state = root/"state.json"
        finished = state.with_suffix(".json.done")
        data_home = root/"Menu data"
        env = dict(os.environ, XDG_DATA_HOME=str(data_home), CNOVELS_MENU_TEST_STATE=str(state),
                   SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software", SDL_AUDIODRIVER="dummy")

        def verify(game):
            subprocess.run([game/installer], check=True, env=env, timeout=5)
            entry, = (data_home/"applications").glob("*.desktop")
            subprocess.run(["desktop-file-validate", entry], check=True, timeout=5)
            desktop = entry.read_text(encoding="utf-8")
            expected_icon = str(game/icon_path).replace("\\", "\\\\").replace(" ", "\\s")
            assert f"Icon={expected_icon}\n" in desktop, desktop
            assert (game/icon_path).is_file()
            subprocess.run(["gio", "launch", entry], check=True, env=env, timeout=10)
            for _ in range(200):
                if finished.exists():
                    break
                time.sleep(0.05)
            assert finished.exists(), "Player launched through the menu did not complete successfully"
            assert json.loads(state.read_text(encoding="utf-8"))["scene"] == "startup"
            finished.unlink()
            state.unlink()
            return entry

        entry = verify(game)
        moved = root/"Moved game = $HOME \\ %f"
        game.rename(moved)
        assert verify(moved) == entry
        subprocess.run([moved/installer, "--remove"], check=True, env=env, timeout=5)
        assert not entry.exists()
        print("Validated the desktop entry, packaged icon and native Player launch before and after the move")


if __name__ == "__main__":
    main(json.loads(Path(sys.argv[1]).read_text(encoding="utf-8")))
