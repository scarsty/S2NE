"""Repair the NE-class DR trial's equipment tables without changing save IDs.

Exact-name, same-slot NE equipment supplies the NE category mask only. DR-only
items translate their original equipment categories, never movement categories.
Identity, gender, morality, statistics and actions remain untouched.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct

ROOT = Path(__file__).resolve().parents[2]

# DR's martial, thief, caster and hero lines split into additional NE families.
# Categories 9..16 retain their source monster meaning except hawk warriors (9),
# whose sword/axe equipment belongs to NE's warrior family.
CATEGORIES = {
    1: (1, 18, 21), 2: (2, 18), 3: (3, 17), 4: (4, 23),
    5: (5,), 6: (6, 19, 20), 7: (7,), 8: (8, 17), 9: (1,),
    10: (5, 10), 11: (11, 22), 12: (12,), 13: (13,),
    14: (14,), 15: (15,), 16: (16,),
}


def number(data, offset, size=4):
    return int.from_bytes(data[offset:offset + size], 'little')


def name(record):
    return bytes(record[2:14]).split(b'\0')[0]


def repair(kinds, items, ne_items, classes, entries, aliases):
    kinds, items = bytearray(kinds), bytearray(items)
    class_count = number(kinds, 4, 2)
    base = number(kinds, 18)
    if class_count != 252 or number(items, 0, 2) != 557:
        raise ValueError('Expected the 252-class / 557-item NE-class DR trial')
    if number(ne_items, 0, 2) != 302 or items[2:2 + 302 * 38] != ne_items[2:2 + 302 * 38]:
        raise ValueError('NE equipment baseline mismatch')
    if len(classes) != 162 or len(entries) != 255:
        raise ValueError('DR source directory mismatch')
    changes = []
    for entry in classes:
        ident = entry['source_id']
        if str(ident) in aliases or ident in aliases:
            continue
        category = entry['source_record'][17]
        # Keep the original DR-only line, with a canonical NE equipment family.
        target = CATEGORIES[category][0]
        at = base + (ident - 1) * 37 + 17
        if kinds[at] != target:
            changes.append({'class': ident, 'old_category': kinds[at], 'category': target})
        kinds[at] = target

    lookup = {}
    for i in range(302):
        record = ne_items[2 + i * 38:2 + (i + 1) * 38]
        lookup.setdefault((name(record), record[14]), set()).add(number(record, 31))
    actions = {}
    table = number(kinds, 30)
    for i in range(class_count):
        category = kinds[base + i * 37 + 17]
        first, count = struct.unpack_from('<HH', kinds, table + i * 4)
        actions.setdefault(category, set()).update(
            kinds[table + class_count * 4 + (first + j) * 23] for j in range(count))
    item_report = []
    for entry in entries:
        source = entry['source_record']
        ident = entry['id']
        at = 2 + (ident - 1) * 38
        if items[at:at + 14] != bytes(entry['ne_record'][:14]):
            raise ValueError(f'DR item identity mismatch: {ident}')
        source_mask = number(source, 27, 2)
        candidates = lookup.get((name(source), source[14]), set())
        if len(candidates) == 1:
            mask = next(iter(candidates))
            method = 'exact-name-slot-ne-mask'
        else:
            mask = 0
            for category, targets in CATEGORIES.items():
                if source_mask & (1 << (category - 1)):
                    for target in targets:
                        mask |= 1 << (target - 1)
            # Ordinary NE physical actions are weapon type +1. Do not grant a
            # bow to a hero merely because an old DR monster bit shared a value.
            if 1 <= source[14] <= 6:
                for category in range(1, 33):
                    if source[14] + 1 not in actions.get(category, set()):
                        mask &= ~(1 << (category - 1))
            method = 'source-equipment-category-and-actions'
        old = number(items, at + 31)
        items[at + 31:at + 35] = mask.to_bytes(4, 'little')
        item_report.append({'id': ident, 'source_id': entry['source_id'],
                            'name': name(source).decode('cp950'), 'method': method,
                            'source_mask': source_mask, 'old_mask': old, 'mask': mask})
    return kinds, items, {'classes': changes, 'items': item_report}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT)
    args = parser.parse_args()
    root = args.root
    load = lambda path: json.loads(path.read_text(encoding='utf-8'))
    mapping_path = root / 'S2NE/out/dr-controls-portraits-backup/class-report.json'
    if not mapping_path.exists():
        mapping_path = root / 'S2NE/out/dr-before-ne-class-trial/report.json'
    mapping = load(mapping_path)
    classes = load(root / 'json/dr/classes.json')['records']
    entries = load(root / 'json/dr/items.json')['records']
    old = {n: (root / 'dr' / n).read_bytes() for n in ('KINDSP.BIN', 'ITEMSP.BIN')}
    kinds, items, report = repair(old['KINDSP.BIN'], old['ITEMSP.BIN'],
                                  (root / 'ITEMSP.BIN').read_bytes(), classes, entries, mapping['aliases'])
    outputs = {'KINDSP.BIN': kinds, 'ITEMSP.BIN': items}
    again = repair(kinds, items, (root / 'ITEMSP.BIN').read_bytes(), classes, entries, mapping['aliases'])
    if again[:2] != (kinds, items):
        raise RuntimeError('Repair is not idempotent')
    backup = root / 'S2NE/out/dr-equipment-mask-backup'
    backup.mkdir(exist_ok=True)
    for filename, data in old.items():
        if not (backup / filename).exists():
            (backup / filename).write_bytes(data)
    _, _, report = repair((backup / 'KINDSP.BIN').read_bytes(),
                           (backup / 'ITEMSP.BIN').read_bytes(),
                           (root / 'ITEMSP.BIN').read_bytes(), classes, entries, mapping['aliases'])
    digest = lambda data: hashlib.sha256(data).hexdigest()
    report['sha256_before'] = {n: digest((backup / n).read_bytes()) for n in old}
    report['sha256_after'] = {n: digest(v) for n, v in outputs.items()}
    report['save_policy'] = 'No saves rewritten; class IDs, item IDs and all non-mask item bytes preserved.'
    for filename, data in outputs.items():
        if data != old[filename]:
            (root / 'dr' / filename).write_bytes(data)
        if (root / 'dr' / filename).read_bytes() != data:
            raise RuntimeError(f'Deployment verification failed: {filename}')
    (backup / 'deployment-report.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
    print(f'Repaired {len(report["classes"])} class categories; '
          f'{sum(e["old_mask"] != e["mask"] for e in report["items"])} item masks. '
          f'Idempotence and deployed bytes verified. Report: {backup}')


if __name__ == '__main__':
    main()
