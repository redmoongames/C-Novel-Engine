"""Verify that a full embedded stdout pipe cannot block Player controls."""

import json
import os
from pathlib import Path
import selectors
import struct
import subprocess
import sys
import tempfile
import time


def publish(path, text):
    scratch = path.with_suffix(".tmp")
    scratch.write_text(text, encoding="utf-8")
    scratch.replace(path)


def wait_for(predicate, description, timeout=5):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(0.02)
    raise AssertionError(f"Timed out waiting for {description}")


def read_frames(pipe):
    frames = []
    received = bytearray()
    deadline = time.monotonic() + 5
    with selectors.DefaultSelector() as selector:
        selector.register(pipe, selectors.EVENT_READ)
        while time.monotonic() < deadline:
            timeout = 0.25 if len(frames) == 2 else max(0, deadline - time.monotonic())
            if not selector.select(timeout):
                break
            chunk = os.read(pipe.fileno(), 64 * 1024)
            assert chunk, "Player closed stdout while paused"
            received.extend(chunk)
            while len(received) >= 16:
                magic, size, number = struct.unpack_from(">4sIQ", received)
                assert magic == b"CNF2" and 0 < size <= 64 * 1024 * 1024, (magic, size)
                if len(received) < 16 + size:
                    break
                assert received[16:18] == b"BM", f"Frame {number} is not a BMP"
                frames.append((number, size))
                del received[:16 + size]
                assert len(frames) <= 2, "More than two frames survived a full, paused pipe"
    assert len(frames) == 2 and not received, (frames, len(received))
    assert frames[1][0] > frames[0][0] + 1, "The latest candidate did not replace older frames"
    return frames


def main(executable, project, font):
    with tempfile.TemporaryDirectory(prefix="cne-preview-transport-") as directory:
        session = Path(directory)
        state_file = session / "state.json"
        (session / "scenes.json").write_text("{}", encoding="utf-8")
        (session / "profile-request").write_text("1", encoding="utf-8")
        log_path = session / "stderr.log"
        environment = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software", SDL_AUDIODRIVER="dummy")
        args = [executable, "--project", project, "--font", font, "--window-size", "960x540",
                "--embedded-preview", "1", "--preview", session, "--state", state_file, "--activate", "start-playing"]
        with log_path.open("wb") as log, subprocess.Popen(args, env=environment, stdout=subprocess.PIPE, stderr=log) as player:
            def wait_state(predicate, description):
                def check():
                    if not state_file.exists():
                        return None
                    state = json.loads(state_file.read_text(encoding="utf-8"))
                    return state if predicate(state) else None
                return wait_for(check, description)

            try:
                initial = wait_state(lambda state: state["frame"] >= 15, "state while stdout is unread")
                # SDL_SCANCODE_RIGHT
                publish(session / "input-0.json", json.dumps([{"kind": "down", "key": 79}]))
                wait_state(lambda state: state["player"][0] > initial["player"][0], "input under backpressure")
                publish(session / "control", "pause\n")
                paused = wait_state(lambda state: state["paused"], "pause under backpressure")

                frames = read_frames(player.stdout)
                publish(session / "control", "resume\n")
                wait_state(lambda state: not state["paused"] and state["frame"] >= paused["frame"] + 15,
                           "continued state updates after resume")
                publish(session / "control", "stop\n")
                # Leave stdout unread again: a blocked writer must be able to shut down.
                assert player.wait(timeout=4) == 0, "Player did not stop cleanly under backpressure"
                profile = json.loads((session / "profile-1.json").read_text(encoding="utf-8"))
                samples = {sample["frame"]: sample for sample in profile["frames"]}
                for number, size in frames:
                    sample = samples[number]
                    assert sample["previewBytes"] == size and sample["writeMs"] > 0, sample
                assert any(frames[0][0] < sample["frame"] < frames[1][0] and
                           sample["previewBytes"] > 0 and sample["writeMs"] == 0 for sample in samples.values())
            except Exception as error:
                raise RuntimeError(log_path.read_text(encoding="utf-8", errors="replace")) from error
            finally:
                if player.poll() is None:
                    player.kill()

        (session / "control").unlink()
        with log_path.open("wb") as log, subprocess.Popen(args, env=environment, stdout=subprocess.PIPE, stderr=log) as player:
            player.stdout.close()
            try:
                assert player.wait(timeout=5) == 1, "Closed pipe should report an error rather than signal termination"
                assert "Studio disconnected its Game viewport" in log_path.read_text(encoding="utf-8")
            finally:
                if player.poll() is None:
                    player.kill()


if __name__ == "__main__":
    main(*map(lambda arg: Path(arg).resolve(), sys.argv[1:]))
