"""Export the deployed DR stage table as editable NE-format JSON."""

import argparse
import json
import struct
from pathlib import Path


def text(data):
    try:
        decoded = data.decode("cp950")
        if decoded.encode("cp950") == data:
            return decoded
    except UnicodeError:
        pass
    return {"encoding": "big5", "bytes": list(data)}


def stage_definition(ident, header, data):
    units_at, = struct.unpack_from("<I", header, 26)
    section_count = header[25]
    cursor = section_count * 4
    sections = []
    for kind, count in struct.iter_unpack("<HH", data[:cursor]):
        values = struct.unpack_from(f"<{count}h", data, cursor)
        sections.append({"type": kind, "values": values})
        cursor += count * 2
    if cursor != units_at:
        raise ValueError(f"Stage {ident}: unexpected section layout")
    units = [list(data[p:p + 101]) for p in range(units_at, units_at + header[8] * 101, 101)]
    cursor += len(units) * 101
    lengths = struct.unpack_from("<7H", data, cursor)
    cursor += 14

    def take(count):
        nonlocal cursor
        cursor += count
        return data[cursor - count:cursor]

    name, briefing, victory = (text(take(length)) for length in lengths[:3])
    victory_conditions = [struct.unpack(f"<{n}h", take(n * 2)) for n in lengths[4:6]]
    defeat = text(take(lengths[3]))
    defeat_conditions = struct.unpack(f"<{lengths[6]}h", take(lengths[6] * 2))
    event_count, event_size = struct.unpack_from("<HH", data, cursor)
    if cursor + 4 + event_size != len(data):
        raise ValueError(f"Stage {ident}: unexpected script size")
    payload = cursor + 4 + 20 * event_count
    events = []
    for index in range(event_count):
        at = cursor + 4 + 20 * index
        condition, *operands = struct.unpack_from("<5H", data, at + 1)
        offset, reserved, lines = struct.unpack_from("<IHH", data, at + 12)
        start = cursor + offset
        if start != payload:
            raise ValueError(f"Stage {ident}, event {index}: unexpected dialogue offset")
        payload += lines * 23
        strings = payload
        dialogue = []
        for line in range(lines):
            p = start + line * 23
            speaker, before, after = struct.unpack_from("<3h", data, p)
            pos, size = struct.unpack_from("<HH", data, p + 19)
            name_field = data[p + 6:p + 19]
            line_text = data[strings + pos:strings + pos + size]
            if strings + pos != payload or not line_text.endswith(b"\0"):
                raise ValueError(f"Stage {ident}, event {index}: unexpected dialogue layout")
            payload += size
            dialogue.append({"speaker": speaker, "music_before": before, "music_after": after,
                             "name": text(name_field.rstrip(b"\0")), "text": text(line_text[:-1])})
        events.append({"type": data[at], "condition": condition, "operands": operands,
                       "completion_flag": data[at + 11], "reserved": reserved, "lines": dialogue})
    if payload != len(data):
        raise ValueError(f"Stage {ident}: unexpected trailing event data")
    return {"id": ident, "header": {"map": header[9], "music": header[10], "next_stage": header[12],
            "alternate_stage": header[16], "mode": header[21], "flags": list(header[18:21]),
            "reserved": [header[i] for i in (11, 13, 14, 15, 17, 22, 23, 24)]},
            "sections": sections, "units": units, "name": name, "briefing": briefing,
            "victory": victory, "victory_conditions": victory_conditions,
            "defeat": defeat, "defeat_conditions": defeat_conditions, "events": events}


def stage_input_directory(root):
    canonical = root / "stage"
    return canonical if canonical.is_dir() else root / "stages"


def export_stages(root, ids, inventories):
    binary = (root / "SUPERSP.BIN").read_bytes()
    palette = (root / "SUPERSP.PAL").read_bytes()
    table = struct.unpack_from("<I", palette, 848)[0] - 11
    stages = []
    for ident in ids:
        pos = table + 2 + (ident - 1) * 30
        offset, size = struct.unpack_from("<II", binary, pos)
        start = table + offset
        stage = stage_definition(ident, binary[pos:pos + 30], binary[start:start + size])
        inventory = inventories[ident]
        if len(inventory) != len(stage["units"]) or any(len(slots) != 4 for slots in inventory):
            raise ValueError(f"Stage {ident}: inventory does not match the roster")
        stage["units"] = [{"record": record, "inventory": slots} for record, slots in zip(stage["units"], inventory)]
        stages.append(stage)
    output = root / "stage"
    output.mkdir(exist_ok=True)
    for stage in stages:
        with (output / f"stage-{stage['id']}.json").open("w", encoding="utf-8", newline="\n") as stream:
            stream.write(json.dumps(stage, ensure_ascii=False, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    root = parser.parse_args().root
    manifest = json.loads((root / "content.json").read_text(encoding="utf-8"))
    if manifest["name"] != "DR":
        parser.error("expected a converted DR content directory")
    ids = manifest["available_stages"]
    inventories = {}
    stage_directory = stage_input_directory(root)
    for ident in ids:
        stage = json.loads((stage_directory / f"stage-{ident}.json").read_text(encoding="utf-8"))
        inventories[ident] = [unit["inventory"] for unit in stage["units"]]
    export_stages(root, ids, inventories)
