"""Extract S1 chapters and convert its map groups for the NE import pipeline."""

import argparse
import hashlib
import json
import struct
from collections import Counter
from pathlib import Path

from dr_stage_json import text


TILE_FILES = ("GROUND.CEL", "TREE.CEL", "LARGE.CEL")
SECTOR = 2048
SPELL_GROUP_SIZES = (7, 7, 7, 7, 7, 7, 7, 9, 6)


class Reader:
    def __init__(self, data, label):
        self.data = data
        self.label = label
        self.pos = 0

    def take(self, count):
        end = self.pos + count
        if count < 0 or not 0 <= self.pos <= end <= len(self.data):
            raise ValueError(f"{self.label}: invalid extent {self.pos}+{count}")
        result = self.data[self.pos:end]
        self.pos = end
        return result

    def read(self, fmt):
        layout = struct.Struct("<" + fmt)
        return layout.unpack(self.take(layout.size))

    def done(self):
        if self.pos != len(self.data):
            raise ValueError(f"{self.label}: unexpected bytes at {self.pos}")


def table(data, fmt, label):
    reader = Reader(data, label)
    count, = reader.read("H")
    spans = [reader.read(fmt) for _ in range(count)]
    for offset, size in spans:
        if offset != reader.pos or not size:
            raise ValueError(f"{label}: non-contiguous entry at {offset}+{size}")
        yield reader.take(size)
    reader.done()


def read_at(stream, offset, size):
    stream.seek(offset)
    data = stream.read(size)
    if len(data) != size:
        raise ValueError(f"Truncated disc extent at {offset}+{size}")
    return data


def dat_extent(stream):
    pvd = read_at(stream, 16 * SECTOR, SECTOR)
    if pvd[:7] != b"\x01CD001\x01" or struct.unpack_from("<H", pvd, 128)[0] != SECTOR:
        raise ValueError("Expected a 2048-byte-sector ISO 9660 primary volume")
    sector, size = struct.unpack_from("<I4xI", pvd, 158)
    for name in (b"SUPER", b"DAT", b"SUPER.DAT"):
        directory = Reader(read_at(stream, sector * SECTOR, size), name.decode())
        while directory.pos < size:
            length = directory.data[directory.pos]
            if not length:
                directory.pos += SECTOR - directory.pos % SECTOR
                continue
            record = directory.take(length)
            if len(record) < 34 or 33 + record[32] > len(record):
                raise ValueError("Invalid ISO directory record")
            if record[33:33 + record[32]].split(b";")[0].upper() == name:
                if record[25] & 0x80 or record[1] or record[26] or record[27]:
                    raise ValueError("Unsupported ISO file extent")
                sector, size = struct.unpack_from("<I4xI", record, 2)
                break
        else:
            raise ValueError(f"Missing ISO entry {name.decode()}")
    return sector * SECTOR, size


def dat_entries(root, ids):
    extracted = root / "DAT" / "SUPER.DAT"
    with (extracted if extracted.is_file() else root / "CD" / "Track01.iso").open("rb") as stream:
        if extracted.is_file():
            base, length = 0, stream.seek(0, 2)
        else:
            base, length = dat_extent(stream)
        count, = struct.unpack("<H", read_at(stream, base, 2))
        if any(not 1 <= ident <= count for ident in ids) or 2 + count * 8 > length:
            raise ValueError("Invalid S1 DAT directory")
        for ident in ids:
            offset, size = struct.unpack("<II", read_at(stream, base + 2 + (ident - 1) * 8, 8))
            if offset < 2 + count * 8 or offset + size > length:
                raise ValueError(f"Invalid S1 DAT extent for entry {ident}")
            yield read_at(stream, base + offset, size)


def source_unit(record):
    ident, = struct.unpack_from("<H", record)
    packed, ai_a, ai_b, x, y = struct.unpack_from("<Hbbhh", record, 0x0E)
    behavior, facing, first, last = struct.unpack_from("<4b", record, 0x38)
    appearance, level = divmod(packed - 1, 10) if packed else (0, 9)
    return {"source_id": ident, "name": text(record[2:14].split(b"\0")[0]),
            "source_class": appearance + 1, "level": level + 1, "x": x, "y": y,
            "source_behavior": behavior, "source_facing": facing, "first_turn": first, "last_turn": last,
            "source_ai": [ai_a, ai_b], "source_items": struct.unpack_from("<6H", record, 0x41),
            "source_record": list(record)}


