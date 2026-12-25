"""Compile S1 chapters to S2NE runtime stage JSON.

The CLI requires explicit mappings. The campaign assembler can use
compile_campaign(export, stage_rosters, item_ids) for a connectivity-only build;
its second return value audits known semantics the host cannot reproduce.
"""

import argparse
import json
import struct
from pathlib import Path


S1_TO_BATTLE_DIRECTION = (2, 0, 3, 1)


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def integer(value, low, high):
    if type(value) is not int or not low <= value <= high:
        raise ValueError(f"Expected integer in {low}..{high}, got {value!r}")
    return value


def byte(value):
    return integer(value, 0, 255)


def translate_item(item, items):
    if not item:
        return 0
    if str(item) not in items:
        raise ValueError(f"Missing valid NE item mapping for S1 item {item}")
    return integer(items[str(item)], 1, 32767)


def stage_sections(source, mapping, items):
    if "sections" in mapping:
        return mapping["sections"]
    sections = []
    for section in source["sections"]:
        kind, values = section["source_type"], section["values"]
        if kind == 4 and all(item > 0 for item in values):
            values = [translate_item(item, items) for item in values]
        elif kind == 1 and source.get("id") in (2, 48):
            expected = {2: [4, 5, 6], 48: [7]}[source["id"]]
            if values != expected:
                raise ValueError(f"Unexpected S1 stage {source['id']} recruitment roles")
            values = [mapping["units"][i]["role"] for i, unit in enumerate(source["units"]) if unit["source_id"] in values]
            if values != expected:
                raise ValueError(f"Missing S1 stage {source['id']} recruitment roles")
        elif kind != 3 or len(values) != 1 or values[0] < 0:
            raise ValueError(f"Missing NE section mapping for S1 section type {kind}")
        sections.append({"type": kind, "values": values})
    return sections


def translate_spells(source_spells, spells):
    masks = [0] * 11
    for spell in source_spells:
        if str(spell) not in spells:
            raise ValueError(f"Missing NE spell mapping for S1 spell {spell}")
        group, bit = spells[str(spell)]
        masks[integer(group, 1, 11) - 1] |= 1 << (integer(bit, 1, 16) - 1)
    return masks


def unit_record(source, mapping, items, spells):
    raw = bytes(source["source_record"])
    output = bytearray(101)
    role = mapping.get("role", source["source_id"])
    appearance = mapping["class"]
    if not 0 <= role <= 32767 or not 1 <= appearance <= 65535:
        raise ValueError("Invalid NE role or appearance")
    struct.pack_into("<H", output, 0, role)
    output[2:14] = raw[2:14].split(b"\0")[0].ljust(12, b"\0")
    allegiance = byte(mapping["allegiance"])
    if allegiance > 15:
        raise ValueError("NE allegiance must fit in the low nibble")
    output[15] = allegiance
    struct.pack_into("<HH", output, 16, appearance, source["level"])
    struct.pack_into("<3b", output, 20, *mapping["roles"])
    struct.pack_into("<2h", output, 23, source["x"], source["y"])
    stats = (source["source_base_stats"] or {}) | mapping.get("stats", {})
    struct.pack_into("<9h", output, 27, *(stats[k] for k in (
        "hp", "mp", "st", "sp", "reaction", "attack", "defense", "fencing", "tactics")))
    struct.pack_into("<HbBbb", output, 47, mapping["action_points"], mapping["behavior"],
                     mapping["pose"], source["first_turn"], source["last_turn"])
    struct.pack_into("<H", output, 53, mapping["kill_xp"])
    equipment = mapping.get("equipment")
    if equipment is None:
        equipment = [translate_item(item, items) for item in source["source_loadout"]["equipment"]]
    if any(mapping.get("inventory", ())):
        raise ValueError("S1 units do not have individual carried item slots")
    drops = [translate_item(item, items) for item in struct.unpack_from("<4H", raw, 0x4D)]
    learned = mapping.get("learned")
    if learned is None:
        learned = translate_spells(source["source_initial_spells"], spells)
    struct.pack_into("<6H", output, 63, *equipment)
    struct.pack_into("<11H", output, 79, *learned)
    return {"record": list(output), "inventory": [0] * 4, "s1_drops": drops}


