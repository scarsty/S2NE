"""Bounded SDL-dummy protocol/input check; never writes the supplied source save."""
import json
import os
import pathlib
import subprocess
import sys
import time
import threading
import queue

root = pathlib.Path(__file__).resolve().parents[2]
env = os.environ.copy()
env.update(SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
folder = root / "S2NE" / "out" / ("stdio-check-" + str(time.time_ns()))
log = open(root / "S2NE" / "out" / "stdio-input.jsonl", "w", encoding="utf-8")
err = open(root / "S2NE" / "out" / "stdio-input-stderr.log", "w", encoding="utf-8")
p = subprocess.Popen([str(root / "S2NE" / "out" / "x64" / "Release" / "S2NE.exe"),
                      "--stdio", str(root), "--save-root", str(folder), "--load", sys.argv[1]],
                     cwd=root, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                     stderr=err, text=True, encoding="utf-8")
responses = queue.Queue()

def read_responses():
    for line in p.stdout:
        responses.put(line)
    responses.put(None)

threading.Thread(target=read_responses, daemon=True).start()

def call(cmd, **args):
    p.stdin.write(json.dumps(dict(cmd=cmd, **args)) + "\n")
    p.stdin.flush()
    line = responses.get(timeout=20)
    if not line:
        raise RuntimeError("process exited: " + str(p.poll()))
    answer = json.loads(line)
    log.write(line)
    log.flush()
    assert answer["ok"], answer
    return answer.get("state", answer)

try:
    for invalid in ('{broken', '{"cmd":"unknown"}', '{"cmd":"wait","ms":-1}', '{"cmd":"mouse","x":640,"y":0}', '{"cmd":"key","key":"not-a-key"}', '{"cmd":"key","key":"Return","modifiers":["invalid"]}', '{"cmd":"key","key":"Return","modifiers":"Left Ctrl"}'):
        p.stdin.write(invalid + "\n")
        p.stdin.flush()
        answer = json.loads(responses.get(timeout=20))
        assert not answer["ok"], answer
        assert "state" in answer and "suspected_stall" not in answer["progress"], answer
    p.stdin.write('{"cmd":"obs')
    p.stdin.flush()
    time.sleep(0.1)
    assert responses.empty(), "partial line was executed"
    p.stdin.write('erve"}\n')
    p.stdin.flush()
    assert json.loads(responses.get(timeout=20))["ok"]
    state = call("wait", ms=200)
    print("scene", state["scene"], "selected", state.get("selected"), flush=True)
    print([(u["index"], u["id"], u["screen_x"], u["screen_y"], u["ap"], u["xp"]) for u in state["units"] if not u["hostile"]], flush=True)
    call("key", key="Escape")
    call("mouse", x=320, y=240, button="move")
    for _ in range(22):
        state = call("key", key="Down")
    for ally in state["units"]:
        if ally["hostile"] or ally["hp"] <= 0 or not (0 < ally["screen_x"] < 630 and 0 < ally["screen_y"] < 440):
            continue
        state = call("mouse", x=ally["screen_x"], y=ally["screen_y"])
        if state.get("selected", -1) >= 0:
            break
    print("click", state.get("selected"), state.get("battle_state"), state["commands"], flush=True)
    assert state["selected"] >= 0, "no selectable legal actor"
    state = call("key", key="Return")
    assert state["battle_state"] == 3, state
    print("attacks", state["attacks"], flush=True)
    if not any(a["enabled"] and a["id"] in (2, 3) for a in state["attacks"]):
        call("key", key="Escape")
        state = call("key", key="Escape")
        caster = next(u for u in state["units"] if u["index"] != 0 and u["controllable"] and u["occupant"] == u["index"] and u["input_hittable"] and any(u["learned"]))
        state = call("mouse", x=caster["input_x"], y=caster["input_y"])
        if state["selected"] < 0:
            for dy in (-16, 0, 16):
                for dx in (-16, 0, 16):
                    state = call("mouse", x=caster["input_x"] + dx, y=caster["input_y"] + dy)
                    if state["selected"] >= 0:
                        break
                if state["selected"] >= 0:
                    break
        print("caster selected", state["selected"], flush=True)
        state = call("key", key="Return")
    for _ in range(8):
        if state["attack_index"] in (2, 3):
            break
        state = call("key", key="Right")
    assert state["attack_index"] in (2, 3), "actor has no enabled spell/martial submenu"
    state = call("key", key="Return")
    assert state["modal"] == "skills", state
    print("skills", state["skills"], "selected failure", state["selected_skill_failure"], flush=True)
    call("key", key="Escape")
    state = call("observe")
    for _ in range(4):
        if state["battle_state"] == 1:
            break
        state = call("key", key="Escape")
    assert state["battle_state"] == 1
    for _ in range(6):
        if state["command_index"] == 0:
            break
        state = call("key", key="Left")
    assert state["command_index"] == 0
    actor = state["selected"]
    before = state["units"][actor]
    state = call("key", key="Return")
    for _ in range(8):
        if state["attack_index"] == 0:
            break
        state = call("key", key="Left")
    state = call("key", key="Return")
    print("physical target", state["target"], "state", state["battle_state"], flush=True)
    assert state["battle_state"] == 4 and state["target"] >= 0, "no legal contact target"
    target = state["target"]
    target_before = state["units"][target]["hp"]
    state = call("key", key="Return")
    for _ in range(10):
        state = call("wait", ms=1000)
        if not state["input_locked"]:
            break
    after = state["units"][actor]
    print("attack result", "target HP", target_before, state["units"][target]["hp"], "XP", before["xp"], after["xp"], "level", before["level"], after["level"], "locked", state["input_locked"], flush=True)
    assert not state["input_locked"] and after["xp"] > before["xp"], "attack did not settle reward"
    screenshot = call("screenshot")
    with open(screenshot["path"], "rb") as image:
        header = image.read(26)
        assert header[:2] == b"BM"
        assert int.from_bytes(header[18:22], "little") == 640
        assert abs(int.from_bytes(header[22:26], "little", signed=True)) == 480
    p.stdin.write('{"cmd":"observe","id":"eof-final"}')
    p.stdin.close()
    answer = json.loads(responses.get(timeout=20))
    assert answer["ok"] and answer["id"] == "eof-final"
    p.wait(timeout=10)
    print("exit", p.returncode, flush=True)
finally:
    if p.poll() is None:
        p.kill()
        p.wait()
    err.close()
    log.close()