def stage_list(data, map_count):
    source = Reader(data, "STAGE.BIN")
    count, = source.read("H")
    headers = [source.read("II6HI") for _ in range(count)]
    for i, entry in enumerate(headers):
        ident = i + 1
        start, roster_size, unit_count, map_id, music, next_stage, side_stage, section_count, section_at = entry
        end = headers[ident][0] if ident < count else len(data)
        if (start != source.pos or roster_size != unit_count * 85 or not 1 <= map_id <= map_count
                or next_stage > count or side_stage > count or (not section_count and section_at)):
            raise ValueError(f"Invalid S1 stage header: {ident}")
        stage = Reader(source.take(end - start), f"stage {ident}")
        units = [source_unit(stage.take(85)) for _ in range(unit_count)]
        names, descriptions, wins, losses, win_count, loss_count = stage.read("6H")
        name, briefing, victory = [text(stage.take(size).split(b"\0")[0]) for size in (names, descriptions, wins)]
        victory_conditions = stage.read(f"{win_count}h")
        defeat = text(stage.take(losses).split(b"\0")[0])
        defeat_conditions = stage.read(f"{loss_count}h")
        event_count, event_size = stage.read("HH")
        event_end = start + stage.pos + event_size
        if event_end != (section_at if section_count else end):
            raise ValueError(f"{stage.label}: inconsistent event extent")
        events = []
        directory = [stage.read("BB3hI2H") for _ in range(event_count)]
        for kind, flag, arg1, arg2, arg3, offset, size, line_count in directory:
            if offset != start + stage.pos or offset + size > event_end:
                raise ValueError(f"{stage.label}: invalid event payload")
            lines = []
            event = Reader(stage.take(size), f"{stage.label} event {len(events) + 1}")
            line_headers = [event.read("3h12s2H") for _ in range(line_count)]
            strings = event.pos
            for speaker, music_before, music_after, line_name, relative, length in line_headers:
                if relative != event.pos - strings or not length:
                    raise ValueError(f"{event.label}: invalid dialogue reference")
                line = event.take(length)
                if not line.endswith(b"\0"):
                    raise ValueError(f"{event.label}: unterminated dialogue")
                lines.append({"speaker": speaker, "music_before": music_before, "music_after": music_after,
                              "name": text(line_name.split(b"\0")[0]), "text": text(line[:-1])})
            event.done()
            event_record = {"source_type": kind, "source_flag": flag, "source_operands": [arg1, arg2, arg3], "lines": lines}
            if kind == 5:
                event_record["source_attack_trigger"] = {"attacker": arg3, "defender": arg2}
            events.append(event_record)
        if start + stage.pos != event_end:
            raise ValueError(f"{stage.label}: incomplete event payload")
        sections = [{"source_type": kind, "values": stage.read(f"{size}h")}
                    for kind, size in [stage.read("HH") for _ in range(section_count)]]
        stage.done()
        yield {"id": ident, "source_header": {"map": map_id, "music": music, "next_stage": next_stage, "side_stage": side_stage},
               "name": name, "briefing": briefing, "victory": victory, "defeat": defeat,
               "source_victory_conditions": victory_conditions, "source_defeat_conditions": defeat_conditions,
               "units": units, "events": events, "sections": sections}
    source.done()


def ne_table(records):
    offset = 2 + 8 * len(records)
    directory = bytearray(struct.pack("<H", len(records)))
    for record in records:
        directory.extend(struct.pack("<II", offset, len(record)))
        offset += len(record)
    return bytes(directory) + b"".join(records)


def validate_battle_frame(frame, label):
    reader = Reader(frame, label)
    width, height = (value + 1 for value in reader.read("HH"))
    if width > 512 or height > 512:
        raise ValueError(f"{label}: invalid battle frame dimensions")
    pixels = 0
    while reader.pos < len(frame):
        code, = reader.read("B")
        count = (code & 127) if code else 1
        if code:
            reader.take(count if code & 128 else 1)
        pixels += count
        if pixels > width * height:
            raise ValueError(f"{label}: battle frame run overflow")
    if pixels != width * height:
        raise ValueError(f"{label}: incomplete battle frame")