def first_battle_postbattle_event(source, event):
    if source.get("id") != 1 or event["source_type"] != 7 or event["source_flag"] != 0:
        return None
    required, second, third = event["source_operands"]
    if second or third or not 1 <= required <= 20 or not event["lines"]:
        return None
    # S2NE's S1-only opcode is checked after the victory dialogue completes.
    return {"type": 240, "condition": 0, "operands": [required, 0, 0, 0],
            "completion_flag": 0, "reserved": 0, "lines": event["lines"]}


def prestrike_event(event, roles):
    if event["source_type"] != 5 or event["source_flag"] != 0:
        return None
    unused, defender, attacker = event["source_operands"]
    if unused or not defender or not attacker or not event["lines"]:
        return None
    return {"type": 241, "condition": 0,
            "operands": [roles.get(defender, defender), roles.get(attacker, attacker), 0, 0],
            "completion_flag": 0, "reserved": 0, "lines": event["lines"]}


def death_event(event, roles):
    mode, victim, extra = event["source_operands"]
    if event["source_type"] != 4 or mode not in (1, 2) or extra or victim not in roles or not event["lines"]:
        return None
    return {"type": 3, "condition": 7 if mode == 1 else 2, "operands": [roles[victim], 0, 0, 0],
            "completion_flag": integer(event["source_flag"], 0, 20), "reserved": 0, "lines": event["lines"]}


def ordered_events(source, replacements, roles=None):
    roles = roles or {}
    candidates = {event["source_index"]: event for event in source["ne_candidate"]["events"]}
    shadowed = set(source["ne_candidate"].get("shadowed_events", []))
    result = []
    if set(replacements) - {str(index) for index in range(len(source["events"]))}:
        raise ValueError("NE event mapping refers to an unknown source index")
    for index, _ in enumerate(source["events"]):
        replacement = replacements.get(str(index))
        if str(index) not in replacements:
            if index in shadowed:
                continue
            if index in candidates:
                replacement = [candidates[index]]
            else:
                event = source["events"][index]
                converted = death_event(event, roles)
                if not converted and source.get("id") == 1:
                    converted = first_battle_postbattle_event(source, event) or prestrike_event(event, roles)
                if converted:
                    replacement = [converted]
        if not isinstance(replacement, list) or not replacement:
            raise ValueError(f"Missing NE event mapping at index {index}")
        for record in replacement:
            converted = {key: record[key] for key in (
                "type", "condition", "operands", "completion_flag", "reserved", "lines")}
            byte(converted["type"])
            integer(converted["completion_flag"], 0, 80)
            for key in ("condition", "reserved"):
                integer(converted[key], 0, 65535)
            if len(converted["operands"]) != 4:
                raise ValueError(f"Expected four event operands at source index {index}")
            for value in converted["operands"]:
                integer(value, 0, 65535)
            result.append(converted)
    return result


def compile_stage(source, mapping):
    roster = mapping["units"]
    items = mapping.get("items", {})
    spells = mapping.get("spells", {})
    if len(roster) != len(source["units"]):
        raise ValueError("NE mappings must cover the entire source roster")
    header = mapping["header"]
    for key in ("map", "music", "next_stage", "alternate_stage", "mode"):
        byte(header[key])
    for key, size in (("flags", 3), ("reserved", 8)):
        if len(header[key]) != size:
            raise ValueError(f"Invalid NE header {key}")
        for value in header[key]:
            byte(value)
    overrides = mapping.get("conditions", {})
    conditions = source["ne_candidate"] | overrides
    for key, codes in source["ne_candidate"]["unmapped_conditions"].items():
        if codes and f"{key}_conditions" not in overrides:
            raise ValueError(f"Missing NE {key} condition mapping: {codes}")
    roles = {unit["source_id"]: converted["role"] for unit, converted in zip(source["units"], roster)
             if unit["source_id"] and "role" in converted}
    sections = stage_sections(source, mapping, items)
    pools = []
    enemy = False
    for unit, converted in zip(source["units"], roster):
        enemy |= converted["behavior"] in (2, 3, 8)
        for item in unit.get("source_loadout", {}).get("pool", []):
            pools.extend((int(enemy), translate_item(item, items)))
    if pools:
        if source["id"] != 1:
            raise ValueError("S1 shared-pool reinforcement timing not yet mapped outside stage 1")
        sections = [*sections, {"type": 256, "values": pools}]
    return {"id": source["id"], "header": header, "sections": sections,
            "units": [unit_record(unit, converted, items, spells) for unit, converted in zip(source["units"], roster)],
            **{key: source[key] for key in ("name", "briefing", "victory", "defeat")},
            **{key: conditions[key] for key in ("victory_conditions", "defeat_conditions")},
            "events": ordered_events(source, mapping["events"], roles)}


