"""Compile exported DR data to standard NE files, without a DR runtime loader.

The opening and first battle are a playtest, not campaign or skill certification.
The report records remaining semantic gaps.
"""
import argparse
import importlib.util
import json
import shutil
import subprocess
from pathlib import Path
from dr_stage_json import export_stages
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


def fix_first_map_mage_hat(group):
    start, size = struct.unpack_from('<II', group, 2)
    if start + size > len(group) or size < 28:
        raise ValueError('Truncated DR first map')
    width, height = struct.unpack_from('<HH', group, start)
    objects, markers = struct.unpack_from('<HH', group, start + 12)
    offset = start + 28 + width * height * 10 + objects * 10
    if (width, height) != (20, 40) or offset + markers * 6 > start + size:
        raise ValueError('Unexpected DR first-map layout')
    records = [struct.unpack_from('<HHH', group, offset + i * 6) for i in range(markers)]
    source, destination = (4, 14, 3), (4, 18, 3)
    if records.count(source) != 1 or any(record[:2] == destination[:2] for record in records):
        raise ValueError('Unexpected DR first-map Mage Hat marker or occupied destination')
    records[records.index(source)] = destination
    records.sort(key=lambda record: record[1])
    updated = bytearray(group)
    for i, record in enumerate(records):
        struct.pack_into('<HHH', updated, offset + i * 6, *record)
    return updated


def text(value):
    if isinstance(value, dict):
        return bytes(value["bytes"]) + b"\0"
    return value.encode("cp950") + b"\0"


def item_icons(ne_cel, palette, source, records):
    source_palette = (source / "SUPER2.PAL").read_bytes()
    source_cel = (source / "SUPER2.CEL").read_bytes()
    source_group = number(source_palette, 774 + 2 * 8) - 58
    group = number(palette, 816) - 57

    def sprites(data, base):
        result = []
        count = number(data, base, 2)
        for index in range(count):
            offset, size = struct.unpack_from("<II", data, base + 2 + index * 8)
            if offset < 2 + count * 8 or base + offset + size > len(data):
                raise ValueError("Invalid item sprite extent")
            result.append(data[base + offset:base + offset + size])
        return result

    output = sprites(ne_cel, group)
    imported = sprites(source_cel, source_group)
    for record in records:
        # DR 28FA0/601AB: CEL(item + 0x1CF - 0x8A); NE uses item + 0x1EC - 142.
        index = record["id"] + 0x1EC - 142
        while len(output) <= index:
            output.append(b"\0\0\0\0\0")
        output[index] = imported[record["source_id"] + 0x1CF - 0x8A]
    packed = table(output)
    put(palette, 816, len(ne_cel) + 57)
    put(palette, 820, len(packed) + 57)
    ne_cel.extend(packed)
    put(ne_cel, 0, len(ne_cel) - 28)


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
        record[79:101] = source[72:94]
        # DR divine magic is group 5, while NE divine magic is group 0.
        # This is not NE group 5 (dazzling magic).
        initial_divine_caster = (unit.get("source_id", unit["id"]) == 18
                                 or (unit["behavior"] in (2, 3, 8, 9, 10)
                                     and unit.get("appearance_source_id") in (19, 46)))
        if initial_divine_caster and number(source, 82, 2) == 7:
            learned = sonia_learned(source)
            record[79:101] = struct.pack("<11H", *learned)
        units.extend(record)
    name, brief = text(stage["name"]), text(stage["briefing"])
    victory, defeat = text(stage["objectives"]["victory"]), text(stage["objectives"]["defeat"])
    conditions = stage["source_victory_conditions"]
    losses = stage["source_defeat_conditions"]
    words = lambda values: b"".join(struct.pack("<h", v) for v in values)
    texts = struct.pack("<7H", len(name), len(brief), len(victory), len(defeat),
                        len(conditions[0]), len(conditions[1]), len(losses))
    texts += name + brief + victory + words(conditions[0]) + words(conditions[1]) + defeat + words(losses)
    rewards = stage.get("rewards", [])
    directory = b"".join(struct.pack("<HH", reward["type"], len(reward["values"])) for reward in rewards)
    reward_data = directory + b"".join(words(reward["values"]) for reward in rewards)
    data = reward_data + units + texts + script(stage["events"])
    header = bytearray(30)
    source = bytes(stage["source_header"])
    header[8:18] = source[8:18]
    header[18:21] = source[17:20]
    header[21] = source[20]
    header[25] = len(rewards)
    put(header, 26, len(reward_data))
    put(header, 4, len(data))
    return header, data


def item_record(entry):
    source = entry["source_record"]
    record = bytearray(entry["ne_record"])
    record[22] = source[22]
    record[26:28] = bytes(source[25:27])
    # SUPER2 sub_41E76 sends bows to sub_424EF except item indices F6/F7.
    if source[14] == 4:
        record[30] = 1 if entry['source_id'] in (0xF7, 0xF8) else 2
    record[31:35] = number(bytes(source), 27, 2).to_bytes(4, "little")
    record[35:37] = bytes(source[29:31])
    # NE auto-equipment uses an increasing rank; preserve DR's item order.
    record[37] = entry["source_id"]
    return record