def battle_groups(banks):
    frames, animations, entries, appearances = [], [], [], []
    for name, index, cel in banks:
        sprites = list(table(cel, "IH", f"{name}.CEL"))
        reader = Reader(index, f"{name}.IND")
        count, = reader.read("H")
        directory = [reader.read("HHI") for _ in range(count)]
        first_frame = len(frames)
        for ident, (length, base, source_bytes) in enumerate(directory, 1):
            animation = reader.take(100)
            if not length or base + length > len(sprites) or max(animation) > length or not animation[0]:
                raise ValueError(f"{name}.IND: invalid appearance {ident}")
            entries.append(struct.pack("<HHI", length, first_frame + base, source_bytes))
            animations.append(animation.ljust(200, b"\0"))
            appearances.append({"bank": name, "source_appearance": ident, "ne_appearance": len(entries)})
        reader.done()
        for ident, sprite in enumerate(sprites, 1):
            validate_battle_frame(sprite, f"{name}.CEL frame {ident}")
        frames.extend(sprites)
    offset = 2 + 7 * len(frames)
    directory = bytearray(struct.pack("<H", len(frames)))
    for frame in frames:
        directory.extend(struct.pack("<IHb", offset, len(frame), 0))
        offset += len(frame)
    return (struct.pack("<H", len(entries)) + b"".join(entries + animations),
            bytes(directory) + b"".join(frames), appearances)


def source_battle_appearance(class_id, player_bank, bank_count):
    if not 1 <= class_id or bank_count < 44:
        raise ValueError("Invalid S1 battle class or bank")
    if player_bank:
        if class_id >= 97:
            class_id -= 34
        elif class_id == 75:
            class_id = 61
        elif class_id == 96:
            class_id = 62
    return class_id if class_id <= bank_count else 44


def map_records(data, tiles):
    for ident, record in enumerate(table(data, "II", "DAT map directory"), 1):
        reader = Reader(record, f"map {ident}")
        header = reader.take(16)
        width, height, count, _, _, _, scenery, special = struct.unpack("<8H", header)
        if not (10 <= width <= 256 and 15 <= height <= 256 and count == 2 * width * height):
            raise ValueError(f"{reader.label}: invalid staggered geometry")
        cells = reader.take(5 * count)
        objects = reader.take(10 * scenery)
        if any(not 1 <= image <= len(tiles[2]) for _, _, _, _, image in struct.iter_unpack("<5H", objects)):
            raise ValueError(f"{reader.label}: invalid scenery reference")
        converted = bytearray(header + bytes(12) + cells + objects + reader.take(6 * special))
        for layer, sprites in enumerate(tiles):
            used, = reader.read("H")
            mappings = reader.read(f"{len(sprites)}H")
            if sorted(filter(None, mappings)) != list(range(1, used + 1)):
                raise ValueError(f"{reader.label}: invalid tile mapping (layer {layer})")
            if layer < 2:
                for cell in range(1 + layer * 2, len(cells), 5):
                    index, = struct.unpack_from("<H", cells, cell)
                    if index and (index > len(sprites) or not mappings[index - 1]):
                        raise ValueError(f"{reader.label}: missing mapped tile (layer {layer})")
            entries = [reader.read("IH") for _ in range(used)]
            lengths = [0] * used
            for sprite, slot in zip(sprites, mappings):
                if slot:
                    lengths[slot - 1] = len(sprite)
            expected_offset = 0
            converted.extend(struct.pack("<H", used))
            converted.extend(struct.pack(f"<{len(mappings)}H", *mappings))
            for (offset, size), expected in zip(entries, lengths):
                if offset != expected_offset or size != expected:
                    raise ValueError(f"{reader.label}: invalid tile extent (layer {layer})")
                converted.extend(struct.pack("<II", offset, size))
                expected_offset += size
        reader.done()
        yield bytes(converted)


def classes(data):
    offset, count = struct.unpack_from("<IH", data, 0x12)
    reader = Reader(data, "class catalogue")
    reader.pos = offset
    for ident in range(1, count + 1):
        record = reader.take(24)
        movement, = struct.unpack_from("<b", record, 0x13)
        yield {"source_id": ident, "name": text(record.split(b"\0")[0]),
               "source_movement": movement, "source_record": list(record)}


def class_actions(data, class_count):
    offset, count = struct.unpack_from("<IH", data, 0x1E)
    if offset < 36 or not count or offset + 4 * class_count + 17 * count != len(data):
        raise ValueError("Invalid S1 DAT1 action directory extent")
    start = offset + 4 * class_count
    ranges = []
    for ident in range(class_count):
        first, length = struct.unpack_from("<2H", data, offset + 4 * ident)
        if first + length > count:
            raise ValueError(f"Invalid S1 DAT1 action range for class {ident + 1}")
        ranges.append([first, length])
    return {"ranges": ranges,
            "records": [list(data[p:p + 17]) for p in range(start, len(data), 17)]}


