"""Legal earned approach, real94 growth and original isolated save; explicit dummy."""
import pathlib
source = pathlib.Path(__file__).with_name("check-stdio-growth.py").read_text(encoding="utf-8")
exec(compile(source.split("try:\n", 1)[0], __file__, "exec"))
try:
    state = call("wait", ms=100)
    call("mouse", x=320, y=240, button="move")
    for _ in range(22): state = call("key", key="Down")
    actor = state["units"][0]
    print("START", actor, flush=True)
    state = call("mouse", x=actor["input_x"], y=actor["input_y"])
    actor = state["units"][0]
    call("key", key="Right")
    call("key", key="Return")
    # Saved camera: advance from (2,49) to original reachable (2,52).
    state = call("mouse", x=actor["screen_x"]-32, y=actor["screen_y"]+32)
    for _ in range(80):
        state = call("wait", ms=100)
        if not state["input_locked"]: break
    print("MOVED", state["units"][0], flush=True)
    call("key", key="Left")
    state = call("key", key="Return")
    for _ in range(8):
        if state.get("attack_index") == 3: break
        state = call("key", key="Right")
    state = call("key", key="Return")
    assert state["selected_skill"] == 94
    call("key", key="Return")
    call("key", key="Return")
    for _ in range(120):
        state = call("wait", ms=50)
        if state["modal"] == "growth":
            print("PANEL", state["growth"], "LIVE", state["units"][0], flush=True)
            assert state["input_locked"] and state["units"][0]["level"] == 10
            call("screenshot")
            call("key", key="Return")
        if not state["input_locked"] and state["modal"] != "skills": break
    print("FINAL", state["units"][0], flush=True)
    assert state["units"][0]["level"] == 11, "legal MISS may need next original turn"
    save_demo(state)
    call("quit"); p.wait(timeout=10)
finally:
    if p.poll() is None: p.kill(); p.wait()
    err.close(); log.close()