def class_record(entry):
    source = entry["source_record"]
    record = bytearray(entry["ne_record"])
    # The old export copied the equipment family (+17) into the movement field.
    record[17] = source[17]
    if source[17] in (6, 7):
        record[18] = source[18]
    elif record[18] == 9 and source[18] == 6:
        # DR eagle classes fly; NE movement type 9 is aquatic.
        record[18] = 6
    record[35:37] = bytes(source[26:28])
    # DR +27 is the high ability byte, not NE's combat-value multiplier.
    record[33] = 10
    return record


def sonia_learned(source):
    learned = list(struct.unpack_from("<11H", source, 72))
    divine = learned[5]
    if divine & ~7:
        raise ValueError("Uncertified Sonia divine spell beyond her initial three spells")
    learned[5] = 0
    # Recovery -> Healing; Holy Light -> Holy Word; Blessing -> Blessing.
    learned[0] |= ((divine & 1) | ((divine & 2) << 5) | (divine & 4))
    return learned


def item_help(source, baseline, item_base):
    palette = (source / "SUPER2.PAL").read_bytes()
    count = number(palette, 768, 2) - 56 + number(palette, 770, 2) - 11
    offset = number(palette, 774 + count * 8) - 8
    size = number(palette, 778 + count * 8) - 8
    original = (source / "SUPER2.DAT").read_bytes()[offset:offset + size]
    entries = original[2:].split(b"\0")
    baseline_entries = baseline[2:].split(b"\0")
    if (entries[-1] or baseline_entries[-1]
            or len(entries) - 1 != number(original, 0, 2)
            or len(baseline_entries) - 1 != item_base + 1):
        raise ValueError("Invalid item help string table")
    return struct.pack("<H", item_base + number(original, 0, 2)) + baseline[2:] + b"\0".join(entries[1:])


def stage_rewards(source, ident, item_base):
    palette = (source / "SUPER2.PAL").read_bytes()
    binary = (source / "SUPER2.BIN").read_bytes()
    count = number(palette, 768, 2) - 56
    base = number(palette, 774 + count * 8) - 11
    header = base + 2 + (ident - 1) * 27
    start = base + number(binary, header)
    end = start + number(binary, header + 23)
    cursor = start + 14 + sum(number(binary, start + i, 2) for i in (0, 2, 4, 6))
    cursor += 2 * sum(number(binary, start + i, 2) for i in (8, 10, 12))
    rewards = []
    sections = binary[header + 22]
    directory = cursor
    cursor += sections * 4
    for index in range(sections):
        kind, length = struct.unpack_from("<HH", binary, directory + index * 4)
        if kind not in (1, 2, 3, 4) or cursor + length * 2 > end:
            raise ValueError(f"Invalid DR reward section: {ident}")
        values = list(struct.unpack_from(f"<{length}h", binary, cursor))
        cursor += length * 2
        if kind == 4:
            values = [value + item_base for value in values]
        rewards.append({"type": kind, "values": values})
    if cursor != end:
        raise ValueError(f"Invalid DR reward extent: {ident}")
    loot = stage_loot(source, ident, item_base)
    if loot:
        rewards.append({"type": 5, "values": [item for item in loot for _ in range(4)]})
    return rewards


def stage_loot(source, ident, item_base):
    palette = (source / "SUPER2.PAL").read_bytes()
    binary = (source / "SUPER2.BIN").read_bytes()
    directory = 774 + (number(palette, 768, 2) - 56 + 3) * 8
    base = number(palette, directory) - 14
    size = number(palette, directory + 4) - 14
    data = binary[base:base + size]
    if not 1 <= ident <= number(data, 0, 2):
        raise ValueError("Invalid DR loot stage")
    header = 2 + (ident - 1) * 15
    offset, length = number(data, header), number(data, header + 4, 2)
    if offset + length > len(data):
        raise ValueError("Invalid DR bigmap extent")
    count = data[header + 11]
    cursor = data.index(0, offset, offset + length) + 1
    if count > 20 or cursor + count * 2 > offset + length:
        raise ValueError("Invalid DR loot directory")
    items = [number(data, cursor + i * 2, 2) for i in range(count)]
    # DR 603FE/6054C loads one fixed item per map marker, not four choices.
    # 274FF rejects out-of-range source items (stage 11 contains 273).
    return [item + item_base if 1 <= item <= 255 else 0 for item in items]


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


def read_script_configuration(source):
    palette = (source / "SUPER2.PAL").read_bytes()
    binary = (source / "SUPER2.BIN").read_bytes()
    cel_count = number(palette, 768, 2) - 56
    at = 774 + (cel_count + 15) * 8
    offset, size = number(palette, at) - 26, number(palette, at + 4) - 26
    if offset < 0 or size < 2 or offset + size > len(binary):
        raise ValueError("Invalid DR configuration extent")
    data = binary[offset:offset + size]
    cursor = 2 + number(data, 0, 2) * 3
    cursor += 2 + number(data, cursor, 2)
    cursor += 2
    return data[cursor:]