def items(data):
    reader = Reader(data, "item catalogue")
    count, = reader.read("H")
    for ident in range(1, count + 1):
        record = reader.take(28)
        if struct.unpack_from("<H", record)[0] != ident:
            raise ValueError(f"Unexpected S1 item identity at {ident}")
        attack, = struct.unpack_from("<h", record, 0x11)
        defense, movement = struct.unpack_from("<bxb", record, 0x15)
        effect = record[0x19]
        bonuses = {"attack": attack, "defense": defense, "movement": movement}
        if effect == 1:
            bonuses["sp"] = 10
        elif effect in (2, 3, 4):
            bonuses["mp"] = {2: 20, 3: 40, 4: 10}[effect]
        elif effect == 27:
            bonuses["tactics"] = 3
        yield {"source_id": ident, "name": text(record[2:14].split(b"\0")[0]),
               "source_type": record[14], "source_effect": effect,
               "source_equipment_bonuses": bonuses, "source_record": list(record)}
    reader.done()


def source_loadout(references, catalogue):
    equipment, pool = [0] * 6, []
    for item in references:
        if not item:
            continue
        if not 1 <= item <= len(catalogue):
            raise ValueError(f"S1 roster item index outside catalogue: {item}")
        kind = catalogue[item - 1]["source_type"]
        if 1 <= kind <= 11:
            equipment[max(0, kind - 6)] = item
        elif kind == 12:
            pool.append(item)
        else:
            raise ValueError(f"Unsupported S1 roster item type: {kind}")
    return {"equipment": equipment, "pool": pool}


def class_chains(data, class_count):
    routes = []
    for header in (0, 6):
        offset, count = struct.unpack_from("<IH", data, header)
        reader = Reader(data, "S1 class route")
        reader.pos = offset
        records = []
        for _ in range(count):
            row = reader.take(8)
            ids = tuple(row.split(b"\0", 1)[0])
            if not ids or any(ident > class_count for ident in ids):
                raise ValueError("Invalid S1 class route")
            records.append(ids)
        routes.append(records)
    return {"promotions": routes[0], "inheritance_paths": routes[1]}


def spell_catalogue(data):
    reader = Reader(data, "S1 spell catalogue")
    count, = reader.read("H")
    for ident in range(1, count + 1):
        raw = reader.take(28)
        threshold, = struct.unpack_from("<H", raw, 0x0C)
        yield {"source_id": ident, "name": text(raw[:10].split(b"\0")[0]),
               "source_proficiency_threshold": threshold, "source_record": list(raw)}
    reader.done()


def unit_roster_spells(raw):
    masks = struct.unpack_from("<9H", raw, 0x26)
    result = []
    first = 1
    for mask, length in zip(masks, SPELL_GROUP_SIZES):
        if mask >> length:
            raise ValueError("S1 roster spell bits exceed the source group")
        result.extend(first + bit for bit in range(length) if mask & (1 << bit))
        first += length
    return result


def class_learned_spells(ident, catalogue, inheritance_paths):
    parents = next((path[:path.index(ident)] for path in inheritance_paths if ident in path), ())
    spells = set()
    for member in (*parents, ident):
        raw = catalogue[member - 1]["source_record"]
        group, count = raw[0x16:0x18]
        if not group and not count:
            continue
        if not 1 <= group <= len(SPELL_GROUP_SIZES) or not 1 <= count <= SPELL_GROUP_SIZES[group - 1]:
            raise ValueError(f"Invalid S1 spell group for class {member}")
        first = 1 + sum(SPELL_GROUP_SIZES[:group - 1])
        spells.update(range(first, first + count))
    return sorted(spells)


def terrain_catalogue(data, class_count):
    reader = Reader(data, "S1 terrain matrix")
    ground, objects = reader.read("HH")
    class_slots = 109
    if not ground or not objects or not 1 <= class_count <= class_slots:
        raise ValueError("Invalid S1 terrain dimensions")
    result = []
    for index in range(ground + objects):
        source_code, = reader.read("B")
        label = reader.take(8).split(b"\0")[0]
        name = text(label)
        values = [reader.read("Bbb") for _ in range(class_slots)]
        layer = "ground" if index < ground else "object"
        column = index + 1 if layer == "ground" else index + 1 - ground
        result.append({"layer": layer, "column": column, "source_code": source_code,
                       "name": name, "source_name_bytes": list(label), "class_values": values[:class_count]})
    reader.done()
    return {"ground_columns": ground, "object_columns": objects, "columns": result}


