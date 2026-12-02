"""Real learned skill use only; explicit dummy, immutable earned source SAVE."""
import pathlib
source = pathlib.Path(__file__).with_name("check-stdio-growth.py").read_text(encoding="utf-8")
exec(compile(source.split("try:\n", 1)[0], __file__, "exec"))
try:
    state = call("wait", ms=100)
    if state["modal"] == "learning":
        print("LEARNING NOTICE", state["learning"], "locked", state["input_locked"], flush=True)
        call("screenshot")
        state = call("key", key="Return")
    if state.get("campaign_defeated"): raise AssertionError("legal waiting strategy lost campaign before learning threshold")
    for _ in range(300):
        if state["scene"] == "battle" and not state["input_locked"]: break
        if state.get("campaign_dialogue"): state = call("key", key="Return")
        state = call("wait", ms=100)
    call("mouse", x=320, y=240, button="move")
    for _ in range(int(os.environ.get("S2NE_LEARNING_CAMERA_DOWN", "26"))): state = call("key", key="Down")
    for _ in range(int(os.environ.get("S2NE_LEARNING_CAMERA_RIGHT", "0"))): state = call("key", key="Right")
    actor_id = int(os.environ.get("S2NE_LEARNING_ACTOR", "16"))
    skill_id = int(os.environ.get("S2NE_LEARNING_SKILL", "96"))
    group = int(os.environ.get("S2NE_LEARNING_GROUP", "9"))
    bit = int(os.environ.get("S2NE_LEARNING_BIT", "32"))
    if os.environ.get("S2NE_LEARNING_NEXT_TURN"):
        old_turn = state["turn"]
        state = call("key", key="F10")
        for _ in range(600):
            state = call("wait", ms=100)
            if state["modal"] == "growth": state = call("key", key="Return")
            if state.get("campaign_dialogue"): state = call("key", key="Return")
            if state["scene"] == "battle" and state["turn"] > old_turn and not state["input_locked"]: break
    actor = next(u for u in state["units"] if u["id"] == actor_id)
    before = actor.copy()
    for action in range(40):
        if state["selected"] >= 0: state = call("key", key="Escape")
        if action == 6 and skill_id == 96:
            skill_id = 94
        for _ in range(80):
            actor = next(u for u in state["units"] if u["id"] == actor_id)
            if 80 <= actor["input_x"] <= 440 and 80 <= actor["input_y"] <= 350: break
            key = "Down" if actor["input_y"] > 350 else "Up"
            if actor["input_x"] > 440: key = "Right"
            elif actor["input_x"] < 80: key = "Left"
            state = call("key", key=key)
        actor = next(u for u in state["units"] if u["id"] == actor_id)
        state = call("mouse", x=actor["input_x"], y=actor["input_y"])
        state = call("key", key="Return")
        for _ in range(8):
            if state.get("attack_index") == int(os.environ.get("S2NE_LEARNING_ATTACK", "3")): break
            state = call("key", key="Right")
        state = call("key", key="Return")
        assert state["modal"] == "skills", state
        for _ in range(15):
            if state["selected_skill"] == skill_id: break
            state = call("key", key="Down")
        assert state["selected_skill"] == skill_id and state["selected_skill_failure"] == "none", {k:v for k,v in state.items() if k!='units'}
        state = call("key", key="Return")
        if state.get("selected_skill_failure") == "world_unresolved": state = call("key", key="Tab")
        if os.environ.get("S2NE_LEARNING_TARGET_ID"):
            victim = next(u for u in state["units"] if u["index"] == int(os.environ["S2NE_LEARNING_TARGET_ID"]))
            state = call("mouse", x=victim["input_x"], y=victim["input_y"], button="move")
            state = call("key", key="Tab")
        if os.environ.get("S2NE_LEARNING_TAB_TARGET"): call("key", key="Tab")
        if skill_id == 94: state = call("key", key="Tab")
        state = call("key", key="Return")
        for _ in range(160):
            state = call("wait", ms=100)
            if state["modal"] == "learning":
                print("LEARNING NOTICE", state["learning"], "locked", state["input_locked"], flush=True)
                call("screenshot")
                state = call("key", key="Return")
            if state["modal"] == "growth": state = call("key", key="Return")
            if state.get("campaign_defeated"): raise AssertionError("legal waiting strategy lost campaign before learning threshold")
            if not state["input_locked"] and state["modal"] != "skills": break
        actor = next(u for u in state["units"] if u["id"] == actor_id)
        assert actor["proficiency"][group] > before["proficiency"][group], "No genuine skill use/proficiency award"
        print("ACTION", action, "turn", state["turn"], "actor", actor, flush=True)
        if actor["learned"][group] & bit:
            print("LEARNED", "from", before["proficiency"][group], "to", actor["proficiency"][group], flush=True)
            save_demo(state)
            print("OUTPUT", folder, flush=True)
            break
        for _ in range(3): state = call("key", key="Escape")
        old_turn = state["turn"]
        state = call("key", key="F10")
        for _ in range(1800):
            state = call("wait", ms=100)
            if state.get("campaign_defeated"): raise AssertionError("legal waiting strategy lost campaign before learning threshold")
            if state["modal"] == "growth": state = call("key", key="Return")
            if state["scene"] == "prologue" or state.get("campaign_dialogue"): state = call("key", key="Return")
            if state["scene"] == "battle" and state["turn"] > old_turn and not state["input_locked"]: break
        assert state["scene"] == "battle" and state["turn"] > old_turn, {k:v for k,v in state.items() if k!='units'}
    else: raise AssertionError("did not cross legal proficiency threshold")
    call("quit"); p.wait(timeout=10)
finally:
    if p.poll() is None: p.terminate(); p.wait(timeout=10)
    err.close(); log.close()