def script_visuals(source):
    palette = (source / "SUPER2.PAL").read_bytes()
    binary = (source / "SUPER2.BIN").read_bytes()
    cel = (source / "SUPER2.CEL").read_bytes()
    cels = number(palette, 768, 2) - 56
    at = 774 + (cels + 15) * 8
    offset, size = number(palette, at) - 26, number(palette, at + 4) - 26
    config = binary[offset:offset + size]
    count = number(config, 0, 2)
    sounds_at = 2 + count * 3
    sounds = config[sounds_at + 2:sounds_at + 2 + number(config, sounds_at, 2)]
    base = number(palette, 774 + 4 * 8) - 60
    entries = []
    for skill in range(1, count + 1):
        visual = config[1 + skill]
        at = base + 2 + visual * 8
        start, length = number(cel, at), number(cel, at + 4)
        entry = cel[base + start:base + start + length]
        if len(entry) != length or length < 16 or visual >= len(sounds):
            raise ValueError("Invalid scripted visual resource")
        # 591FC only invokes the visual loop; no skill payment or damage transaction.
        entries.append(bytes((32, config[1 + count * 2 + skill], sounds[visual], 0)) + entry)
    return table(entries)


def read_script_statistics(source):
    return list(struct.unpack_from("<6b", read_script_configuration(source), 0x53))


def merge_script_sounds(source, existing):
    palette = (source / "SUPER2.PAL").read_bytes()
    binary = (source / "SUPER2.BIN").read_bytes()
    cels = number(palette, 768, 2) - 56
    entry = 774 + (cels + 5) * 8
    offset, size = number(palette, entry) - 16, number(palette, entry + 4) - 16
    if offset < 0 or size < 2 or offset + size > len(binary):
        raise ValueError("Invalid DR sound table extent")
    sounds = binary[offset:offset + size]
    count, total = number(sounds, 0, 2), number(existing, 0, 2)
    if count != 150 or total != 245:
        raise ValueError("Unexpected DR/NE sound count")
    result = bytearray(2 + total * 8)
    put(result, 0, total, 2)
    for index in range(total):
        table = sounds if index < count else existing
        start, length = number(table, 2 + index * 8), number(table, 6 + index * 8)
        if start < 2 + number(table, 0, 2) * 8 or not length or start + length > len(table):
            raise ValueError("Invalid campaign sound extent")
        content = table[start:start + length]
        if index < count:
            padding = b"\0" if length & 1 else b""
            content = (b"RIFF" + struct.pack("<I", 36 + length + len(padding)) + b"WAVEfmt "
                       + struct.pack("<IHHIIHH", 16, 1, 1, 11000, 11000, 1, 8)
                       + b"data" + struct.pack("<I", length) + content + padding)
        put(result, 2 + index * 8, len(result))
        put(result, 6 + index * 8, len(content))
        result.extend(content)
    return result


def opening_resources(source):
    palette = (source / "SUPER2.PAL").read_bytes()
    cel_count = number(palette, 768, 2) - 56
    bin_count = number(palette, 770, 2) - 11

    def entry(image, index, bias):
        at = 774 + index * 8
        offset, size = number(palette, at) - bias, number(palette, at + 4) - bias
        if offset < 0 or size < 0 or offset + size > len(image):
            raise ValueError("Invalid DR opening resource extent")
        return image[offset:offset + size]

    binary = (source / "SUPER2.BIN").read_bytes()
    dat = (source / "SUPER2.DAT").read_bytes()
    strings = entry(binary, cel_count + 14, 25)
    if number(strings, 0, 2) < 4:
        raise ValueError("Missing DR opening subtitle pages")
    for index in range(4):
        offset, size = number(strings, 4 + index * 6), number(strings, 8 + index * 6, 2)
        if not size or offset + size > len(strings) or strings[offset + size - 1] != 0:
            raise ValueError("Invalid DR subtitle extent")
    movies = {24: entry(dat, cel_count + bin_count + 10, 18),
              25: entry(dat, cel_count + bin_count + 11, 19)}
    pictures = {26 + index: entry(dat, cel_count + bin_count + 30 + index, 38 + index)
                for index in range(4)}
    return strings, movies | pictures


def flag_event(kind, condition, flag, operands=(), lines=None):
    return {"type": kind, "condition": condition, "branch_flag": flag, "completion_flag": 0,
            "raw_operands": {f"offset_{5 + i * 2}": value for i, value in enumerate(operands)},
            "lines": lines or []}