# DOS 5F286 enters the story handler at chapter 47; 52 ends with no next chapter.
CAMPAIGN_STAGE_IDS = range(1, 53)
PREVIEW_STAGE_IDS = (1, 2, 3, 48)


def dialogue_record(kind, lines, *, condition=0, operand=0, completion=0):
    return {"type": kind, "condition": condition, "operands": [operand, 0, 0, 0],
            "completion_flag": completion, "reserved": 0, "lines": lines}


def finale_choice(events):
    # DOS 5EFB7 asks 81DA0 after flag 16, setting flag 17 on Yes or 18 on No.
    expected = [(1, 16, [1, 0, 0]), (7, 0, [17, 0, 0]), (7, 0, [18, 0, 0])]
    if [(e["source_type"], e["source_flag"], e["source_operands"]) for e in events] != expected or not all(
            e["lines"] for e in events):
        raise ValueError("Unexpected S1 finale dialogue signatures")
    prompt = {"speaker": 0, "music_before": 0, "music_after": 0, "name": ""}
    return {
        "0": [dialogue_record(1, events[0]["lines"], operand=1, completion=16),
              dialogue_record(5, [prompt | {"text": text} for text in ("決定留下?", "是", "否")], operand=16)],
        "1": [dialogue_record(5, events[1]["lines"], condition=1, operand=16, completion=17)],
        "2": [dialogue_record(5, events[2]["lines"], condition=2, operand=16, completion=18)],
    }


def campaign_events(source, roles, report):
    if source["id"] == 52:
        return finale_choice(source["events"])
    events = {}
    candidates = {e["source_index"] for e in source["ne_candidate"]["events"]}
    shadowed = set(source["ne_candidate"].get("shadowed_events", []))
    # Only these gates have a preceding mapped event which sets their flag.
    dialogue_gates = {1: {10}, 10: {9}, 14: {8, 9}, 18: {10}, 22: {9}, 23: {15}, 26: {9}, 30: {9}}
    for i, e in enumerate(source["events"]):
        if i in candidates:
            continue
        kind, flag = e["source_type"], e["source_flag"]
        a, b, c = e["source_operands"]
        lines = e["lines"]
        converted = None
        if i in shadowed:
            report("shadowed_event", index=i, source=e)
            continue
        if kind == 2:
            # DOS 3D0F7 never reads the operands of the first type-2 record.
            if lines:
                converted = dialogue_record(2, lines, completion=flag if 1 <= flag <= 20 else 0)
            else:
                report("empty_victory_event", index=i, source=e)
        elif kind == 1 and a > 0 and b == c == 0 and 1 <= flag <= 20 and lines:
            converted = dialogue_record(1, lines, operand=a, completion=flag)
            report("turn_flag_set_after_dialogue", index=i, source=e)
        elif kind == 4:
            converted = death_event(e, roles)
        elif kind == 5:
            if b in roles and c in roles:
                converted = prestrike_event(e, roles)
                if converted and source["id"] != 1:
                    report("prestrike_presentation_only", index=i, source=e)
        elif kind == 7 and a in dialogue_gates.get(source["id"], ()) and b == c == flag == 0 and lines:
            converted = first_battle_postbattle_event(source, e) or dialogue_record(9, lines, operand=a)
            if source["id"] != 1:
                report("flag_dialogue_without_dos_side_effects", index=i, source=e)
        if converted:
            events[str(i)] = [converted]
        else:
            if kind != 2 or lines:
                report("unmapped_event", index=i, source=e)
            # Explicit inert record: binary writer accepts zero, and runtime ignores it.
            events[str(i)] = [dialogue_record(0, [])]
    return events