def terrain_movement_table(terrain):
    grounds, objects = terrain["ground_columns"], terrain["object_columns"]
    columns = terrain["columns"]
    names = b"".join(bytes(column["source_name_bytes"]).ljust(11, b"\0") for column in columns)
    movement = bytearray(struct.pack("<3H", grounds + objects, grounds, objects))
    for row in zip(*(column["class_values"] for column in columns), strict=True):
        for values in row:
            movement.extend(struct.pack("<Bbb", *values))
    return bytes(movement) + names


def source_terrain_bindings(attributes, terrain):
    reader = Reader(attributes, "S1 terrain attributes")
    grounds, objects, scenery = reader.read("HHH")
    ground_columns, object_columns = terrain["ground_columns"], terrain["object_columns"]
    bindings = {"ground": [], "object": []}
    for layer, count in (("ground", grounds), ("object", objects)):
        for _ in range(count):
            code, category = reader.read("BB")
            column = code
            if layer == "ground":
                column = 10 * (code >> 4) + (code & 15)
                if not code:
                    column = 1 if category else None
                if category == 3:
                    column = None
                elif column is not None and not 1 <= column <= ground_columns:
                    raise ValueError(f"Invalid S1 ground terrain code: {code:#x}")
            elif not 1 <= column <= object_columns:
                column = None
            bindings[layer].append({"source_code": code, "category": category, "column": column})
    reader.take(scenery * 2)
    reader.done()
    return bindings


def source_terrain_effect(terrain, class_id, movement_type, ground_id, object_id=0, airborne=False):
    """Evaluate the DOS 315F2 terrain query; return its result code and three signed bytes."""
    if not ground_id:
        return 0, (0, 0, 0)
    bindings = terrain["bindings"]
    columns = terrain["columns"]
    ground = bindings["ground"][ground_id - 1]
    if ground["column"] is None:
        return 0, (0, 0, 0)
    cost, attack, defense = columns[ground["column"] - 1]["class_values"][class_id - 1]
    if cost == 255:
        return 0, (0, 0, 0)
    values = ((cost + 128) % 256 - 128, attack, defense)

    def restricted(category):
        return not airborne and ((category == 0 and movement_type == 9) or
                                 (category == 2 and movement_type < 6))

    if restricted(ground["category"]):
        return 0, (0, 0, 0)
    if not object_id:
        return 1, values
    obj = bindings["object"][object_id - 1]
    category = obj["category"]
    if category == 5:
        return 0, values
    if category == 3:
        return (2 if airborne or movement_type in (6, 7) else 3), values
    if restricted(category):
        return 0, values
    if obj["source_code"] == 15:
        return 1, values
    # Code zero indexes the last ground row in the combined original matrix.
    if obj["source_code"] > terrain["object_columns"]:
        return 0, values
    extra = columns[terrain["ground_columns"] - 1 + obj["source_code"]]["class_values"][class_id - 1]
    if not airborne and extra[0] == 255:
        return 0, values
    return 1, tuple((a + b + 128) % 256 - 128 for a, b in zip(values, extra, strict=True))


def level_baselines(data, class_count):
    reader = Reader(data, "UPLEVEL.BIN")
    count, = reader.read("H")
    if count != class_count * 10:
        raise ValueError("S1 class and level table counts do not match")
    records = [reader.read("8h") for _ in range(count)]
    reader.done()
    return records


def unit_base_stats(unit, levels):
    source = bytes(unit["source_record"])
    packed, = struct.unpack_from("<H", source, 0x0E)
    if not 1 <= packed <= len(levels):
        return None
    hp, mp, sp, reaction, attack, defense, fencing, tactics = levels[packed - 1]
    hp_delta, mp_delta, sp_delta, reaction_delta, attack_delta, defense_delta = struct.unpack_from("<6h", source, 0x16)
    return {"hp": hp + hp_delta, "mp": mp + mp_delta, "sp": sp + sp_delta,
            "reaction": reaction + reaction_delta, "attack": attack + attack_delta,
            "defense": defense + defense_delta, "fencing": fencing, "tactics": tactics}


def ne_conditions(stage):
    win = stage["source_victory_conditions"]
    loss = stage["source_defeat_conditions"]
    unmapped = {"victory": [value for value in win if value not in (0, 21)],
                "defeat": [value for value in loss if not 1 <= value <= 90]}
    result = {}
    if not unmapped["victory"]:
        result["victory_conditions"] = [[33 if value == 21 else value for value in win], []]
    if not unmapped["defeat"]:
        result["defeat_conditions"] = [value + 80 if value > 20 else value for value in loss]
    return result, unmapped


def shadowed_dialogue_events(events):
    seen = set()
    for index, event in enumerate(events):
        kind = event["source_type"]
        if kind in (1, 2):
            key = (kind, event["source_operands"][0] if kind == 1 else 0)
            if key in seen:
                yield index
            seen.add(key)


