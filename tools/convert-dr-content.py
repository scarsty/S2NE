"""Compile exported DR data to standard NE files, without a DR runtime loader.

This diagnostic conversion does not certify campaign or skill compatibility.
The report records remaining semantic gaps; it must not enable a playable menu.
"""
import argparse
import importlib.util
import json
import shutil
from pathlib import Path
import struct


def number(data, offset, size=4):
    if offset < 0 or offset + size > len(data):
        raise ValueError(f"Truncated field at {offset}")
    return int.from_bytes(data[offset:offset + size], "little")


def put(data, offset, value, size=4):
    data[offset:offset + size] = int(value).to_bytes(size, "little", signed=value < 0)


def table(records):
    if len(records) > 65535:
        raise ValueError("Too many directory records")
    directory = bytearray(struct.pack("<H", len(records)))
    payload = bytearray()
    for record in records:
        directory.extend(struct.pack("<II", 2 + len(records) * 8 + len(payload), len(record)))
        payload.extend(record)
    return directory + payload


def text(value):
    if isinstance(value, dict):
        return bytes(value["bytes"]) + b"\0"
    return value.encode("big5") + b"\0"


def script(events):
    records = bytearray(len(events) * 20)
    payload = bytearray()
    for index, event in enumerate(events):
        if "type" not in event:
            raise ValueError(f"Unmapped event {index}: {event['source']}")
        p = index * 20
        records[p] = event["type"]
        put(records, p + 1, event["condition"], 2)
        for offset in (3, 5, 7, 9):
            put(records, p + offset, event.get("raw_operands", {}).get(f"offset_{offset}", 0), 2)
        if "trigger" in event:
            put(records, p + 3, event["trigger"]["turn"], 2)
        if "branch_flag" in event:
            put(records, p + 3, event["branch_flag"], 2)
        records[p + 11] = event["completion_flag"]
        lines = event["lines"]
        directory = bytearray(len(lines) * 23)
        strings = bytearray()
        for i, line in enumerate(lines):
            q = i * 23
            put(directory, q, line["speaker"], 2)
            put(directory, q + 2, line["music_before"], 2)
            put(directory, q + 4, line["music_after"], 2)
            name = text(line["name"])
            if len(name) > 13:
                raise ValueError("Dialogue name exceeds NE field")
            directory[q + 6:q + 6 + len(name)] = name
            encoded = text(line["text"])
            put(directory, q + 19, len(strings), 2)
            put(directory, q + 21, len(encoded), 2)
            strings.extend(encoded)
        put(records, p + 12, 4 + len(records) + len(payload))
        put(records, p + 18, len(lines), 2)
        payload.extend(directory + strings)
    return struct.pack("<HH", len(events), len(records) + len(payload)) + records + payload


def stage_record(stage, class_base=0):
    units = bytearray()
    for unit in stage["units"]:
        source = bytes(unit["source_record"])
        record = bytearray(101)
        record[:16] = source[:16]
        put(record, 16, unit["appearance"] - class_base, 2)
        put(record, 18, unit["level"], 2)
        record[20:45] = source[18:43]
        record[49:53] = source[43:47]
        record[53:55] = source[50:52]
        for i, item in enumerate(unit["runtime_equipment"]):
            put(record, 63 + i * 2, item, 2)
        # Skill bits are preserved for inspection, not asserted semantically equal.
        record[79:101] = source[72:94]
        units.extend(record)
    name, brief = text(stage["name"]), text(stage["briefing"])
    victory, defeat = text(stage["objectives"]["victory"]), text(stage["objectives"]["defeat"])
    conditions = stage["source_victory_conditions"]
    losses = stage["source_defeat_conditions"]
    words = lambda values: b"".join(struct.pack("<h", v) for v in values)
    texts = struct.pack("<7H", len(name), len(brief), len(victory), len(defeat),
                        len(conditions[0]), len(conditions[1]), len(losses))
    texts += name + brief + victory + words(conditions[0]) + words(conditions[1]) + defeat + words(losses)
    data = units + texts + script(stage["events"])
    header = bytearray(30)
    source = bytes(stage["source_header"])
    header[8:18] = source[8:18]
    header[18:21] = source[17:20]
    header[21] = source[20]
    put(header, 4, len(data))
    return header, data


