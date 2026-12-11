"""Compile explicitly mapped S1 chapters to S2NE's runtime stage JSON schema."""

import argparse
import json
import struct
from pathlib import Path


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
    inventory = mapping.get("inventory")
    if inventory is None:
        if source["source_loadout"]["pool"]:
            raise ValueError(f"S1 role {source['source_id']} requires explicit shared-pool handling")
        inventory = [0] * 4
    learned = mapping.get("learned")
    if learned is None:
        learned = translate_spells(source["source_initial_spells"], spells)
    struct.pack_into("<6H", output, 63, *equipment)
    struct.pack_into("<11H", output, 79, *learned)
    if len(inventory) != 4 or any(not 0 <= item <= 65535 for item in inventory):
        raise ValueError("Expected four NE inventory slots")
    return {"record": list(output), "inventory": inventory}


def ordered_events(source, replacements):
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
    return {"id": source["id"], "header": header, "sections": stage_sections(source, mapping, items),
            "units": [unit_record(unit, converted, items, spells) for unit, converted in zip(source["units"], roster)],
            **{key: source[key] for key in ("name", "briefing", "victory", "defeat")},
            **{key: conditions[key] for key in ("victory_conditions", "defeat_conditions")},
            "events": ordered_events(source, mapping["events"])}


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