def ne_event_candidates(events):
    shadowed = set(shadowed_dialogue_events(events))
    for index, event in enumerate(events):
        if index in shadowed:
            continue
        kind = event["source_type"]
        first, second, third = event["source_operands"]
        if kind == 1 and not (second or third) and first > 0:
            operands = [first, 0, 0, 0]
        elif kind == 2 and not (first or second or third):
            operands = [0, 0, 0, 0]
        else:
            continue
        flag = event["source_flag"]
        if (kind == 1 and flag) or not event["lines"]:
            continue
        yield {"source_index": index, "type": kind, "condition": 0, "operands": operands,
               "completion_flag": flag if 1 <= flag <= 20 else 0, "reserved": 0, "lines": event["lines"]}


def map_import_archive(groups, palette):
    if len(groups) != 7 or len(palette) != 768:
        raise ValueError("Expected seven S1 PRG groups and a VGA palette")
    output = bytearray(28)
    output[8:16] = b"SuperSp_"
    header = bytearray(palette) + bytearray(1384 - len(palette))
    header[:3] = bytes(3)
    for index, group in enumerate([*groups, bytes(2)]):
        bias = 10 + index
        struct.pack_into("<II", header, 1320 + index * 8, len(output) + bias, len(group) + bias)
        output.extend(group)
    struct.pack_into("<I", output, 0, len(output) - 28)
    return bytes(output), bytes(header)