def campaign_sections(source, roles, items, report):
    sections = []
    for i, section in enumerate(source["sections"]):
        kind, values = section["source_type"], section["values"]
        if kind == 1:
            # DOS 1AC9B searches the live party, which includes prior chapters' roles.
            for role in values:
                integer(role, 1, 20)
            values = [roles.get(role, role) for role in values]
        elif kind == 2:
            # DOS 1AD23 marks a role unavailable. NE's reward settlement rejects type 2.
            report("unmapped_departure_section", index=i, source=section)
            continue
        elif kind == 4 and all(item > 0 for item in values):
            values = [translate_item(item, items) for item in values]
        elif kind != 3 or len(values) != 1 or not 0 <= values[0] <= 32767:
            raise ValueError(f"Unexpected S1 section: {section}")
        sections.append({"type": kind, "values": values})
    return sections


def campaign_conditions(source, report):
    wins, losses = source["source_victory_conditions"], source["source_defeat_conditions"]
    if any(value not in (0, 21) for value in wins):
        # 5EAD9 ANDs all win conditions. Dropping a treasure check would permit early victory.
        report("automatic_victory_disabled", source=wins)
        victory = []
    else:
        victory = [33 if value == 21 else value for value in wins]
    defeat = []
    for value in losses:
        if 1 <= value <= 20:
            defeat.append(value)
        elif 21 <= value <= 90:
            defeat.append(value + 80)
        else:
            report("unmapped_defeat_condition", source=value)
    return {"victory_conditions": [victory, []], "defeat_conditions": defeat}


def compile_campaign_stage(source, stage_roster, item_ids, character_mapping=None):
    """Compile one stage for route testing and return (runtime JSON, limitations)."""
    ident = integer(source["id"], CAMPAIGN_STAGE_IDS.start, CAMPAIGN_STAGE_IDS.stop - 1)
    limitations = []

    def report(kind, **fields):
        limitations.append({"kind": kind, **fields})

    items = {str(i): i for i in item_ids}
    roster = []
    # DOS 1118B: 2/3 form the enemy group, and 3 selects the key enemy;
    # 0 is player controlled, 4 has the unavailable flag. See audit for approximations.
    behaviors = {0: 0, 1: 1, 2: 2, 3: 3, 4: 4, 5: 1, 6: 1, 7: 0}
    roles = {}
    for i, (unit, row) in enumerate(zip(source["units"], stage_roster, strict=True)):
        role, behavior = unit["source_id"], unit["source_behavior"]
        if (role, unit["source_class"]) != (row["source_role"], row["source_class"]):
            raise ValueError(f"S1 stage {ident} roster slot {i} differs from the class table audit")
        if role:
            roles[role] = role
        if behavior not in behaviors:
            raise ValueError(f"Unsupported S1 behavior {behavior} in stage {ident}")
        if behavior in (5, 6, 7) or unit["source_record"][0x3C]:
            report("unmapped_unit_state", index=i, role=role, source_behavior=behavior,
                   source_activation=unit["source_record"][0x3C])
        if unit["source_initial_spells"]:
            report("unmapped_initial_spells", index=i, role=role, source=unit["source_initial_spells"])
        if behavior in (1, 2, 3) or unit["source_ai"] != [1, 0]:
            report("unmapped_unit_ai", index=i, role=role, source=unit["source_ai"])
        runtime_behavior = behaviors[behavior]
        if ident in PREVIEW_STAGE_IDS and behavior == 4:
            runtime_behavior = 1
        runtime_class = row["class"]
        roster.append({"role": role, "class": runtime_class, "allegiance": 0,
                       "roles": [-1, -1, -1], "behavior": runtime_behavior,
                           "pose": S1_TO_BATTLE_DIRECTION[integer(unit["source_facing"], 0, 3)], "action_points": row["movement"],
                       "kill_xp": row["source_kill_xp"], "stats": {"st": 0}, "learned": [0] * 11})
    head = source["source_header"]
    header = {"map": head["map"], "music": head["music"],
              "next_stage": integer(head["next_stage"], 0, 52), "alternate_stage": integer(head["side_stage"], 0, 52),
              "mode": 3 if ident >= 47 else 0, "flags": [0] * 3, "reserved": [0] * 8}
    if ident == 25:
        report("unmapped_timeout_side_effect", source=46)
    if ident == 23:
        report("unmapped_victory_film", source_dat_entry=24)
    if ident == 35:
        report("unmapped_pre_finale_film", source_dat_entry=25, next_stage=head["next_stage"])
    sections = campaign_sections(source, roles, items, report)
    events = campaign_events(source, roles, report)
    if ident not in (*PREVIEW_STAGE_IDS, 52):
        # Keep DOS private flags away from NE combat-modifier and outcome flags.
        # Flags 21..40 are cleared on stage transitions just like DOS flags 1..20.
        for records in events.values():
            for record in records:
                if record["completion_flag"]:
                    record["completion_flag"] += 20
                if record["type"] == 9:
                    record["operands"][0] += 20
        for e in source["ne_candidate"]["events"]:
            if e["completion_flag"]:
                events[str(e["source_index"])] = [e | {"completion_flag": e["completion_flag"] + 20}]
    stage = compile_stage(source, {"header": header, "units": roster, "items": items,
                                   "conditions": campaign_conditions(source, report),
                                   "sections": sections, "events": events})
    return stage, limitations


