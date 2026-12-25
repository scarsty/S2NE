"""Stage a DR class migration without modifying live resources or saves."""
import argparse
import importlib
import json
from pathlib import Path
import struct
import xml.etree.ElementTree as ET
from zipfile import ZipFile

from dr_stage_json import stage_input_directory


cv = importlib.import_module('convert-dr-content')
equipment = importlib.import_module('repair-dr-equipment')
world = importlib.import_module('repair-dr-worldmap')
packer = importlib.import_module('pack_resources')
num, put = cv.number, cv.put


def load(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def workbook(path):
    ns = '{http://schemas.openxmlformats.org/spreadsheetml/2006/main}'
    with ZipFile(path) as archive:
        strings = [''.join(t.text or '' for t in si.iter(ns + 't'))
                   for si in ET.fromstring(archive.read('xl/sharedStrings.xml'))]
        rows = ET.fromstring(archive.read('xl/worksheets/sheet1.xml')).iter(ns + 'row')
        next(rows)
        explicit, excluded = set(), set()
        for row in rows:
            fields = {}
            for cell in row:
                value = cell.findtext(ns + 'v', '')
                if cell.get('t') == 's':
                    value = strings[int(value)]
                elif cell.get('t') == 'inlineStr':
                    value = ''.join(t.text or '' for t in cell.iter(ns + 't'))
                fields[cell.attrib['r'].rstrip('0123456789')] = value.strip()
            if not fields.get('C') and not fields.get('D'):
                continue
            dr = int(fields['A'])
            if fields.get('C'):
                explicit.add((dr, int(fields['C'])))
            elif '不要设定互转' in fields['D']:
                excluded.add(dr)
            else:
                raise ValueError(f'Unrecognized workbook row {row.attrib["r"]}')
    if any(dr in excluded for dr, _ in explicit):
        raise ValueError('Workbook both allows and excludes a DR class')
    return explicit, excluded


def records(data):
    count = num(data, 4, 2)
    base, branches, actions = (num(data, p) for p in (18, 0, 30))
    for i in range(count):
        first, length = struct.unpack_from('<HH', data, actions + i * 4)
        start = actions + count * 4 + first * 23
        yield (data[base + i * 37:base + (i + 1) * 37],
               data[branches + i * 8:branches + (i + 1) * 8], data[start:start + length * 23])


def growth_rows(binary, pal, count):
    base = num(pal, 904) - 16
    return [(binary[base + i * 108:base + (i + 1) * 108],
             binary[base + count * 108 + i * 50:base + count * 108 + (i + 1) * 50]) for i in range(count)]


def sprite_rows(group):
    count = num(group, 0, 2)
    base = 2 + count * 8
    return [(group[2 + i * 8:2 + (i + 1) * 8], group[base + i * 200:base + (i + 1) * 200]) for i in range(count)]


def name(record):
    return bytes(record[:14]).split(b'\0')[0].decode('cp950').strip()


def cross_promotion_pairs(source, ne_kinds, explicit, excluded):
    same_name = {(entry['source_id'], i) for entry in source for i, (record, _, _) in enumerate(ne_kinds, 1)
                 if entry['source_id'] not in excluded and entry['name'] == name(record)}
    # Original personal chains, Xiaoling's apprentice entry, and Wushuang's fixed queen class.
    personal = set(range(68, 100)) | {148, 152}
    disabled = {(d, n) for d, n in same_name - explicit if d in personal}
    disabled |= {(83, 133), (152, 92), (2, 37), (55, 33), (91, 24)}
    disabled |= {(d, n) for d, n in same_name | explicit if d == 95 or n == 35}
    # The princess correction and master/jester pair were explicitly requested separately.
    return ((same_name | explicit) - disabled) | {(83, 79), (95, 127), (124, 72)}, disabled


def rebuild(root, output):
    dr, ne = root / 'dr', root / 'ne'
    archive = root / 'S2NE' / 'analysis' / 'content-imports' / 'dr'
    original = archive / 'legacy-preview'
    if not original.is_dir():
        original = dr / 'legacy-preview'
    if not original.is_dir():
        original = root / 'json/dr'
    if not ne.is_dir():
        ne = root
    live = {file: (dr / file).read_bytes() for file in ('KINDSP.BIN', 'SUPERSP.PAL', 'SUPERSP.BIN', 'SUPERSP.PRG', 'SUPERSP.DAT')}
    kinds, pal, binary = (bytearray(live[key]) for key in ('KINDSP.BIN', 'SUPERSP.PAL', 'SUPERSP.BIN'))
    manifest = load(dr / 'content.json')
    old_npc = {int(k): v for k, v in manifest['npc_classes'].items()}
    previous = load(root / 'S2NE/out/dr-controls-portraits-backup/class-report.json')
    ne_ids = {int(k): v for k, v in previous['ne_to_runtime'].items()}
    old_count = num(kinds, 4, 2)
    source = load(original / 'classes.json')['records']
    dr_count = len(source)
    if old_count != 319 or dr_count != 162 or sorted(ne_ids.values()) != list(range(163, 253)):
        raise ValueError('Unexpected initial DR layout; use unmodified migration inputs')
    ne_kinds = list(records((ne / 'KINDSP.BIN').read_bytes()))
    explicit, excluded = workbook(root / '复仇北方互转表.xlsx')
    pairs, disabled = cross_promotion_pairs(source, ne_kinds, explicit, excluded)
    if any(not 1 <= d <= dr_count or not 1 <= n <= len(ne_kinds) for d, n in pairs):
        raise ValueError('Workbook references a missing class')
    # Keep IDs for the formerly paired classes so saved promotions remain loadable.
    for n in sorted({n for _, n in pairs | disabled} - ne_ids.keys()):
        ne_ids[n] = old_count + 1 + sum(v > old_count for v in ne_ids.values())
    total = max(ne_ids.values())
    class_rows = list(records(kinds)) + [None] * (total - old_count)
    growth = growth_rows(binary, pal, old_count) + [None] * (total - old_count)
    ne_pal = (ne / 'SUPERSP.PAL').read_bytes()
    ne_growth = growth_rows((ne / 'SUPERSP.BIN').read_bytes(), ne_pal, len(ne_kinds))
    prg = cv.unpack_primary(live['SUPERSP.PRG'])
    groups = [prg[at:at + size] for at, size in world.spans(live['SUPERSP.PRG'], 0)]
    sprites = sprite_rows(groups[0]) + [None] * (total - old_count)
    source_pal = (original / 'map-resources.pal').read_bytes()
    source_prg = (original / 'map-resources.prg').read_bytes()
    at = num(source_pal, 1320) - 10
    dr_sprites = sprite_rows(source_prg[at:at + num(source_pal, 1324) - 10])[-dr_count:]
    ne_prg = cv.unpack_primary((ne / 'SUPERSP.PRG').read_bytes())
    at = num(ne_pal, 1320) - 10
    ne_sprites = sprite_rows(ne_prg[at:at + num(ne_pal, 1324) - 10])
    original_frame_count = num(source_prg, num(source_pal, 1328) - 11, 2)
    if original_frame_count + num(ne_prg, num(ne_pal, 1328) - 11, 2) != num(groups[1], 0, 2):
        raise ValueError('DR/NE frame banks no longer match current archive')
    promotion_ids = {entry['id']: entry['source_id'] for entry in source}
    actions = load(original / 'actions.json')['records']
    growth_file = archive / 'growth-source.json'
    dr_growth = load(growth_file if growth_file.is_file() else dr / 'growth-source.json')['records']
    for entry, original_sprite, row in zip(source, dr_sprites, dr_growth, strict=True):
        i = entry['source_id'] - 1
        record = cv.class_record(entry)
        record[17] = equipment.CATEGORIES[entry['source_record'][17]][0]
        action_data = bytearray()
        for action in actions[entry['action_start']:entry['action_start'] + entry['action_count']]:
            raw = bytes(action['ne_record'])
            if raw[0] == 3:
                continue
            types = range(1, 8) if raw[0] in (1, 4) else ((41,) if raw[0] == 2 else (raw[0],))
            for action_type in types:
                action_data.extend(bytes([action_type]) + raw[1:])
        branches = bytes(promotion_ids[x] for x in entry['promotion_targets'])
        class_rows[i] = record, branches.ljust(8, b'\0'), action_data
        formula = b''.join(struct.pack('<6h', 0, 1, sum(level[a] for level in row['levels']), 10, 0, 0) for a in range(9))
        baseline = bytearray(row['baseline_record'])
        for offset in range(18, 28, 2):
            item = num(baseline, offset, 2)
            if item:
                put(baseline, offset, item + 302, 2)
        growth[i] = formula, baseline
        sprites[i] = original_sprite
    added_branches = []
    for n, dest in ne_ids.items():
        if dest <= old_count:
            continue
        record, branches, action_data = ne_kinds[n - 1]
        class_rows[dest - 1] = record, bytes(8), action_data
        added_branches.extend([dest, ne_ids[x]] for x in branches if x in ne_ids and x != n)
        growth[dest - 1] = ne_growth[n - 1]
        meta, motion = ne_sprites[n - 1]
        meta = bytearray(meta)
        put(meta, 2, num(meta, 2, 2) + original_frame_count, 2)
        sprites[dest - 1] = meta, motion
    # Keep old NPC slots valid for existing battle saves, but use original IDs for new rosters.
    for original_id, legacy in old_npc.items():
        class_rows[legacy - 1] = class_rows[original_id - 1][0], bytes(8), class_rows[original_id - 1][2]
        growth[legacy - 1] = growth[original_id - 1]
        sprites[legacy - 1] = sprites[original_id - 1]
    put(kinds, 18, len(kinds)); kinds.extend(b''.join(r[0] for r in class_rows))
    put(kinds, 0, len(kinds)); kinds.extend(b''.join(r[1] for r in class_rows))
    ranges, action_data = bytearray(), bytearray()
    for _, _, action in class_rows:
        ranges.extend(struct.pack('<HH', len(action_data) // 23, len(action) // 23)); action_data.extend(action)
    put(kinds, 30, len(kinds)); kinds.extend(ranges + action_data)
    put(kinds, 4, total, 2); put(kinds, 22, total, 2)
    table = struct.pack('<H', total) + b''.join(x[0] for x in growth) + b''.join(x[1] for x in growth)
    put(pal, 904, len(binary) + 18); put(pal, 908, len(table) + 18); binary.extend(table)
    groups[0] = struct.pack('<H', total) + b''.join(x[0] for x in sprites) + b''.join(x[1] for x in sprites)
    rebuilt, spans = bytearray(prg[:28]), []
    for i, group in enumerate(groups):
        spans.append((len(rebuilt), len(group)))
        put(pal, 1320 + i * 8, len(rebuilt) + 10 + i); put(pal, 1324 + i * 8, len(group) + 10 + i)
        rebuilt.extend(group)
    put(rebuilt, 0, len(rebuilt) - 28)

    terrain = [bytes(entry['ne_record']) for entry in load(original / 'terrain.json')['records']]
    fallback = {ne: min(d for d, n in pairs | disabled if n == ne) for ne in ne_ids if ne_ids[ne] > old_count}
    images = []
    for domain in range(2):
        raw = cv.unpack_primary(live['SUPERSP.DAT'], domain)
        image, extents = bytearray(raw[:28]), []
        for i, (offset, size) in enumerate(world.spans(live['SUPERSP.DAT'], domain)):
            data = raw[offset:offset + size]
            if i == 5:
                stride = num(data, 0, 2) * 3
                if any(len(row) != stride for row in terrain):
                    raise ValueError('DR terrain row size mismatch')
                rows = [data[6 + j * stride:6 + (j + 1) * stride] for j in range(old_count)]
                rows[:dr_count] = terrain
                for d, legacy in old_npc.items():
                    rows[legacy - 1] = terrain[d - 1]
                rows.extend(terrain[fallback[n] - 1] for n, v in sorted(ne_ids.items(), key=lambda p: p[1]) if v > old_count)
                data = data[:6] + b''.join(rows) + data[6 + old_count * stride:]
            extents.append((len(image), len(data))); image.extend(data)
        put(image, 0, len(image) - 28)
        directory = 808
        for group, bias in enumerate((56, 11, 8, 10, 20)):
            count = num(pal, 768 + group * 4, 2) - bias
            if group == (2 if domain == 0 else 4):
                for i, (offset, size) in enumerate(extents):
                    put(pal, directory + i * 8, offset + bias + i); put(pal, directory + i * 8 + 4, size + bias + i)
            directory += count * 8
        images.append((image, extents))
    for key in ('npc_classes', 'exact_name_player_classes', 'exact_name_all_roles', 'dr_original_character_classes', 'semantic_class_matches'):
        manifest.pop(key, None)
    manifest['cross_class_promotions'] = [[d, ne_ids[n]] for d, n in sorted(pairs)]
    manifest['cross_class_ne_ids'] = ne_ids
    manifest['imported_ne_promotions'] = added_branches
    dat = cv.bundle(pal, *images[0], packer.fnv, kind=1, secondary=images[1])
    packed = cv.bundle(pal, rebuilt, spans, packer.fnv)
    if cv.unpack_primary(packed) != rebuilt or any(cv.unpack_primary(dat, i) != images[i][0] for i in range(2)):
        raise ValueError('Resource bundle round trip failed')
    output.mkdir(parents=True, exist_ok=False)
    for key, data in {'KINDSP.BIN': kinds, 'SUPERSP.PAL': pal, 'SUPERSP.BIN': binary, 'SUPERSP.PRG': packed, 'SUPERSP.DAT': dat}.items():
        (output / key).write_bytes(data)
    (output / 'content.json').write_text(json.dumps(manifest, ensure_ascii=False) + '\n', encoding='utf-8')
    (output / 'stage').mkdir()
    stage_table = num(pal, 848) - 11
    restored = 0
    for file in sorted(stage_input_directory(dr).glob('stage-*.json')):
        stage = load(file)
        affected = [(i, u['record']) for i, u in enumerate(stage['units']) if num(bytes(u['record']), 16, 2) > dr_count]
        if not affected:
            continue
        roster = load(original / file.name)['units']
        stage_id = int(file.stem.removeprefix('stage-'))
        header = stage_table + 2 + (stage_id - 1) * 30
        roster_start = stage_table + num(binary, header) + num(binary, header + 26)
        for i, record in affected:
            if bytes(record[:2]) != bytes(roster[i]['source_record'][:2]):
                raise ValueError(f'Original roster mismatch: {file.name} slot {i}')
            offset = roster_start + i * 101 + 16
            if num(binary, offset, 2) != num(bytes(record), 16, 2):
                raise ValueError(f'Legacy roster mismatch: {file.name} slot {i}')
            put(binary, offset, roster[i]['appearance_source_id'], 2)
            record[16:18] = list(struct.pack('<H', roster[i]['appearance_source_id']))
            restored += 1
        (output / 'stage' / file.name).write_text(json.dumps(stage, ensure_ascii=False, separators=(',', ':')) + '\n', encoding='utf-8')
    (output / 'SUPERSP.BIN').write_bytes(binary)
    print(f'{dr_count} original DR classes; {len(pairs)} bidirectional pairs ({len(explicit & pairs)} from the workbook, {len(excluded)} workbook exclusions); {restored} restored roster entries')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    rebuild(args.root.resolve(), args.output.resolve())