def bundle(palette, source, spans, fnv, kind=2, secondary=None):
    mappings = bytearray()
    sources = [(source, spans), secondary or (source, spans)]
    descriptors = bytearray()
    extents = bytearray()
    payload = bytearray()
    for domain in range(2):
        image, entries = sources[domain]
        for i, (offset, size) in enumerate(entries):
            mappings.extend(struct.pack("<IIQQQ", domain, i + 1, offset, size, fnv(image[offset:offset + size])))
        checksum = fnv(image)
        descriptors.extend(struct.pack("<IIQQQ", domain, 1, domain, len(image), checksum))
        physical = 0
        if domain == 0 or image != source:
            physical = len(payload)
            payload.extend(image)
        extents.extend(struct.pack("<QQQQ", 0, len(image), physical, checksum))
    return struct.pack("<8sIIIIIIQ", b"S2NEPK03", 3, kind, len(palette), 2, len(mappings) // 32, 2, len(payload)) + palette + descriptors + mappings + extents + payload


def unpack_primary(data, domain=0):
    pal_size, mappings, extents = number(data, 16), number(data, 24), number(data, 28)
    descriptor = 40 + pal_size + domain * 32
    count = number(data, descriptor + 4)
    first = number(data, descriptor + 8, 8)
    extent_table = 40 + pal_size + 64 + mappings * 32
    payload = extent_table + extents * 32
    result = bytearray()
    for i in range(first, first + count):
        logical, size, physical, checksum = struct.unpack_from("<QQQQ", data, extent_table + i * 32)
        if logical != len(result):
            raise ValueError("Invalid source extent")
        result.extend(data[payload + physical:payload + physical + size])
    return result


def read_growth(source):
    palette = (source / "SUPER2.PAL").read_bytes()
    binary = (source / "SUPER2.BIN").read_bytes()
    cel_count = number(palette, 768, 2) - 56
    position = 774 + (cel_count + 1) * 8
    offset, size = number(palette, position) - 12, number(palette, position + 4) - 12
    data = binary[offset:offset + size]
    dat = (source / "SUPER2.DAT").read_bytes()
    bin_count = number(palette, 770, 2) - 11
    position = 774 + (cel_count + bin_count + 3) * 8
    kind_offset = number(palette, position) - 11
    count = number(dat, kind_offset + 16, 2)
    if offset < 0 or kind_offset < 0 or count == 0 or len(data) != size or size != 2 + count * (10 * 18 + 50):
        raise ValueError("DR growth table does not match 10 level records plus 50-byte baselines")
    if number(data, 0, 2) != count * 11:
        raise ValueError("DR growth header does not match the class count")
    records = []
    for index in range(count):
        levels = [list(struct.unpack_from("<9h", data, 2 + (index * 10 + level) * 18)) for level in range(10)]
        baseline_at = 2 + count * 10 * 18 + index * 50
        records.append({"source_class": index + 1, "levels": levels,
                        "baseline": list(struct.unpack_from("<9h", data, baseline_at)),
                        "baseline_record": list(data[baseline_at:baseline_at + 50])})
    return {"class_count": count, "level_count": 10, "records": records}


def convert(ne, exported, output, source=None):
    if output.exists():
        raise ValueError("Output must be a new directory; existing content is never overwritten")
    load = lambda name: json.loads((exported / name).read_text(encoding="utf-8"))
    stage = load("stage-1.json")
    classes = load("classes.json")
    class_base = classes["base_class_count"]
    if source is None:
        raise ValueError("Original DR --source is required for growth and promotion conversion")
    growth = read_growth(source)
    palette = bytearray((ne / "SUPERSP.PAL").read_bytes())
    binary = bytearray((ne / "SUPERSP.BIN").read_bytes())
    start = number(palette, 848) - 11
    length = number(palette, 852) - 11
    stages = bytearray(binary[start:start + length])
    header, data = stage_record(stage, class_base)
    put(header, 0, len(stages))
    stages[2:32] = header
    stages.extend(data)
    put(palette, 848, len(binary) + 11)
    put(palette, 852, len(stages) + 11)
    binary.extend(stages)
    # Merge glyphs offline so NE UI text remains available alongside DR dialogue.
    index_at = number(palette, 848 + 10 * 8) - 21
    glyph_at = number(palette, 848 + 12 * 8) - 23
    glyph_size = number(palette, 852 + 12 * 8) - 23
    indices = bytearray(binary[index_at:index_at + 30284])
    glyphs = bytearray(binary[glyph_at:glyph_at + glyph_size])
    dr_indices = (exported / "dialogue-index.bin").read_bytes()
    dr_glyphs = (exported / "dialogue-glyphs.bin").read_bytes()
    if len(indices) != len(dr_indices) or len(glyphs) % 72:
        raise ValueError("Incompatible dialogue font tables")
    for offset in range(0, len(indices), 2):
        old, added = number(indices, offset, 2), number(dr_indices, offset, 2)
        if not old and added:
            start = (added - 1) * 72
            if start + 72 > len(dr_glyphs):
                raise ValueError("Invalid DR dialogue glyph")
            put(indices, offset, len(glyphs) // 72 + 1, 2)
            glyphs.extend(dr_glyphs[start:start + 72])
    for ident, content in ((11, indices), (13, glyphs)):
        bias = 10 + ident
        put(palette, 848 + (ident - 1) * 8, len(binary) + bias)
        put(palette, 852 + (ident - 1) * 8, len(content) + bias)
        binary.extend(content)
    cel = bytearray((ne / "SUPERSP.CEL").read_bytes())
    portraits = (exported / "portraits.bin").read_bytes()
    put(palette, 824, len(cel) + 58)
    put(palette, 828, len(portraits) + 58)
    cel.extend(portraits)
    put(cel, 0, len(cel) - 28)

    kinds = bytearray((ne / "KINDSP.BIN").read_bytes())
    actions = load("actions.json")["records"]
    count = number(kinds, 22, 2)
    if count != classes["base_class_count"]:
        raise ValueError("NE class baseline mismatch")
    records = bytearray()
    action_data = bytearray()
    ranges = []
    for entry in classes["records"]:
        records.extend(bytes(entry["ne_record"]))
        first = len(action_data) // 23
        for action in actions[entry["action_start"]:entry["action_start"] + entry["action_count"]]:
            record = bytes(action["ne_record"])
            if record[0] in (2, 3):
                continue
            # DR's generic physical attack becomes the ordinary NE weapon variants.
            types = range(1, 8) if record[0] in (1, 4) else (record[0],)
            for action_type in types:
                action_data.extend(bytes([action_type]) + record[1:])
        ranges.append((first, len(action_data) // 23 - first))
    put(kinds, 18, len(kinds))
    kinds.extend(records)
    put(kinds, 22, len(ranges), 2)
    put(kinds, 30, len(kinds))
    kinds.extend(b"".join(struct.pack("<HH", *item) for item in ranges) + action_data)
    put(kinds, 4, len(ranges), 2)
    put(kinds, 0, len(kinds))
    for entry in classes["records"]:
        targets = [target - class_base for target in entry["promotion_targets"]]
        if len(targets) > 8 or any(target < 1 or target > len(ranges) for target in targets):
            raise ValueError("Invalid DR promotion branch")
        kinds.extend(bytes(targets) + bytes(8 - len(targets)))
    # NE formulas use the ten-level mean; keep the original table in the report.
    # Zero random amplitude makes the adaptation deterministic, not DR-exact.
    formulas = bytearray(struct.pack("<H", len(ranges)))
    baselines = bytearray()
    item_base = load("items.json")["base_item_count"]
    for row in growth["records"]:
        for attribute in range(9):
            total = sum(level[attribute] for level in row["levels"])
            formulas.extend(struct.pack("<6h", 0, 1, total, 10, 0, 0))
        baseline = bytearray(row["baseline_record"])
        for offset in range(18, 28, 2):
            item = number(baseline, offset, 2)
            if item:
                put(baseline, offset, item + item_base, 2)
        baselines.extend(baseline)
    put(palette, 904, len(binary) + 18)
    put(palette, 908, len(formulas) + len(baselines) + 18)
    binary.extend(formulas + baselines)
    # One content directory contains only DR units; use one ordinary matchup matrix.
    put(kinds, 24, len(kinds))
    put(kinds, 28, classes["matchup"]["category_count"], 2)
    kinds.extend(bytes(classes["matchup"]["ne_record"]))
    items = bytearray((ne / "ITEMSP.BIN").read_bytes())
    item_json = load("items.json")
    item_count = number(items, 0, 2)
    if item_count != item_json["base_item_count"]:
        raise ValueError("NE item baseline mismatch")
    items = items[:2 + item_count * 38]
    for entry in item_json["records"]:
        items.extend(bytes(entry["ne_record"]))
    put(items, 0, item_count + len(item_json["records"]), 2)

    map_pal = (exported / "map-resources.pal").read_bytes()
    map_prg = (exported / "map-resources.prg").read_bytes()
    groups = []
    for i in range(8):
        offset = number(map_pal, 1320 + i * 8) - 10 - i
        size = number(map_pal, 1324 + i * 8) - 10 - i
        if offset + size > len(map_prg):
            raise ValueError("Truncated exported PRG group")
        groups.append(map_prg[offset:offset + size])
    sequence = groups[0]
    total = number(sequence, 0, 2)
    groups[0] = (struct.pack("<H", total - class_base)
                 + sequence[2 + class_base * 8:2 + total * 8]
                 + sequence[2 + total * 8 + class_base * 200:])
    groups.append(groups[6])
    prg = bytearray(28)
    prg[8:16] = b"SuperSp_"
    spans = []
    for i, group in enumerate(groups):
        spans.append((len(prg), len(group)))
        put(palette, 1320 + i * 8, len(prg) + 10 + i)
        put(palette, 1324 + i * 8, len(group) + 10 + i)
        prg.extend(group)
    put(prg, 0, len(prg) - 28)
    dat = bytearray((ne / "SUPERSP.DAT").read_bytes())
    if dat[:8] != b"S2NEPK03" or number(dat, 16) != len(palette):
        raise ValueError("Expected standard NE v3 DAT bundle")
    directory = 808
    directories = []
    for group, bias in enumerate((56, 11, 8, 10, 20)):
        count_in_group = number(palette, 768 + group * 4) - bias
        if group in (2, 4):
            directories.append((directory, bias, count_in_group))
        directory += count_in_group * 8
    terrain = load("terrain.json")
    movement = bytearray(struct.pack("<HHH", terrain["stride"], terrain["ground_columns"], terrain["object_columns"]))
    for entry in terrain["records"]:
        movement.extend(bytes(entry["ne_record"]))
    movement.extend((exported / "terrain-names.bin").read_bytes())
    dat_images = []
    for domain, (directory, bias, entries) in enumerate(directories):
        original = unpack_primary(dat, domain)
        dat_source = bytearray(original[:28])
        dat_spans = []
        for i in range(entries):
            offset = number(palette, directory + i * 8) - bias - i
            size = number(palette, directory + i * 8 + 4) - bias - i
            entry = movement if i == 5 else original[offset:offset + size]
            dat_spans.append((len(dat_source), len(entry)))
            dat_source.extend(entry)
        put(dat_source, 0, len(dat_source) - 28)
        for i, (offset, size) in enumerate(dat_spans):
            put(palette, directory + i * 8, offset + bias + i)
            put(palette, directory + i * 8 + 4, size + bias + i)
        dat_images.append((dat_source, dat_spans))
    spec = importlib.util.spec_from_file_location("pack_resources", Path(__file__).with_name("pack_resources.py"))
    packer = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(packer)
    packed = bundle(palette, prg, spans, packer.fnv)
    dat = bundle(palette, *dat_images[0], packer.fnv, kind=1, secondary=dat_images[1])
    outputs = {"SUPERSP.BIN": binary, "SUPERSP.PAL": palette, "KINDSP.BIN": kinds,
               "ITEMSP.BIN": items, "SUPERSP.PRG": packed, "SUPERSP.DAT": dat, "SUPERSP.CEL": cel}
    report = {"stage": 1, "units": len(stage["units"]), "events": len(stage["events"]),
              "runtime_ready": False, "format": "NE standard binary",
              "blockers": ["Skill bits require semantic conversion",
                           "DR victory/defeat and next-stage semantics are not certified",
                           "Map tiles and unit sprites still include DR images",
                           "Opening and full campaign resources are not yet assembled"]}
    if growth:
        report["growth_source"] = {"classes": growth["class_count"], "levels": 10,
                                   "layout": "10 x 18-byte level increments, then 50-byte baseline per class",
                                   "converted_to_ne_formula": True,
                                   "policy": "NE deterministic formula: rounded ten-level mean per attribute; not DR-exact"}
    output.mkdir(parents=True)
    inventory_output = output / "inventory"
    inventory_output.mkdir()
    (inventory_output / "stage-1.json").write_text(json.dumps([unit["runtime_inventory"] for unit in stage["units"]]) + "\n", encoding="utf-8")
    for name, content in outputs.items():
        (output / name).write_bytes(content)
    portrait_output = output / "texture" / "portraits"
    portrait_output.mkdir(parents=True)
    for png in (exported / "portraits").glob("*.png"):
        shutil.copyfile(png, portrait_output / png.name)
    (output / "conversion-report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    (output / "content.json").write_text(json.dumps({"entry_stage": 1, "name": "DR", "scope": "first-battle playtest"}) + "\n", encoding="utf-8")
    if growth:
        (output / "growth-source.json").write_text(json.dumps(growth, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ne", required=True, type=Path)
    parser.add_argument("--exported", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--source", type=Path, help="Original DR files for checked growth extraction")
    args = parser.parse_args()
    convert(args.ne.resolve(), args.exported.resolve(), args.output.resolve(), args.source.resolve() if args.source else None)
