"""Controlled stage4 fixture: original auto-battle input, not natural campaign proof."""
import json
import os
import pathlib
import queue
import subprocess
import threading
import time
import argparse
import hashlib

root = pathlib.Path(__file__).resolve().parents[2]
out = root / "S2NE" / "out" / "growth-check"
env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
responses = queue.Queue()
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--executable", type=pathlib.Path, default=root / "S2NE" / "out" / "x64" / "Release" / "S2NE.exe")
modes = parser.add_mutually_exclusive_group()
for name in ("status", "damage", "mixed", "direction", "drain"):
    modes.add_argument("--" + name, action="store_true")
args = parser.parse_args()
executable = args.executable.resolve(strict=True)
status_mode = args.status
damage_mode = args.damage
mixed_mode = args.mixed
direction_mode = args.direction
prefix = "ai-status-input" if status_mode else "ai-skill-input"
fixture = "ai-status-controlled.sav" if status_mode else "ai-skill-controlled.sav"
if damage_mode:
    status_mode = True
    prefix = "ai-damage-input"
    fixture = "ai-damage-controlled.sav"
if mixed_mode:
    prefix = "ai-award-mixed-input"
    fixture = "ai-award-mixed-controlled.sav"
if direction_mode:
    status_mode = True
    prefix = "ai-direction-input"
    fixture = "ai-direction-controlled.sav"
if args.drain:
    status_mode = True
    prefix = "ai-drain-input"
    fixture = "ai-drain-controlled.sav"
source = out / fixture
source_hash = hashlib.sha256(source.read_bytes()).digest()
with open(out / (prefix + "-stderr.log"), "w", encoding="utf-8") as err, open(out / (prefix + ".jsonl"), "w", encoding="utf-8") as log:
    game = subprocess.Popen([str(executable),
                             "--stdio", str(root), "--save-root", str(out / ("ai-skill-input-" + str(time.time_ns()))),
                             "--load", str(source)],
                            cwd=root, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=err, env=env, text=True, encoding="utf-8")

    def read():
        try:
            for line in game.stdout:
                log.write(line)
                log.flush()
                responses.put(line)
        finally:
            responses.put(None)

    reader = threading.Thread(target=read, daemon=True)
    reader.start()

    sequence = 0

    def call(cmd, **args):
        global sequence
        sequence += 1
        game.stdin.write(json.dumps(dict(cmd=cmd, id=sequence, **args)) + "\n")
        game.stdin.flush()
        try:
            line = responses.get(timeout=40)
        except queue.Empty as exc:
            raise TimeoutError("AI input response timeout; do not replay the request") from exc
        if line is None:
            raise RuntimeError(f"AI input stream closed: exit={game.poll()}")
        answer = json.loads(line)
        if answer.get("id") != sequence or not answer.get("ok"):
            raise RuntimeError(f"AI input rejected or response identity mismatch: {answer}")
        return answer.get("state", answer)

    try:
        state = call("wait", ms=200)
        before = state["units"][1]
        call("mouse", x=320, y=240, button="right")
        state = call("mouse", x=1, y=1, button="move")
        for _ in range(6):
            if state.get("battle_menu_selected") == 3:
                break
            state = call("key", key="Down")
        state = call("key", key="Return")
        if state.get("battle_menu_page") == 3:
            call("key", key="Return")
        for tick in range(100):
            state = call("wait", ms=500)
            assert not state.get("blocker"), state.get("blocker")
            after = state["units"][1]
            if mixed_mode:
                if state.get("turn", 0) > 12 and not state.get("input_locked"):
                    print("CONTROLLED mixed automatic actors including enemy damage completed turn", state["turn"], "without award blocker")
                    break
                continue
            if status_mode and after["mp"] < before["mp"]:
                assert after["ap"] < before["ap"], state
                assert not state.get("blocker"), state
                print("CONTROLLED original auto menu -> AI visual/feedback/payment", prefix, tick,
                      "MP", before["mp"], after["mp"], "AP", before["ap"], after["ap"])
                break
            if not status_mode and after["hp"] > before["hp"]:
                assert after["mp"] < before["mp"] and after["ap"] < before["ap"], state
                print("CONTROLLED original auto menu -> AI visual/feedback/growth/payment", tick,
                      "HP", before["hp"], after["hp"], "MP", before["mp"], after["mp"], "AP", before["ap"], after["ap"])
                break
        else:
            raise AssertionError("AI heal not observed: " + str({k: v for k, v in state.items() if k != "units"}))
    finally:
        game.stdin.close()
        try:
            game.wait(timeout=20)
        except subprocess.TimeoutExpired:
            game.kill()
            game.wait()
        reader.join(timeout=2)
        game.stdout.close()
        if hashlib.sha256(source.read_bytes()).digest() != source_hash:
            raise RuntimeError("AI input regression changed its source fixture")