def treasure_tables(data, item_ids):
    shops, treasures = struct.unpack_from("<HH", data)
    directory_end = 4 + (shops + treasures) * 8
    if directory_end > len(data):
        raise ValueError("Truncated S1 SHOP.BIN directory")
    stages = {}
    items = {str(item): target for item, target in item_ids.items()}
    for index in range(shops, shops + treasures):
        offset, stage, count = struct.unpack_from("<IHH", data, 4 + index * 8)
        if not 1 <= stage <= 52 or count > 15 or not directory_end <= offset <= len(data) - count:
            raise ValueError("Invalid S1 SHOP.BIN treasure row")
        if stage not in stages:  # DOS 57168 stops at the first matching row.
            stages[stage] = [translate_item(item, items) for item in data[offset:offset + count]]
    return stages


def compile_campaign(export, stage_rosters, item_ids, treasures=None, character_mapping=None):
    """Compile and validate the complete original route graph before it is published locally."""
    stages, limitations = {}, {}
    for ident in CAMPAIGN_STAGE_IDS:
        source = read_json(export / "source-stages" / f"stage-{ident}.json")
        if source["id"] != ident:
            raise ValueError(f"Unexpected stage ID {source['id']} in stage-{ident}.json")
        try:
            stages[ident], limitations[ident] = compile_campaign_stage(
                source, stage_rosters[ident], item_ids, character_mapping)
            if row := (treasures or {}).get(ident):
                if stages[ident]["header"]["mode"] != 0:
                    raise ValueError("Treasure table assigned to a story chapter")
                stages[ident]["sections"].append({"type": 5, "values": [item for item in row for _ in range(4)]})
        except (KeyError, ValueError, struct.error) as error:
            raise ValueError(f"S1 stage {ident}: {error}") from error
    validate_campaign_routes(stages)
    return stages, limitations


def validate_campaign_routes(stages):
    visited, pending = set(), [1]
    while pending:
        ident = pending.pop()
        if ident and ident not in visited:
            visited.add(ident)
            header = stages[ident]["header"]
            pending.extend((header["next_stage"], header["alternate_stage"]))
    if missing := stages.keys() - visited:
        raise ValueError(f"S1 stage route graph cannot reach {sorted(missing)} from stage 1")
    terminating = {52}
    if stages[52]["header"]["next_stage"] or stages[52]["header"]["alternate_stage"]:
        raise ValueError("S1 finale must have no continuation")
    for start in stages:
        path = set()
        ident = start
        while ident not in terminating:
            if not ident or ident in path:
                raise ValueError(f"S1 stage {start} cannot reach the finale via its primary route")
            path.add(ident)
            ident = stages[ident]["header"]["next_stage"]
        terminating.update(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("export", type=Path, help="S1 export directory")
    parser.add_argument("mappings", type=Path, help="JSON object keyed by S1 stage ID")
    parser.add_argument("output", type=Path, help="new directory for complete NE stage JSON")
    args = parser.parse_args()
    stages = []
    mappings = read_json(args.mappings)
    if not mappings:
        parser.error("no S1 stage mappings supplied")
    for ident, mapping in mappings.items():
        if not ident.isascii() or not ident.isdecimal() or not 1 <= int(ident) <= 52 or ident != str(int(ident)):
            parser.error(f"invalid S1 stage ID: {ident!r}")
        try:
            stages.append(compile_stage(read_json(args.export / "source-stages" / f"stage-{ident}.json"), mapping))
        except (KeyError, ValueError, struct.error) as error:
            parser.error(f"stage {ident}: {error}")
    args.output.mkdir()
    for stage in stages:
        (args.output / f"stage-{stage['id']}.json").write_text(
            json.dumps(stage, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
