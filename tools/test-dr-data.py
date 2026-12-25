"""Source-backed regression checks for the surgical DR data correction.

For the retired 252-class scout regression, put the corrected resource snapshot
in S2NE/out/dr-data-corrections-backup/after-male-archer alongside the baseline.
"""
import json
import struct
import unittest
from importlib import import_module
from pathlib import Path
from importlib.util import spec_from_file_location, module_from_spec

ROOT = Path(__file__).resolve().parents[2]
DR = ROOT / 'dr'
DR_SOURCE = ROOT / 'S2NE/analysis/content-imports/dr/legacy-preview'
if not DR_SOURCE.is_dir():
    DR_SOURCE = DR / 'legacy-preview'
NE_KINDS = ROOT / 'ne/KINDSP.BIN'
spec = spec_from_file_location('converter', Path(__file__).with_name('convert-dr-content.py'))
cv = module_from_spec(spec)
spec.loader.exec_module(cv)


def original_classes():
    return json.loads((DR_SOURCE / 'classes.json').read_text(encoding='utf-8-sig'))['records']


class DataCorrections(unittest.TestCase):
    def require_external_files(self, *paths):
        missing = [str(path) for path in paths if not path.exists()]
        if missing:
            self.skipTest('External fixtures unavailable: ' + ', '.join(missing))

    def test_dr_bows_use_original_range_shape_and_distance(self):
        source = DR_SOURCE / 'items.json'
        installed = DR / 'ITEMSP.BIN'
        self.require_external_files(source, installed)
        entries = {entry['id']: entry for entry in json.loads(source.read_bytes())['records']}
        items = installed.read_bytes()
        for ident, shape, encoded_range in ((342, 2, 4), (349, 2, 6), (549, 1, 27), (550, 1, 26), (555, 2, 6)):
            with self.subTest(item=ident):
                converted = cv.item_record(entries[ident])
                at = 2 + (ident - 1) * 38
                self.assertEqual((converted[30], converted[16]), (shape, encoded_range))
                self.assertEqual((items[at + 30], items[at + 16]), (shape, encoded_range))

    def test_dr_cross_promotions_protect_personal_routes(self):
        restore = import_module('restore-dr-classes')
        source = original_classes()
        ne = list(restore.records(NE_KINDS.read_bytes()))
        explicit, excluded = restore.workbook(ROOT / '复仇北方互转表.xlsx')
        pairs, _ = restore.cross_promotion_pairs(source, ne, explicit, excluded)
        self.assertFalse(pairs & {(91, 24), (71, 59), (73, 52), (74, 64), (79, 58), (83, 133), (152, 92)})
        self.assertTrue({(71, 124), (74, 128), (79, 125), (83, 79), (95, 127), (98, 126), (124, 72), (32, 1)} <= pairs)
        manifest = restore.load(ROOT / 'dr/content.json')
        ne_ids = manifest['cross_class_ne_ids']
        self.assertEqual(manifest['cross_class_promotions'], [[d, ne_ids[str(n)]] for d, n in sorted(pairs)])

    def test_eagle_classes_use_flying_movement(self):
        classes = original_classes()
        kinds = (ROOT / 'dr/KINDSP.BIN').read_bytes()
        base = cv.number(kinds, 18)
        for ident in (84, 85, 86, 126, 127):
            self.assertEqual(cv.class_record(classes[ident - 1])[18], 6, ident)
            self.assertEqual(kinds[base + (ident - 1) * 37 + 18], 6, ident)
        self.assertEqual(cv.class_record(classes[27])[18], 10)  # Mounted flight is unchanged.
        ne = NE_KINDS.read_bytes()
        self.assertEqual(ne[cv.number(ne, 18) + 77 * 37 + 18], 9)  # NE mermaid remains aquatic.

    def test_caster_movement_matches_dr_source_and_legacy_slots(self):
        repair = import_module('repair-dr-movement')
        classes = original_classes()
        deployed = (ROOT / 'dr/KINDSP.BIN').read_bytes()
        base = cv.number(deployed, 18)

        def movement_at(ident):
            return base + (ident - 1) * 37 + 18

        for ident, expected in {20: 1, 51: 7, 58: 1, 60: 8, 74: 7, 75: 8, 102: 7}.items():
            with self.subTest(ident=ident):
                self.assertEqual(cv.class_record(classes[ident - 1])[18], expected)
                self.assertEqual(deployed[movement_at(ident)], expected)
                if ident <= 67:
                    self.assertEqual(deployed[movement_at(ident + 252)], expected)

        corrupted = bytearray(deployed)
        for ident, movement in {20: 7, 58: 6, 60: 6, 272: 7, 310: 6, 312: 6}.items():
            corrupted[movement_at(ident)] = movement
        repaired, changed = repair.repair(corrupted, classes)
        self.assertEqual(changed, [20, 58, 60, 272, 310, 312])
        self.assertEqual(repaired, deployed)
        self.assertEqual(repair.repair(repaired, classes), (deployed, []))

    def deployed_loot(self):
        pal = (DR / 'SUPERSP.PAL').read_bytes()
        binary = (DR / 'SUPERSP.BIN').read_bytes()
        base = cv.number(pal, 848) - 11
        for ident in json.loads((DR / 'content.json').read_text(encoding='utf-8'))['available_stages']:
            if ident > 102:
                continue
            h = base + 2 + (ident - 1) * 30
            data = base + cv.number(binary, h)
            cursor = data + binary[h + 25] * 4
            actual = []
            for j in range(binary[h + 25]):
                kind, count = struct.unpack_from('<HH', binary, data + j * 4)
                if kind == 5:
                    actual = list(struct.unpack_from(f'<{count}H', binary, cursor))
                cursor += count * 2
            yield ident, actual

    def test_loot_original_bigmap_and_runtime(self):
        source = ROOT.parent / 'S2DR-workspace'
        self.require_external_files(source / 'SUPER2.PAL', source / 'SUPER2.BIN')
        self.assertEqual(cv.stage_loot(source, 1, 302), [305, 377, 425, 448, 535])
        self.assertEqual(cv.stage_loot(source, 11, 302), [425, 305, 465, 0, 529])
        for ident, actual in self.deployed_loot():
            expected = cv.stage_loot(source, ident, 302)
            self.assertEqual(actual, [item for item in expected for _ in range(4)], ident)

    def test_loot_in_deployed_stage_json(self):
        samples = {1: [305, 377, 425, 448, 535], 11: [425, 305, 465, 0, 529]}
        loot = dict(self.deployed_loot())
        for ident, expected in samples.items():
            self.assertEqual(loot[ident], [item for item in expected for _ in range(4)], ident)
        for ident, expected in loot.items():
            stage = json.loads((DR / 'stage' / f'stage-{ident}.json').read_text(encoding='utf-8'))
            actual = [item for section in stage['sections'] if section['type'] == 5 for item in section['values']]
            self.assertEqual(actual, expected, ident)

    def test_sonia_source_and_deployed_divine(self):
        stage = json.loads((DR_SOURCE / 'stage-1.json').read_text(encoding='utf-8'))
        sonia = next(u for u in stage['units'] if u['id'] == 18)
        self.assertEqual(sonia['learned'][5], 7)
        learned = cv.sonia_learned(bytes(sonia['source_record']))
        self.assertEqual(learned[0], 69)
        self.assertEqual(learned[5], 0)
        pal = (ROOT / 'dr/SUPERSP.PAL').read_bytes()
        binary = (ROOT / 'dr/SUPERSP.BIN').read_bytes()
        base = cv.number(pal, 848) - 11
        h = base + 2
        units = base + cv.number(binary, h) + cv.number(binary, h + 26)
        at = next(units + i * 101 for i in range(binary[h + 8]) if cv.number(binary, units + i * 101, 2) == 18)
        self.assertEqual(list(struct.unpack_from('<11H', binary, at + 79)), learned)
        deployed = json.loads((DR / 'stage' / 'stage-1.json').read_text(encoding='utf-8'))
        records = (bytes(unit['record']) for unit in deployed['units'])
        record = next(record for record in records if cv.number(record, 0, 2) == 18)
        self.assertEqual(list(struct.unpack_from('<11H', record, 79)), learned)

    def test_deployed_class_multipliers_are_positive(self):
        kinds = (DR / 'KINDSP.BIN').read_bytes()
        base = cv.number(kinds, 18)
        for ident in range(1, cv.number(kinds, 4, 2) + 1):
            self.assertGreater(kinds[base + (ident - 1) * 37 + 33], 0, ident)

    def test_class_multiplier_scout_and_equipment_preservation(self):
        backup = ROOT / 'S2NE/out/dr-data-corrections-backup'
        corrected = backup / 'after-male-archer'
        old_path = backup / 'KINDSP.BIN'
        report = ROOT / 'S2NE/out/dr-controls-portraits-backup/class-report.json'
        self.require_external_files(old_path, report, *(corrected / name for name in (
            'KINDSP.BIN', 'SUPERSP.BIN', 'SUPERSP.PAL', 'SUPERSP.PRG')))
        # The scout replacement applied to the retired 252-class trial, not live DR.
        kinds = (corrected / 'KINDSP.BIN').read_bytes()
        old = old_path.read_bytes()
        a, previous = cv.number(kinds, 18), cv.number(old, 18)
        self.assertEqual(cv.number(kinds, 4, 2), 252)
        self.assertEqual(kinds[a + 6 * 37:a + 6 * 37 + 13].split(b'\0')[0].decode('cp950'), '\u5f13\u5175')
        mapping = json.loads(report.read_text(encoding='utf-8'))
        male = mapping['ne_to_runtime']['4'] - 1
        actual = bytearray(kinds[a + 6 * 37:a + 7 * 37])
        expected = bytearray(kinds[a + male * 37:a + (male + 1) * 37])
        expected[13] = actual[13]
        self.assertEqual(actual, expected)
        for table, stride in ((cv.number(kinds, 0), 8), (cv.number(kinds, 30), 4)):
            self.assertEqual(kinds[table + 6 * stride:table + 7 * stride],
                             kinds[table + male * stride:table + (male + 1) * stride])
        binary = (corrected / 'SUPERSP.BIN').read_bytes()
        pal = (corrected / 'SUPERSP.PAL').read_bytes()
        growth = cv.number(pal, 904) - 18
        for offset, stride in ((growth + 2, 108), (growth + 2 + 252 * 108, 50)):
            self.assertEqual(binary[offset + 6 * stride:offset + 7 * stride],
                             binary[offset + male * stride:offset + (male + 1) * stride])
        packed = (corrected / 'SUPERSP.PRG').read_bytes()
        image = cv.unpack_primary(packed)
        sequence = struct.unpack_from('<Q', packed, 40 + cv.number(packed, 16) + 64 + 8)[0]
        for offset, stride in ((sequence + 2, 8), (sequence + 2 + 252 * 8, 200)):
            self.assertEqual(image[offset + 6 * stride:offset + 7 * stride],
                             image[offset + male * stride:offset + (male + 1) * stride])
        for i in range(252):
            if i == 6:
                self.assertEqual(kinds[a + i * 37 + 17], 3)
            else:
                self.assertEqual(kinds[a + i * 37 + 17], old[previous + i * 37 + 17], i)
            self.assertGreater(kinds[a + i * 37 + 33], 0, i)
            if i != 6:
                before, after = bytearray(old[previous + i * 37:previous + (i + 1) * 37]), bytearray(kinds[a + i * 37:a + (i + 1) * 37])
                before[33] = after[33]
                self.assertEqual(before, after, i)


if __name__ == '__main__':
    unittest.main()
