"""Source-backed regression checks for the surgical DR data correction."""
import json
import struct
import unittest
from importlib import import_module
from pathlib import Path
from importlib.util import spec_from_file_location, module_from_spec

ROOT = Path(__file__).resolve().parents[2]
spec = spec_from_file_location('converter', Path(__file__).with_name('convert-dr-content.py'))
cv = module_from_spec(spec)
spec.loader.exec_module(cv)


class DataCorrections(unittest.TestCase):
    def test_dr_cross_promotions_protect_personal_routes(self):
        restore = import_module('restore-dr-classes')
        source = restore.load(ROOT / 'json/dr/classes.json')['records']
        ne = list(restore.records((ROOT / 'KINDSP.BIN').read_bytes()))
        explicit, excluded = restore.workbook(ROOT / '复仇北方互转表.xlsx')
        pairs, _ = restore.cross_promotion_pairs(source, ne, explicit, excluded)
        self.assertFalse(pairs & {(91, 24), (71, 59), (73, 52), (74, 64), (79, 58), (83, 133), (152, 92)})
        self.assertTrue({(71, 124), (74, 128), (79, 125), (83, 79), (95, 127), (98, 126), (124, 72), (32, 1)} <= pairs)
        manifest = restore.load(ROOT / 'dr/content.json')
        ne_ids = manifest['cross_class_ne_ids']
        self.assertEqual(manifest['cross_class_promotions'], [[d, ne_ids[str(n)]] for d, n in sorted(pairs)])

    def test_eagle_classes_use_flying_movement(self):
        classes = json.loads((ROOT / 'json/dr/classes.json').read_text(encoding='utf-8'))['records']
        kinds = (ROOT / 'dr/KINDSP.BIN').read_bytes()
        base = cv.number(kinds, 18)
        for ident in (84, 85, 86, 126, 127):
            self.assertEqual(cv.class_record(classes[ident - 1])[18], 6, ident)
            self.assertEqual(kinds[base + (ident - 1) * 37 + 18], 6, ident)
        self.assertEqual(cv.class_record(classes[27])[18], 10)  # Mounted flight is unchanged.
        ne = (ROOT / 'KINDSP.BIN').read_bytes()
        self.assertEqual(ne[cv.number(ne, 18) + 77 * 37 + 18], 9)  # NE mermaid remains aquatic.

    def test_loot_original_bigmap_and_runtime(self):
        source = ROOT.parent / 'S2DR-workspace'
        self.assertEqual(cv.stage_loot(source, 1, 302), [305, 377, 425, 448, 535])
        self.assertEqual(cv.stage_loot(source, 11, 302), [425, 305, 465, 0, 529])
        pal = (ROOT / 'dr/SUPERSP.PAL').read_bytes()
        binary = (ROOT / 'dr/SUPERSP.BIN').read_bytes()
        base = cv.number(pal, 848) - 11
        for ident in json.loads((ROOT / 'dr/content.json').read_text(encoding='utf-8'))['available_stages']:
            if ident > 102:
                continue
            expected = cv.stage_loot(source, ident, 302)
            h = base + 2 + (ident - 1) * 30
            data = base + cv.number(binary, h)
            cursor = data + binary[h + 25] * 4
            actual = []
            for j in range(binary[h + 25]):
                kind, count = struct.unpack_from('<HH', binary, data + j * 4)
                if kind == 5:
                    actual = list(struct.unpack_from(f'<{count}H', binary, cursor))
                cursor += count * 2
            self.assertEqual(actual, [item for item in expected for _ in range(4)], ident)

    def test_sonia_source_and_deployed_divine(self):
        stage = json.loads((ROOT / 'json/dr/stage-1.json').read_text(encoding='utf-8'))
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

    def test_class_multiplier_scout_and_equipment_preservation(self):
        kinds = (ROOT / 'dr/KINDSP.BIN').read_bytes()
        old = (ROOT / 'S2NE/out/dr-data-corrections-backup/KINDSP.BIN').read_bytes()
        a, previous = cv.number(kinds, 18), cv.number(old, 18)
        self.assertEqual(cv.number(kinds, 4, 2), 252)
        self.assertEqual(kinds[a + 6 * 37:a + 6 * 37 + 13].split(b'\0')[0].decode('cp950'), '\u5f13\u5175')
        mapping = json.loads((ROOT / 'S2NE/out/dr-controls-portraits-backup/class-report.json').read_text(encoding='utf-8'))
        male = mapping['ne_to_runtime']['4'] - 1
        actual = bytearray(kinds[a + 6 * 37:a + 7 * 37])
        expected = bytearray(kinds[a + male * 37:a + (male + 1) * 37])
        expected[13] = actual[13]
        self.assertEqual(actual, expected)
        for table, stride in ((cv.number(kinds, 0), 8), (cv.number(kinds, 30), 4)):
            self.assertEqual(kinds[table + 6 * stride:table + 7 * stride],
                             kinds[table + male * stride:table + (male + 1) * stride])
        binary = (ROOT / 'dr/SUPERSP.BIN').read_bytes()
        pal = (ROOT / 'dr/SUPERSP.PAL').read_bytes()
        growth = cv.number(pal, 904) - 18
        for offset, stride in ((growth + 2, 108), (growth + 2 + 252 * 108, 50)):
            self.assertEqual(binary[offset + 6 * stride:offset + 7 * stride],
                             binary[offset + male * stride:offset + (male + 1) * stride])
        packed = (ROOT / 'dr/SUPERSP.PRG').read_bytes()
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
