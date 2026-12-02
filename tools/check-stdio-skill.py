"""One legal prelearned skill through stdio; explicitly SDL dummy, not desktop proof."""
import pathlib
import sys
import json
import os
import queue
import subprocess
import threading
import time

root = pathlib.Path(__file__).resolve().parents[2]
env = os.environ.copy()
env.update(SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
folder = root / "S2NE" / "out" / ("stdio-skill-" + str(time.time_ns()))
log = open(root / "S2NE" / "out" / "stdio-skill.jsonl", "w", encoding="utf-8")
err = open(root / "S2NE" / "out" / "stdio-skill-stderr.log", "w", encoding="utf-8")
p = subprocess.Popen([env.get("S2NE_STDIO_EXE", str(root / "S2NE" / "out" / "x64" / "Release" / "S2NE.exe")),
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
    state = call("wait", ms=200)
    call("mouse", x=320, y=240, button="move")
    for _ in range(22):
        state = call("key", key="Down")
    first = state["units"][0]
    state = call("mouse", x=first["input_x"], y=first["input_y"])
    assert state["selected"] == 0
    state = call("key", key="Escape")
    actor = next(u for u in state["units"] if u["id"] == 16)
    state = call("mouse", x=actor["input_x"], y=actor["input_y"])
    assert state["selected"] == actor["index"]
    state = call("key", key="Return")
    call("screenshot")
    for _ in range(8):
        if state["attack_index"] in (2, 3):
            break
        state = call("key", key="Right")
    state = call("key", key="Return")
    assert state["modal"] == "skills"
    assert state["selected_skill"] == 94 and state["selected_skill_failure"] == "none"
    before = state["units"][actor["index"]]
    print("legal skill", state["selected_skill"], "actor", before, flush=True)
    state = call("key", key="Return")
    print("target selection", state["skill_page"], flush=True)
    assert state["skill_page"] == 1
    state = call("key", key="Return")
    for step in range(15):
        state = call("wait", ms=500)
        print("step", step, "modal", state["modal"], "locked", state["input_locked"], flush=True)
        if state["modal"] != "skills" and not state["input_locked"]:
            break
    after = state["units"][actor["index"]]
    print("after", after, flush=True)
    assert after["st"] < before["st"] or after["mp"] < before["mp"] or after["ap"] < before["ap"], "no payment committed"
    assert state["modal"] != "skills" and not state["input_locked"], "skill did not finish"
    state = call("key", key="Return")
    print("postcast attacks", state["attacks"], "AP", after["ap"], flush=True)
    assert state["battle_state"] == 3
    assert not next(a["enabled"] for a in state["attacks"] if a["id"] == 3), "AP-gated martial submenu still enabled"
    call("screenshot")
    call("quit")
    p.wait(timeout=10)
    assert p.returncode == 0
finally:
    if p.poll() is None:
        p.kill()
        p.wait()
    err.close()
    log.close()