def write_json(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def first_battle_index(stage, map_record, classes):
    """Index dependencies in their original ID spaces, not in NE runtime IDs."""
    width, height, cells, _, _, _, scenery, specials = struct.unpack_from("<8H", map_record)
    if cells != width * height * 2:
        raise ValueError("Unexpected S1 first-battle map geometry")
    reader = Reader(map_record, "S1 first-battle map")
    reader.take(28)
    tiles = list(struct.iter_unpack("<BHH", reader.take(cells * 5)))
    reader.take(scenery * 10)
    special_codes = Counter(word for _, _, word in struct.iter_unpack("<3H", reader.take(specials * 6)))
    pools = {"PMAN": Counter(), "EMAN": Counter()}
    items, spells, portraits, roster, script = set(), set(), set(), [], []
    # 57168 splits the roster at its first behavior 2/3; 573C2 uses that split
    # for the banks and admits records starting on their own turn.
    bank = "PMAN"
    for unit in stage["units"]:
        if unit["source_behavior"] in (2, 3):
            bank = "EMAN"
        if not (0 <= unit["x"] < width and 0 <= unit["y"] < height * 2):
            raise ValueError("S1 first-battle roster position is outside its map")
        klass = classes[unit["source_class"] - 1]
        portraits.add(unit["source_id"] or klass["source_record"][0x0A])
        raw = bytes(unit["source_record"])
        loot = [item for item in struct.unpack_from("<4H", raw, 0x4D) if item]
        pools[bank].update(unit["source_loadout"]["pool"])
        items.update(item for item in unit["source_items"] if item)
        items.update(loot)
        spells.update(unit["source_initial_spells"])
        roster.append({"role": unit["source_id"], "class": unit["source_class"], "bank": bank,
                       "prg_appearance": klass["ne_appearance_candidates"][bank],
                       "movement": klass["source_movement"], "movement_type": klass["source_record"][0x0F],
                       "first_turn": unit["first_turn"], "last_turn": unit["last_turn"],
                       "source_kill_xp": struct.unpack_from("<h", raw, 0x3F)[0], "source_drops": loot})
    for section in stage["sections"]:
        if section["source_type"] == 4:
            items.update(item for item in section["values"] if item > 0)
    music = {stage["source_header"]["music"]}
    shadowed = set(stage["ne_candidate"]["shadowed_events"])
    for index, event in enumerate(stage["events"]):
        kind, flag = event["source_type"], event["source_flag"]
        operands = event["source_operands"]
        trigger = {"source_index": index, "source_type": kind, "line_count": len(event["lines"])}
        if index in shadowed:
            trigger["trigger"] = "shadowed"
        elif kind == 1:
            trigger.update(trigger="turn", turn=operands[0])
        elif kind == 2:
            trigger.update(trigger="victory", sets_flag=flag)
        elif kind == 5:
            trigger.update(trigger="attack_exchange", one_shot=True, **event["source_attack_trigger"])
        elif kind == 7:
            trigger.update(trigger="postbattle_flag", requires_flag=operands[0], sets_flag=flag)
        else:
            trigger["trigger"] = "unmapped"
        script.append(trigger)
        for line in event["lines"]:
            portraits.add(line["speaker"])
            music.update((line["music_before"], line["music_after"]))
    return {"format": "s1-first-battle-import-v1", "status": "intermediate", "stage": stage["id"],
            "source_stage": f"source-stages/stage-{stage['id']}.json",
            "map": {"id": stage["source_header"]["map"], "width": width, "rows": height * 2,
                    "palette_index": 0, "ground_ids": sorted({ground for _, ground, _ in tiles if ground}),
                    "object_ids": sorted({obj for _, _, obj in tiles if obj}), "source_special_codes": special_codes},
            "roster": roster, "source_shared_pools": pools, "source_item_ids": sorted(items),
            "source_spell_ids": sorted(spells), "events": script,
            "source_portrait_ids": sorted(i for i in portraits if i > 0),
            "source_music_ids": sorted(i for i in music if i > 0)}


def first_battle_terrain(map_id, map_record, classes, roster, terrain):
    width, height, cells = struct.unpack_from("<3H", map_record)
    tiles = list(struct.iter_unpack("<BHH", map_record[28:28 + 5 * cells]))
    layouts = {}
    for class_id in sorted({unit["class"] for unit in roster}):
        movement_type = classes[class_id - 1]["source_record"][0x0F]
        layouts[str(class_id)] = [source_terrain_effect(terrain, class_id, movement_type, ground, obj)
                                  for _, ground, obj in tiles]
    return {"map": map_id, "width": width, "rows": height * 2, "classes": layouts}


def first_battle_assets(root, index):
    portraits = list(table((root / "HEAD.CEL").read_bytes(), "IH", "HEAD.CEL"))
    music = list(table((root / "MIDI.BIN").read_bytes(), "II", "MIDI.BIN"))
    assets = {}
    # 3DA21 reads the first three frames of each speaker; 56990 uses the fourth for status.
    for ident in index["source_portrait_ids"]:
        if not 1 <= ident <= len(portraits) // 4:
            raise ValueError(f"Missing S1 portrait for speaker {ident}")
        for variant, frame in enumerate(portraits[4 * (ident - 1):4 * ident], 1):
            name = f"portraits/{ident}-{variant}.bin"
            validate_battle_frame(frame, name)
            assets[name] = frame
    for ident in index["source_music_ids"]:
        if not 1 <= ident <= len(music) or music[ident - 1][:4] != b"FORM" or music[ident - 1][8:12] != b"XDIR":
            raise ValueError(f"Missing S1 XMIDI resource {ident}")
        assets[f"music/{ident}.xmi"] = music[ident - 1]
    return assets


def export(root, output):
    tiles = [list(table((root / name).read_bytes(), "IH", name)) for name in TILE_FILES]
    for name, sprites in zip(TILE_FILES, tiles):
        for ident, sprite in enumerate(sprites, 1):
            width, height = Reader(sprite, f"{name} {ident}").read("HH")
            if len(sprite) != 4 + (width + 1) * (height + 1):
                raise ValueError(f"{name} {ident}: not a raw map image")
    class_data, item_data, terrain_data, spell_data, attributes, source_maps = dat_entries(root, (1, 2, 3, 4, 6, 7))
    class_catalogue, item_catalogue = list(classes(class_data)), list(items(item_data))
    chains = class_chains(class_data, len(class_catalogue))
    spells = list(spell_catalogue(spell_data))
    terrain = terrain_catalogue(terrain_data, len(class_catalogue))
    terrain["bindings"] = source_terrain_bindings(attributes, terrain)
    levels = level_baselines((root / "UPLEVEL.BIN").read_bytes(), len(class_catalogue))
    for ident, entry in enumerate(class_catalogue):
        entry["source_levels"] = levels[ident * 10:(ident + 1) * 10]
        entry["source_class_spells"] = class_learned_spells(ident + 1, class_catalogue, chains["inheritance_paths"])
        if any(spell > len(spells) for spell in entry["source_class_spells"]):
            raise ValueError(f"S1 class {ident + 1} spell is outside the catalogue")
    counts = tuple(map(len, tiles))
    if len(attributes) != 6 + 2 * sum(counts) or struct.unpack_from("<3H", attributes) != counts:
        raise ValueError("S1 map attribute counts do not match the CEL files")
    maps = list(map_records(source_maps, tiles))
    sequences, frames, appearances = battle_groups(
        (name, (root / f"{name}.IND").read_bytes(), (root / f"{name}.CEL").read_bytes())
        for name in ("PMAN", "EMAN"))
    player_count = sum(entry["bank"] == "PMAN" for entry in appearances)
    enemy_count = len(appearances) - player_count
    for entry in class_catalogue:
        ident = entry["source_id"]
        entry["ne_appearance_candidates"] = {
            "PMAN": source_battle_appearance(ident, True, player_count),
            "EMAN": player_count + source_battle_appearance(ident, False, enemy_count),
        }
    palettes = (root / "MAP.PAL").read_bytes()
    if not palettes or len(palettes) % 768 or max(palettes) > 63:
        raise ValueError("Invalid S1 VGA map palettes")
    stage_bytes = (root / "STAGE.BIN").read_bytes()
    stages = list(stage_list(stage_bytes, len(maps)))
    output.mkdir()
    stage_dir = output / "source-stages"
    stage_dir.mkdir()
    for stage in stages:
        for unit in stage["units"]:
            unit["source_base_stats"] = unit_base_stats(unit, levels)
            unit["source_loadout"] = source_loadout(unit["source_items"], item_catalogue)
            unit["source_roster_spells"] = unit_roster_spells(bytes(unit["source_record"]))
            class_spells = class_catalogue[unit["source_class"] - 1]["source_class_spells"]
            unit["source_initial_spells"] = sorted(set(class_spells) | set(unit["source_roster_spells"]))
        conditions, unmapped = ne_conditions(stage)
        events = list(ne_event_candidates(stage["events"]))
        shadowed = list(shadowed_dialogue_events(stage["events"]))
        converted = {event["source_index"] for event in events} | set(shadowed)
        stage["ne_candidate"] = {**conditions, "events": events, "unmapped_conditions": unmapped,
                                 "shadowed_events": shadowed,
                                 "unmapped_events": [index for index in range(len(stage["events"])) if index not in converted]}
        write_json(stage_dir / f"stage-{stage['id']}.json", stage)
    write_json(output / "source-classes.json", class_catalogue)
    write_json(output / "source-actions.json", class_actions(class_data, len(class_catalogue)))
    write_json(output / "source-items.json", item_catalogue)
    write_json(output / "source-terrain.json", terrain)
    write_json(output / "source-class-chains.json", chains)
    write_json(output / "source-spells.json", spells)
    write_json(output / "source-appearances.json", appearances)
    (output / "prg-group-1.bin").write_bytes(sequences)
    (output / "prg-group-2.bin").write_bytes(frames)
    (output / "s1-map-palettes.bin").write_bytes(palettes)
    map_groups = [ne_table(records) for records in [*tiles, maps]]
    for group, data in enumerate(map_groups, 3):
        (output / f"prg-group-{group}.bin").write_bytes(data)
    (output / "s1-map-attributes.bin").write_bytes(attributes)
    (output / "s1-movement-table.bin").write_bytes(terrain_movement_table(terrain))
    archive, palette = map_import_archive([sequences, frames, *map_groups, attributes], palettes[:768])
    (output / "map-resources.prg").write_bytes(archive)
    (output / "map-resources.pal").write_bytes(palette)
    (output / "terrain-names.bin").write_bytes(b"")
    write_json(output / "terrain.json", {"ground_columns": 0, "object_columns": 0})
    first_stage = stages[0]
    first_map = maps[first_stage["source_header"]["map"] - 1]
    first = first_battle_index(first_stage, first_map, class_catalogue)
    first["source_stage_sha256"] = hashlib.sha256(stage_bytes).hexdigest()
    assets = first_battle_assets(root, first)
    terrain_report = first_battle_terrain(first["map"]["id"], first_map, class_catalogue, first["roster"], terrain)
    assets["terrain-effects.json"] = (json.dumps(terrain_report, separators=(",", ":")) + "\n").encode("utf-8")
    first["assets"] = {name: hashlib.sha256(data).hexdigest() for name, data in assets.items()}
    for name, data in assets.items():
        target = output / "first-battle" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
    write_json(output / "first-battle" / "index.json", first)
    return len(stages), len(maps), sum(len(stage["events"]) for stage in stages)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="original S1 installation with CD image or extracted DAT")
    parser.add_argument("output", type=Path, help="new directory for import intermediates (not a runnable campaign)")
    args = parser.parse_args()
    source, output = args.source.resolve(), args.output.resolve()
    if output.is_relative_to(source):
        parser.error("output must be outside the original S1 installation")
    stages, maps, events = export(source, output)
    print(f"Exported {stages} source stages, {events} source events and {maps} NE-layout map records.")


if __name__ == "__main__":
    main()
