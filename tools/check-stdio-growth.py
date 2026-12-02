"""Bounded original-input progression; dummy explicitly, no save/stat injection."""
import pathlib

driver = pathlib.Path(__file__).with_name("check-stdio-skill.py").read_text(encoding="utf-8")
exec(compile(driver.split("try:\n", 1)[0], __file__, "exec"))
log.close()
log = open(root / "S2NE" / "out" / "stdio-growth.jsonl", "w", encoding="utf-8")
def save_demo(state):
    call("key", key="Escape")
    call("key", key="Escape")
    state = call("mouse", x=620, y=460, button="right")
    call("mouse", x=1, y=1, button="move")
    for key in ("Up", "Up", "Up", "Up", "Up", "Down", "Down", "Return", "Down", "Return", "Return", "Return"):
        state = call("key", key=key)
        print("SAVE NAV", key, state.get("modal"), state.get("battle_menu_page"), state.get("battle_menu_selected"), flush=True)
    print("SAVE", folder, state.get("modal"), state.get("turn"), flush=True)
    for _ in range(3):
        state = call("key", key="Escape")
    return state
try:
    actor_id = int(os.environ.get("S2NE_GROWTH_ACTOR", "16"))
    state = call("wait", ms=200)
    call("mouse", x=320, y=240, button="move")
    for _ in range(22):
        state = call("key", key="Down")
    first = state["units"][0]
    state = call("mouse", x=first["input_x"], y=first["input_y"])
    call("key", key="Escape")
    actor = next(u for u in state["units"] if u["id"] == actor_id)
    state = call("mouse", x=actor["input_x"], y=actor["input_y"])
    if os.environ.get("S2NE_GROWTH_MOVE"):
        state = call("key", key="Right")
        state = call("key", key="Return")
        x, y = map(int, os.environ["S2NE_GROWTH_MOVE"].split(","))
        state = call("mouse", x=x, y=y)
        for _ in range(40):
            state = call("wait", ms=100)
            if not state["input_locked"]:
                break
        print("MOVED", state.get("battle_state"), state["units"][actor["index"]], flush=True)
        state = call("key", key="F10")
        for _ in range(160):
            state = call("wait", ms=100)
            if state["scene"] == "battle" and state["turn"] > 11 and not state["input_locked"]:
                break
            if state.get("campaign_dialogue"):
                state = call("key", key="Return")
        print("AFTER TURN", {k:v for k,v in state.items() if k not in ("units", "skills", "commands", "attacks")}, flush=True)
        for destination in os.environ.get("S2NE_GROWTH_MORE_MOVES", "").split(";"):
            if not destination:
                continue
            if state["scene"] != "battle":
                break
            old_turn = state["turn"]
            state = call("key", key="Right")
            state = call("key", key="Return")
            x, y = map(int, destination.split(","))
            state = call("mouse", x=x, y=y)
            for _ in range(80):
                state = call("wait", ms=100)
                if not state["input_locked"]:
                    break
            print("MOVE NEXT", state["units"][actor["index"]], flush=True)
            if destination == os.environ.get("S2NE_GROWTH_ATTACK_AT"):
                if os.environ.get("S2NE_GROWTH_SAVE_APPROACH"):
                    save_demo(state)
                    call("quit")
                    p.wait(timeout=10)
                    sys.exit(0)
                break
            state = call("key", key="F10")
            for _ in range(240):
                state = call("wait", ms=100)
                if state["scene"] == "battle" and state["turn"] > old_turn and not state["input_locked"]:
                    break
                if state.get("campaign_dialogue"):
                    state = call("key", key="Return")
            print("NEXT TURN", {k:v for k,v in state.items() if k not in ("units", "skills", "commands", "attacks")}, flush=True)
    for action in range(12):
        if state["scene"] != "battle":
            print("FLOW", {k:v for k,v in state.items() if k not in ("units", "skills", "commands", "attacks")}, flush=True)
            break
        if state["selected"] < 0:
            actor = next(u for u in state["units"] if u["id"] == actor_id)
            if not actor["input_hittable"]:
                print("STOP actor outside view", actor, flush=True)
                break
            state = call("mouse", x=actor["input_x"], y=actor["input_y"])
        if state["battle_state"] != 1:
            state = call("key", key="Escape")
        for _ in range(6):
            if state["command_index"] == 0:
                break
            state = call("key", key="Left")
        state = call("key", key="Return")
        if os.environ.get("S2NE_GROWTH_SKILL"):
            for _ in range(8):
                if state["attack_index"] == 3:
                    break
                state = call("key", key="Right")
            state = call("key", key="Return")
            if state.get("modal") != "skills":
                raise RuntimeError("original skill menu not available")
            print("SKILL", state.get("selected_skill"), state.get("selected_skill_failure"), flush=True)
            state = call("key", key="Return")
            print("TARGET", state.get("skill_page"), flush=True)
            state = call("key", key="Tab")
            state = call("key", key="Return")
        else:
            if not state["attacks"][0]["enabled"]:
                print("STOP no legal contact/AP", flush=True)
                break
            for _ in range(8):
                if state["attack_index"] == 0:
                    break
                state = call("key", key="Left")
            state = call("key", key="Return")
            if state["battle_state"] != 4:
                print("STOP no reachable target", flush=True)
                break
            state = call("key", key="Return")
        grew = False
        for _ in range(80):
            state = call("wait", ms=100)
            if state["modal"] == "growth":
                print("PANEL", state["growth"], "locked", state["input_locked"], flush=True)
                call("screenshot")
                state = call("key", key="Return")
                grew = True
            if not state["input_locked"]:
                break
        actor = next(u for u in state["units"] if u["id"] == actor_id)
        print("ACTION", action, "turn", state["turn"], "XP", actor["xp"], "level", actor["level"], "AP", actor["ap"], flush=True)
        if grew:
            for _ in range(80):
                state = call("wait", ms=100)
                if state["modal"] == "growth":
                    state = call("key", key="Return")
                if not state["input_locked"]:
                    break
            actor = next(u for u in state["units"] if u["id"] == actor_id)
            print("COMMITTED", actor, "locked", state["input_locked"], flush=True)
            assert actor["level"] > 10 and not state["input_locked"]
        if grew or actor["level"] > 10 and actor_id == 11:
            call("screenshot")
            if os.environ.get("S2NE_GROWTH_SAVE_FINAL"):
                save_demo(state)
            break
        if actor["ap"] < 20:
            call("key", key="Escape")
            state = call("key", key="F10")
            for _ in range(100):
                state = call("wait", ms=100)
                if state["scene"] == "battle" and not state["input_locked"] and state["turn"] > 12:
                    break
                if state["modal"] == "growth":
                    print("TURN PANEL", state["growth"], "live", state["units"][0], "locked", state["input_locked"], flush=True)
                    call("screenshot")
                    state = call("key", key="Return")
                    grew = True
                elif state["modal"] == "campaign" or state["scene"] == "prologue":
                    state = call("key", key="Return")
            if state["scene"] != "battle":
                print("FLOW", {k:v for k,v in state.items() if k not in ("units", "skills", "commands", "attacks")}, flush=True)
    call("quit")
    p.wait(timeout=10)
finally:
    if p.poll() is None:
        p.kill()
        p.wait()
    err.close()
    log.close()