def world_resources(source, item_base, images):
    palette = (source / "SUPER2.PAL").read_bytes()
    cels = number(palette, 768, 2) - 56
    bins = number(palette, 770, 2) - 11

    def entry(filename, index, bias):
        data = (source / filename).read_bytes()
        at = 774 + index * 8
        offset, size = number(palette, at) - bias, number(palette, at + 4) - bias
        if offset < 0 or size < 0 or offset + size > len(data):
            raise ValueError("Invalid DR world resource extent")
        return data[offset:offset + size]

    original = entry("SUPER2.BIN", cels + 3, 14)
    count = number(original, 0, 2)
    payload = 2 + count * 15
    if payload > len(original):
        raise ValueError("Truncated DR towns")
    towns = bytearray(struct.pack("<H", count) + bytes(count * 14))
    for i in range(count):
        record = original[2 + i * 15:2 + (i + 1) * 15]
        pointer = number(record, 0)
        if pointer < payload or pointer >= len(original):
            raise ValueError("Invalid DR town name pointer")
        target = len(towns)
        towns[2 + i * 14:2 + (i + 1) * 14] = record[:14]
        put(towns, 2 + i * 14, target)
        cursor = original.index(0, pointer) + 1
        towns.extend(original[pointer:cursor])
        for category in range(3):
            offers = []
            for _ in range(record[11 + category]):
                ident = number(original, cursor, 2)
                cursor += 2
                # Original item lookup rejects invalid IDs (including town 11's 273).
                if 1 <= ident <= 255:
                    offers.append(ident + item_base)
            towns[2 + i * 14 + 11 + category] = len(offers)
            towns.extend(struct.pack(f"<{len(offers)}H", *offers))
        for _ in range(2):
            if i >= 100:
                towns.append(0)
                continue
            end = original.index(0, cursor) + 1
            towns.extend(original[cursor:end])
            cursor = end

    group = entry("SUPER2.DAT", cels + bins + 25, 33)
    def sprite(index):
        at = 2 + index * 8
        offset, size = struct.unpack_from("<II", group, at)
        if offset + size > len(group):
            raise ValueError("Invalid DR world sprite extent")
        return group[offset:offset + size]

    width, height, indices = images.decode(sprite(0), palette, typed=True, return_indices=True,
                                          raw_zero_transparent=False)
    if width < 640 or height < 480:
        raise ValueError("DR world image is smaller than the briefing viewport")
    pcx = bytearray(128)
    pcx[:4] = bytes((10, 5, 1, 8))
    struct.pack_into("<HH", pcx, 8, width - 1, height - 1)
    pcx[65] = 1
    struct.pack_into("<H", pcx, 66, width)
    for ink in indices:
        if ink >= 192:
            pcx.append(193)
        pcx.append(ink)
    pcx.append(12)
    pcx.extend(min(255, value * 255 // 63) for value in palette[:768])
    # 7088B loads graphics 1..5,10,11 into DF20C..DF224; 749DD uses the final two markers.
    icons = [sprite(i) for i in (1, 2, 3, 4, 9, 10)]
    markers = bytearray(struct.pack("<H", len(icons)) + bytes(len(icons) * 8))
    for i, icon in enumerate(icons):
        struct.pack_into("<II", markers, 2 + i * 8, len(markers), len(icon))
        markers.extend(icon)
    _, _, rgba = images.decode(sprite(0), palette, typed=True, raw_zero_transparent=False)
    return towns, bytes(pcx), bytes(markers), images.png(width, height, rgba)


def merge_world_markers(original, markers, source_palette, target_palette, images):
    colors = [tuple(target_palette[i * 3:i * 3 + 3]) for i in range(256)]
    mapping = [0] + [min(range(1, 256), key=lambda j: sum(
        (source_palette[i * 3 + c] - colors[j][c]) ** 2 for c in range(3))) for i in range(1, 256)]
    entries = []
    for i in range(6):
        group = original if i < 4 else markers
        offset, size = struct.unpack_from('<II', group, 2 + i * 8)
        sprite = group[offset:offset + size]
        if i >= 4:
            w, h, indices = images.decode(sprite, source_palette, typed=True, return_indices=True)
            converted = bytearray(struct.pack('<BHH', 0, w - 1, h - 1))
            for y in range(h):
                for x in range(0, w, 127):
                    row = indices[y * w + x:y * w + min(x + 127, w)]
                    converted.append(128 | len(row))
                    converted.extend(mapping[ink] for ink in row)
            sprite = bytes(converted)
        entries.append(sprite)
    result = bytearray(struct.pack('<H', 6) + bytes(48))
    for i, sprite in enumerate(entries):
        struct.pack_into('<II', result, 2 + i * 8, len(result), len(sprite))
        result.extend(sprite)
    return bytes(result)


def export_briefing_backgrounds(source, output, stages, images):
    palette = (source / "SUPER2.PAL").read_bytes()
    cels = number(palette, 768, 2) - 56
    bins = number(palette, 770, 2) - 11

    def entry(filename, index, bias):
        data = (source / filename).read_bytes()
        at = 774 + index * 8
        offset, size = number(palette, at) - bias, number(palette, at + 4) - bias
        if offset < 0 or size < 0 or offset + size > len(data):
            raise ValueError("Invalid DR world resource extent")
        return data[offset:offset + size]

    towns = entry("SUPER2.BIN", cels + 3, 14)
    graphics = entry("SUPER2.DAT", cels + bins + 25, 33)
    offset, length = number(graphics, 2), number(graphics, 6)
    width, height, rgba = images.decode(graphics[offset:offset + length], palette,
                                        typed=True, raw_zero_transparent=False)
    if width < 640 or height < 480:
        raise ValueError("DR world image is smaller than the briefing viewport")
    destination = output / "texture" / "briefing"
    destination.mkdir(parents=True, exist_ok=True)
    for ident in stages:
        if ident > 100 or not stages[ident]["briefing"] or stages[ident]["briefing"] == "1234":
            continue
        if ident < 1 or ident > number(towns, 0, 2):
            raise ValueError("Missing DR world location")
        at = 2 + (ident - 1) * 15
        x = min(max(number(towns, at + 6, 2) - 320, 0), width - 640)
        y = min(max(number(towns, at + 8, 2) - 240, 0), height - 480)
        crop = b"".join(rgba[((y + row) * width + x) * 4:((y + row) * width + x + 640) * 4]
                        for row in range(480))
        (destination / f"{ident}.png").write_bytes(images.png(640, 480, crop))


def opening_stage(stage):
    for unit in stage["units"]:
        unit["source_record"][45] = 1
        unit["source_record"][46] = 0
    for event in stage["events"]:
        if event["source"]["type"] in (16, 17):
            flag, *roles = event["source"]["operands"]
            event.update(flag_event(6, 2 if event["source"]["type"] == 16 else 3,
                                    flag, roles, event["lines"]))
    return stage


def campaign_stage(stage, item_base=0):
    for event in stage["events"]:
        kind = event["source"]["type"]
        flag, subject, value, _ = event["source"]["operands"]
        completion = event["completion_flag"]
        if kind == 10:
            event.update(flag_event(5, 0, flag, lines=event["lines"]))
        elif kind in (11, 12):
            event.update(flag_event(5, kind - 10, flag, lines=event["lines"]))
        elif kind in (13, 14):
            event.update(flag_event(5, kind - 10, flag, lines=event["lines"]))
        elif kind in (22, 23) and subject in (1, 2):
            condition = 13 + (kind - 22) * 2 + subject - 1
            event.update(flag_event(11, condition, flag, (value,), event["lines"]))
        elif kind == 15:
            event.update(flag_event(9, 6, flag, (subject,), event["lines"]))
        elif kind == 28 and subject == 1 and value == 7:
            event.update(flag_event(13, 4, flag, (30,), event["lines"]))
        elif kind == 28 and subject == 1 and value in (8, 9, 10):
            event.update(flag_event(13, 4, flag, (31 + value - 8,), event["lines"]))
        elif kind == 34 and subject in (9, 10):
            event.update(flag_event(13, 3, flag,
                                    (34 + subject - 9, value, event["source"]["operands"][3]), event["lines"]))
        elif kind == 33 and subject in (1, 2):
            event.update(flag_event(13, subject, flag, (value,), event["lines"]))
        elif kind == 29:
            event.update(flag_event(12, 30, flag, event["source"]["operands"][1:], event["lines"]))
        elif kind == 28 and subject == 2 and value in (5, 6, 8):
            event.update(flag_event(13, 5, flag, ({5: 36, 6: 37, 8: 31}[value],), event["lines"]))
        elif kind == 35 and subject in (5, 8, 22):
            event.update(flag_event(13, 6, flag,
                                    ({5: 41, 8: 38, 22: 39}[subject], value, event["source"]["operands"][3]), event["lines"]))
        elif kind in (16, 17):
            event.update(flag_event(6, 2 if kind == 16 else 3,
                                    flag, event["source"]["operands"][1:], event["lines"]))
        elif kind == 4 and flag in (1, 2, 3, 4):
            event.update(flag_event(3, {1: 7, 2: 2, 3: 5, 4: 6}[flag], subject, (value,), event["lines"]))
        elif kind == 5:
            event.update(flag_event(17, 0, flag, (subject, value), event["lines"]))
        elif kind == 19 and value == 1:
            event.update(flag_event(12, 31, flag, (subject,), event["lines"]))
        elif kind == 19 and value == 12:
            event.update(flag_event(12, 32, flag, (subject, event["source"]["operands"][3]), event["lines"]))
        elif kind == 19 and value == 11:
            event.update(flag_event(12, 33, flag, (subject,), event["lines"]))
        elif kind == 19 and value in (10, 16):
            condition = 22 if value == 10 else 25
            event.update(flag_event(12, condition, flag,
                                    (subject, 0, event["source"]["operands"][3]), event["lines"]))
        elif kind == 19 and value == 9:
            event.update(flag_event(12, 29, flag, (subject,), event["lines"]))
        elif kind == 19 and value == 15:
            event.update(flag_event(12, 34, flag,
                                    (subject, event["source"]["operands"][3]), event["lines"]))
        elif kind == 31 and flag in (1, 2, 3, 4):
            # DR 6E673: mode, then up to three flag operands; NE9 uses an explicit gate.
            operands = event["source"]["operands"][1:]
            gate = next((operand for operand in operands if 1 <= operand <= 60), None)
            if gate is None:
                raise ValueError("Combined flag event has no valid operand")
            condition = flag if flag <= 2 else flag + 4
            event.update(flag_event(9, condition, gate if flag <= 2 else 0,
                                    operands, event["lines"]))
        elif kind == 24:
            event.update(flag_event(9, 5, flag, event["source"]["operands"][1:], event["lines"]))
        elif kind == 25 and subject == 5:
            event.update(flag_event(11, 9, flag, (value,), event["lines"]))
        elif kind == 25 and subject == 6:
            event.update(flag_event(21, 4, flag, (value,), event["lines"]))
        elif kind == 21:
            event.update(flag_event(21, 0, flag, (subject + item_base,), event["lines"]))
        elif kind == 25 and subject in (1, 3, 7):
            condition = {1: 1, 3: 2, 7: 3}[subject]
            event.update(flag_event(21, condition, flag,
                                    (event["source"]["operands"][3] + item_base,), event["lines"]))
        elif kind == 25 and subject in (2, 4, 8):
            condition = {2: 18, 4: 19, 8: 20}[subject]
            event.update(flag_event(11, condition, flag,
                                    (value, event["source"]["operands"][3] + item_base), event["lines"]))
        elif kind == 26:
            event.update(flag_event(19, 0, flag, lines=event["lines"]))
        elif kind == 27 and subject in (1, 2, 3, 4, 5):
            condition = {1: 0, 2: 9, 3: 3, 4: 10, 5: 4}[subject]
            event.update(flag_event(8, condition, flag,
                                    event["source"]["operands"][2:], event["lines"]))
        elif kind == 27 and subject == 6:
            event.update(flag_event(8, 11, flag,
                                    event["source"]["operands"][2:], event["lines"]))
        elif kind == 32 and value in (1, 2, 3):
            event.update(flag_event(11, 17, flag, (subject, value), event["lines"]))
        elif kind == 30 and 1 <= subject <= 6:
            event.update(flag_event(20, 0, flag, (subject, value), event["lines"]))
        event["completion_flag"] = completion
    return stage


def convert(ne, exported, output, source=None, ffmpeg=None):
    if output.exists():
        raise ValueError("Output must be a new directory; existing content is never overwritten")
    load = lambda name: json.loads((exported / name).read_text(encoding="utf-8"))
    stage = load("stage-1.json")
    classes = load("classes.json")
    class_base = classes["base_class_count"]
    if source is None:
        raise ValueError("Original DR --source is required for growth and promotion conversion")
    growth = read_growth(source)
    subtitles, opening_dat = opening_resources(source)
    story101 = opening_stage(load("stage-101.json"))
    story102 = opening_stage(load("stage-102.json"))
    story102["events"].append(flag_event(13, 3, 13, (29, 4, 4)))
    intro = dict(story101)
    intro["source_header"] = list(story101["source_header"])
    intro["source_header"][12] = 101
    intro["briefing"] = ""
    intro["events"] = [flag_event(13, 4, 1, (24,)), flag_event(13, 4, 1, (25,))]
    intro["events"] += [flag_event(13, 3, 1, (26 + i, i + 1, 2)) for i in range(3)]
    converted_stages = {1: stage, 101: story101, 102: story102, 103: intro}
    pending_stages = {}
    for ident in range(2, 101):
        candidate = campaign_stage(load(f"stage-{ident}.json"), load("items.json")["base_item_count"])
        missing = [event["source"] for event in candidate["events"] if "type" not in event]
        if missing:
            pending_stages[ident] = missing
        else:
            script(candidate["events"])
            converted_stages[ident] = candidate
    # DR's next-stage roster changes these first-battle NPCs to player control.
    # NE retains army records, so publish the change through ordinary 12/22 events.
    joined = []
    first_roles = {unit["id"]: unit for unit in stage["units"] if unit["id"]}
    for unit in converted_stages[78]["units"]:
        prior = first_roles.get(unit["id"])
        if prior and prior["behavior"] == 4 and unit["behavior"] == 0:
            joined.append(flag_event(12, 22, 19, (unit["id"],)))
    converted_stages[78]["events"][2:2] = joined
    for ident, converted in converted_stages.items():
        converted["rewards"] = stage_rewards(source, min(ident, 102), load("items.json")["base_item_count"]) if ident != 103 else []
    source_palette = (source / "SUPER2.PAL").read_bytes()
    source_dat = (source / "SUPER2.DAT").read_bytes()
    source_cels = number(source_palette, 768, 2) - 56
    source_bins = number(source_palette, 770, 2) - 11
    movie_entry = 774 + (source_cels + source_bins + 14) * 8
    movie_offset = number(source_palette, movie_entry) - 22
    movie_size = number(source_palette, movie_entry + 4) - 22
    if movie_offset < 0 or movie_size < 128 or movie_offset + movie_size > len(source_dat):
        raise ValueError("Invalid DR stage-78 movie extent")
    opening_dat[30] = source_dat[movie_offset:movie_offset + movie_size]
    for movie, target in ((5, 36), (6, 37)):
        ident = movie + 8
        entry = 774 + (source_cels + source_bins + ident - 1) * 8
        offset = number(source_palette, entry) - ident - 7
        size = number(source_palette, entry + 4) - ident - 7
        if offset < 0 or size < 128 or offset + size > len(source_dat):
            raise ValueError("Invalid DR deferred movie extent")
        opening_dat[target] = source_dat[offset:offset + size]
    for movie in (8, 9, 10):
        ident = movie + 8
        entry = 774 + (source_cels + source_bins + ident - 1) * 8
        offset = number(source_palette, entry) - (ident + 7)
        size = number(source_palette, entry + 4) - (ident + 7)
        if offset < 0 or size < 128 or offset + size > len(source_dat):
            raise ValueError(f"Invalid DR campaign movie {movie} extent")
        content = source_dat[offset:offset + size]
        if number(content, 4, 2) - 0x923 not in (0xAF11, 0xAF12):
            raise ValueError(f"Invalid DR campaign movie {movie} header")
        opening_dat[31 + movie - 8] = content
    for picture in (5, 6, 7, 8, 9, 10, 22):
        ident = picture + 30
        entry = 774 + (source_cels + source_bins + ident - 1) * 8
        offset = number(source_palette, entry) - (ident + 7)
        size = number(source_palette, entry + 4) - (ident + 7)
        if offset < 0 or size < 897 or offset + size > len(source_dat):
            raise ValueError(f"Invalid DR campaign picture {picture} extent")
        content = source_dat[offset:offset + size]
        if content[:4] != b"\x0a\x05\x01\x08" or content[-769] != 12:
            raise ValueError(f"Invalid DR campaign picture {picture} header/palette")
        target = {5: 21, 6: 22, 7: 23, 8: 38, 9: 34, 10: 35, 22: 39}[picture]
        opening_dat[target] = content
    opening_dat[41] = b"S2NESL01" + struct.pack("<7H", 3, 21, 500, 22, 500, 23, 0)
    palette = bytearray((ne / "SUPERSP.PAL").read_bytes())
    binary = bytearray((ne / "SUPERSP.BIN").read_bytes())
    image_spec = importlib.util.spec_from_file_location("resource_images", Path(__file__).with_name("export-resource-images.py"))
    images = importlib.util.module_from_spec(image_spec)
    image_spec.loader.exec_module(images)
    towns, world, markers, world_png = world_resources(source, number((ne / "ITEMSP.BIN").read_bytes(), 0, 2), images)
    put(palette, 872, len(binary) + 14)
    put(palette, 876, len(towns) + 14)
    binary.extend(towns)
    opening_dat[11] = world
    native_dat = unpack_primary((ne / "SUPERSP.DAT").read_bytes())
    marker_at = 808 + sum(number(palette, 768 + i * 4, 2) - bias for i, bias in enumerate((56, 11))) * 8 + 6 * 8
    marker_offset, marker_size = number(palette, marker_at) - 14, number(palette, marker_at + 4) - 14
    world_at = marker_at + 4 * 8
    world_offset, world_size = number(palette, world_at) - 18, number(palette, world_at + 4) - 18
    overlay_palette = bytes(value >> 2 for value in native_dat[world_offset:world_offset + world_size][-768:])
    opening_dat[7] = merge_world_markers(native_dat[marker_offset:marker_offset + marker_size], markers,
                                         (source / "SUPER2.PAL").read_bytes(), overlay_palette, images)
    start = number(palette, 848) - 11
    length = number(palette, 852) - 11
    stages = bytearray(binary[start:start + length])
    for ident, converted_stage in converted_stages.items():
        header, data = stage_record(converted_stage, class_base)
        put(header, 0, len(stages))
        stages[2 + (ident - 1) * 30:2 + ident * 30] = header
        stages.extend(data)
    put(palette, 848, len(binary) + 11)
    put(palette, 852, len(stages) + 11)
    binary.extend(stages)
    put(palette, 864, len(binary) + 13)
    put(palette, 868, len(subtitles) + 13)
    binary.extend(subtitles)
    sound_entry = 848 + 16 * 8
    sound_offset = number(palette, sound_entry) - 27
    sound_size = number(palette, sound_entry + 4) - 27
    sounds = merge_script_sounds(source, binary[sound_offset:sound_offset + sound_size])
    put(palette, sound_entry, len(binary) + 27)
    put(palette, sound_entry + 4, len(sounds) + 27)
    binary.extend(sounds)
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
    original_group = number(palette, 824) - 58
    original_count = number(cel, original_group, 2)
    portrait_count = number(portraits, 0, 2)
    portrait_records = []
    for index in range(max(original_count, portrait_count)):
        archive, group = (portraits, 0) if index < portrait_count else (cel, original_group)
        entry = group + 2 + index * 8
        offset, length = number(archive, entry), number(archive, entry + 4)
        if group + offset + length > len(archive):
            raise ValueError("Invalid portrait extent")
        portrait_records.append(archive[group + offset:group + offset + length])
    portraits = table(portrait_records)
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
        records.extend(class_record(entry))
        first = len(action_data) // 23
        for action in actions[entry["action_start"]:entry["action_start"] + entry["action_count"]]:
            record = bytes(action["ne_record"])
            if record[0] == 3:
                continue
            if record[0] == 2:
                action_data.extend(bytes([41]) + record[1:])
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
        items.extend(item_record(entry))
    put(items, 0, item_count + len(item_json["records"]), 2)
    item_icons(cel, palette, source, item_json["records"])

    map_pal = (exported / "map-resources.pal").read_bytes()
    map_prg = (exported / "map-resources.prg").read_bytes()
    groups = []
    for i in range(8):
        offset = number(map_pal, 1320 + i * 8) - 10 - i
        size = number(map_pal, 1324 + i * 8) - 10 - i
        if offset + size > len(map_prg):
            raise ValueError("Truncated exported PRG group")
        groups.append(map_prg[offset:offset + size])
    groups[5] = fix_first_map_mage_hat(groups[5])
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
            entry = movement if i == 5 else opening_dat.get(i + 1, original[offset:offset + size])
            if i == 2:
                entry = item_help(source, entry, item_count)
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
              "converted_stages": sorted(converted_stages),
              "pending_stage_events": pending_stages,
              "unconverted_stages_blocked": True,
              "continuation": {"first_battle_next": 78, "movie": 30, "routes": [2, 12],
                               "unavailable_routes": [ident for ident in (2, 12) if ident not in converted_stages]},
              "blockers": ["Skill bits require semantic conversion",
                           "DR victory/defeat and next-stage semantics are not certified",
                           "Map tiles and unit sprites still include DR images",
                           "Unmapped events remain in pending_stage_events; those stages are not published"],
              "opening": {"entry_stage": 103, "movies": [24, 25], "subtitle_pages": 4,
                          "story_stages": [101, 102], "first_battle": 1}}
    if growth:
        report["growth_source"] = {"classes": growth["class_count"], "levels": 10,
                                   "layout": "10 x 18-byte level increments, then 50-byte baseline per class",
                                   "converted_to_ne_formula": True,
                                   "policy": "NE deterministic formula: rounded ten-level mean per attribute; not DR-exact"}
    output.mkdir(parents=True)
    if ffmpeg is None:
        ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        raise ValueError("ffmpeg is required to convert the DR CD audio tracks")
    music_output = output / "MP3"
    music_output.mkdir()
    for track in range(2, 16):
        audio = source / "CD" / f"Track{track:02}.ogg"
        subprocess.run([str(ffmpeg), "-nostdin", "-v", "error", "-i", str(audio),
                        "-codec:a", "libmp3lame", "-q:a", "2",
                        str(music_output / f"SUPERSP_A{track:02}.mp3")], check=True)
    report["music"] = {"tracks": 14, "source": "CD/Track02.ogg..Track15.ogg",
                       "mapping": "DR CD id + first audio track; NE primary A02..A15"}
    for name, content in outputs.items():
        (output / name).write_bytes(content)
    inventories = {ident: [unit["runtime_inventory"] for unit in stage["units"]]
                   for ident, stage in converted_stages.items()}
    export_stages(output, sorted(converted_stages), inventories)
    (output / "SCRIPT_EFFECTS.BIN").write_bytes(script_visuals(source))
    portrait_output = output / "texture" / "portraits"
    portrait_output.mkdir(parents=True)
    for png in (exported / "portraits").glob("*.png"):
        shutil.copyfile(png, portrait_output / png.name)
    image_spec = importlib.util.spec_from_file_location("resource_images", Path(__file__).with_name("export-resource-images.py"))
    images = importlib.util.module_from_spec(image_spec)
    image_spec.loader.exec_module(images)
    world_output = output / "texture" / "worldmap"
    world_output.mkdir(parents=True, exist_ok=True)
    (world_output / "11.png").write_bytes(world_png)
    export_briefing_backgrounds(source, output, converted_stages, images)
    picture_output = output / "texture" / "ending"
    picture_output.mkdir()
    for ident in (21, 22, 23, *range(26, 30), 34, 35, 38, 39):
        width, height, rgba = images.decode_pcx(opening_dat[ident], palette, True)
        (picture_output / f"{ident}.png").write_bytes(images.png(width, height, rgba))
    ending_spec = importlib.util.spec_from_file_location("dr_endings", Path(__file__).with_name("export-dr-endings.py"))
    endings = importlib.util.module_from_spec(ending_spec)
    ending_spec.loader.exec_module(endings)
    endings.export(source, output)
    (output / "conversion-report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    (output / "content.json").write_text(json.dumps({"script_statistics": read_script_statistics(source), "victory_script_statistic_increment": struct.unpack_from("<b", read_script_configuration(source), 0x59)[0], "entry_stage": 103, "protagonist_id": 1, "fresh_stages": [1], "available_stages": sorted(converted_stages), "name": "DR", "scope": "partial campaign playtest"}) + "\n", encoding="utf-8")
    if growth:
        (output / "growth-source.json").write_text(json.dumps(growth, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ne", required=True, type=Path)
    parser.add_argument("--exported", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--source", type=Path, help="Original DR files for checked growth extraction")
    parser.add_argument("--ffmpeg", type=Path, help="ffmpeg executable for CD audio conversion")
    args = parser.parse_args()
    convert(args.ne.resolve(), args.exported.resolve(), args.output.resolve(), args.source.resolve() if args.source else None, args.ffmpeg)
