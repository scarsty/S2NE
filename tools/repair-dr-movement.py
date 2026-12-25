"""Repair caster movement in the deployed 336-class DR KINDSP.BIN."""
import argparse
from importlib import import_module
import json
from pathlib import Path

cv = import_module('convert-dr-content')
ROOT = Path(__file__).resolve().parents[2]


def repair(kinds, source):
    result = bytearray(kinds)
    base = cv.number(kinds, 18)
    if (len(kinds) < 34 or cv.number(kinds, 4, 2) != 336 or cv.number(kinds, 22, 2) != 336
            or not 34 <= base <= len(kinds) - 336 * 37 or len(source) != 162):
        raise ValueError('Expected the deployed 336-class DR resource and original class export')

    def record_offset(ident):
        return base + (ident - 1) * 37

    changed = []
    for ident, entry in enumerate(source, 1):
        primary = record_offset(ident)
        original = entry['source_record']
        if entry['source_id'] != ident or kinds[primary:primary + 16] != bytes(original[:16]):
            raise ValueError(f'DR class identity mismatch: {ident}')
        if original[17] not in (6, 7):
            continue
        expected = cv.class_record(entry)[18]
        # The deployed migration retained copies of DR 1–67 at 253–319 for old saves.
        slots = (ident, ident + 252) if ident <= 67 else (ident,)
        for slot in slots:
            offset = record_offset(slot)
            if (kinds[offset:offset + 18] != kinds[primary:primary + 18]
                    or kinds[offset + 19:offset + 37] != kinds[primary + 19:primary + 37]):
                raise ValueError(f'DR legacy class identity mismatch: {slot}')
            if kinds[offset + 18] not in (original[17], expected):
                raise ValueError(f'Unexpected movement for DR class {slot}: {kinds[offset + 18]}')
            if kinds[offset + 18] != expected:
                result[offset + 18] = expected
                changed.append(slot)
    return result, sorted(changed)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT)
    parser.add_argument('--apply', action='store_true', help='write KINDSP.BIN; otherwise check only')
    parser.add_argument('--classes', type=Path, help='path to the original DR classes.json export')
    args = parser.parse_args()
    path = args.root / 'dr' / 'KINDSP.BIN'
    source_path = args.classes or args.root / 'S2NE' / 'analysis' / 'content-imports' / 'dr' / 'legacy-preview' / 'classes.json'
    if not source_path.is_file() and args.classes is None:
        source_path = args.root / 'dr' / 'legacy-preview' / 'classes.json'
        if not source_path.is_file():
            source_path = args.root / 'json' / 'dr' / 'classes.json'
    source = json.loads(source_path.read_text(encoding='utf-8-sig'))['records']
    fixed, changed = repair(path.read_bytes(), source)
    if not changed:
        print('DR caster movement: up to date')
        return 0
    if args.apply:
        path.write_bytes(fixed)
        print(f'Corrected DR movement for {len(changed)} class slots: {changed}')
        return 0
    print(f'DR movement needs correction in {len(changed)} class slots (use --apply): {changed}')
    return 1


if __name__ == '__main__':
    raise SystemExit(main())
