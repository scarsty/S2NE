import importlib
import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
builder = importlib.import_module("build-s1-first-battle-tables")


def class_source(ident):
    row = bytearray(24)
    row[:10] = b"\xa4\x68\0stale!!"
    row[10] = 48 if ident in (1, 2) else 49
    struct.pack_into("<H", row, 11, ident + 10)
    row[14:16] = bytes((2 if ident == 5 else 1, 3))
    row[19] = 5 if ident in (1, 2) else 6
    return row


def item_source(ident, kind, selector):
    row = bytearray(28)
    struct.pack_into("<H12sBBBh", row, 0, ident, b"\xa4\x68\0stale", kind, int(kind == 12),
                     int(kind in (1, 12)), 50 if kind == 12 else -7)
    row[19] = 85
    struct.pack_into("<bxbBBH", row, 21, -4, -2, selector, 8 if kind == 12 else 0, 300)
    return row


def source_roster():
    slots = [(97, "PMAN", 63, 0, [1, 92, 135, 149]), (1, "PMAN", 1, 0, [207]),
             (5, "PMAN", 5, 0, []), (1, "EMAN", 76, 2, [1]), (2, "EMAN", 77, 3, [])]
    units, roster = [], []
    for i, (ident, bank, appearance, behavior, items) in enumerate(slots):
        raw = bytearray(85)
        struct.pack_into("<H", raw, 0, i + 1)
        struct.pack_into("<H", raw, 14, (ident - 1) * 10 + 5)
        raw[0x38] = behavior
        struct.pack_into(f"<{len(items)}H", raw, 0x41, *items)
        drops = [207] if i == 3 else []
        if drops:
            struct.pack_into("<H", raw, 0x4D, *drops)
        units.append(dict(source_id=i + 1, source_class=ident, source_record=list(raw)))
        roster.append(dict(role=i + 1, bank=bank, prg_appearance=appearance, movement=class_source(ident)[19],
                           movement_type=3, source_drops=drops, **{"class": ident}))
    stage = dict(id=1, units=units, sections=[dict(source_type=4, values=[2, 131])])
    index = dict(format="s1-first-battle-import-v1", stage=1, source_stage=builder.STAGE, roster=roster,
                 source_item_ids=[1, 2, 92, 131, 135, 149, 207])
    appearances = [dict(bank="PMAN" if i <= 75 else "EMAN", source_appearance=i if i <= 75 else i - 75,
                        ne_appearance=i) for i in range(1, 172)]
    return index, stage, {i: class_source(i) for i in (1, 2, 5, 97)}, appearances, struct.pack("<H", 171) + bytes(171 * 208)


def source_actions():
    ranges = [[0, 0] for _ in range(109)]
    for ident, start, count in ((1, 0, 1), (2, 1, 1), (5, 6, 2), (97, 158, 1)):
        ranges[ident - 1] = [start, count]
    records = [[1, 0xA4, 0x68, 0, 0xAA, 0, 0, 0, 0, 0, 1, 10, 100, 0, 0, 0, 0] for _ in range(176)]
    records[7][0] = 3
    return dict(ranges=ranges, records=records)


def original_dat1(actions):
    start, count = 36, 22
    kinds = bytearray(start + count * (9 + count))
    struct.pack_into("<IHIH", kinds, 24, start, count, len(kinds), 176)
    return kinds + b"".join(struct.pack("<HH", *r) for r in actions["ranges"]) + b"".join(map(bytes, actions["records"]))


class FirstBattleTablesTest(unittest.TestCase):
    def test_bank_split_uses_original_class_not_numeric_appearance(self):
        args = source_roster()
        owners, roster = builder.stage_slots(*args)
        self.assertEqual(owners, {1: 1, 5: 5, 63: 97, 76: 1, 77: 2})
        self.assertEqual([r["class"] for r in roster], [63, 1, 5, 76, 77])
        self.assertEqual([r["source_terrain_row"] for r in roster], [97, 1, 5, 1, 2])
        actions, audit = builder.action_rows(source_actions(), set(owners.values()))
        kinds = builder.kind_table(args[2], owners, actions)
        branches, count = struct.unpack_from("<IH", kinds)
        records, row_count = struct.unpack_from("<IH", kinds, 18)
        directory, = struct.unpack_from("<I", kinds, 30)
        self.assertEqual((count, row_count), (109, 109))
        self.assertEqual(kinds[branches:records], bytes(109 * 8))
        self.assertEqual(struct.unpack_from("<H", kinds, 28)[0], 0)
        payload = directory + count * 4

        def action_range(i):
            return struct.unpack_from("<HH", kinds, directory + (i - 1) * 4)

        self.assertEqual(action_range(1), action_range(76))
        self.assertEqual(action_range(97), (0, 0))
        for i in (1, 5, 63, 76, 77):
            first, n = action_range(i)
            self.assertEqual(n, 2)
            bare, sword = [kinds[payload + j * 23:payload + (j + 1) * 23] for j in (first, first + 1)]
            self.assertEqual((bare[0], sword[0]), (1, 2))
            self.assertEqual(bare[1:], sword[1:])
            self.assertEqual(bare[1:15], b"\xa4\x68" + bytes(7) + bytes([1, 10, 100, 1, 1]))
        self.assertEqual(audit[5][1]["runtime_types"], [])
        self.assertEqual(audit[97][0]["source_index"], 158)

        def record(i):
            return kinds[records + (i - 1) * 37:records + i * 37]

        self.assertEqual(record(1), record(76))
        self.assertEqual(record(97), bytes(37))
        self.assertEqual(record(63)[:14], b"\xa4\x68" + bytes(11) + bytes([49]))
        self.assertEqual(record(76)[13], 48)
        self.assertEqual({record(i)[0x21] for i in owners}, {10})
        self.assertEqual(struct.unpack_from("<H", record(63), 14)[0], 107)
        self.assertEqual(record(5)[17:22], bytes([2, 3, 0, 0, 6]))

    def test_unknown_action_payload_and_out_of_range_directory_fail_closed(self):
        actions = source_actions()
        actions["records"][158][13] = 1
        with self.assertRaisesRegex(ValueError, "Unmapped physical action.*97"):
            builder.action_rows(actions, builder.CLASSES)
        actions["ranges"][3] = [175, 2]
        with self.assertRaisesRegex(ValueError, "Invalid S1 DAT1 action range for class 4"):
            builder.action_rows(actions, builder.CLASSES)

    def test_matchup_requires_original_neutral_categories(self):
        actions = source_actions()
        dat1 = original_dat1(actions)
        dat1[36] = 9  # label byte, not a category
        matrix, report = builder.matchup_table(dat1, actions)
        self.assertEqual(report["source_categories"], [[0, 0], [0, 0]])
        args = source_roster()
        owners, _ = builder.stage_slots(*args)
        translated, _ = builder.action_rows(actions, builder.CLASSES)
        kinds = builder.kind_table(args[2], owners, translated, matrix)
        start, count, actions_at = struct.unpack_from("<IHI", kinds, 24)
        self.assertEqual((count, kinds[start:actions_at]), (2, bytes(4)))
        dat1[36 + 31 + 9] = 3  # family 2 -> family 1
        with self.assertRaisesRegex(ValueError, "Non-neutral.*0, 0, 3, 0"):
            builder.matchup_table(dat1, actions)
        actions["records"][0][1] = 1
        with self.assertRaisesRegex(ValueError, "source-actions.json disagree"):
            builder.matchup_table(dat1, actions)

    def test_rejects_wrong_appearance_even_if_in_runtime_range(self):
        args = source_roster()
        args[0]["roster"][0]["prg_appearance"] = 97
        with self.assertRaisesRegex(ValueError, "appearance index disagrees.*slot 0"):
            builder.stage_slots(*args)

    def test_does_not_omit_item_dependencies_from_drops_or_rewards(self):
        args = source_roster()
        args[1]["sections"][0]["values"].remove(131)
        with self.assertRaisesRegex(ValueError, "item dependencies"):
            builder.stage_slots(*args)
        args = source_roster()
        args[1]["units"][3]["source_record"][0x4D:0x4F] = [0, 0]
        with self.assertRaisesRegex(ValueError, "source drops disagree"):
            builder.stage_slots(*args)

    def test_movement_rows_follow_appearance_and_keep_signed_bytes_and_names(self):
        terrain = dict(ground_columns=23, object_columns=13, columns=[
            dict(source_name_bytes=[65 + i % 26], class_values=[(j, -i, i) for j in range(1, 110)])
            for i in range(36)])
        movement = builder.s1.terrain_movement_table(terrain)
        owners = {1: 1, 5: 5, 63: 97, 76: 1, 77: 2}
        result = builder.terrain_table(movement, terrain, owners)
        start = lambda i: 6 + (i - 1) * 108
        self.assertEqual(result[:6], movement[:6])
        self.assertEqual(result[start(110):], movement[start(110):])
        self.assertEqual(result[start(63):start(64)], movement[start(97):start(98)])
        self.assertEqual(result[start(76):start(77)], movement[start(1):start(2)])
        self.assertEqual(result[start(97):start(98)], b"\xff\0\0" * 36)
        with self.assertRaisesRegex(ValueError, "disagrees with original terrain export"):
            builder.terrain_table(movement[:6] + b"\xff" + movement[7:], terrain, owners)

    def test_item_identity_signed_stats_and_consumable_semantics(self):
        items = {ident: item_source(ident, slot, selector) for ident, slot, selector in (
            (1, 1, 7), (2, 1, 7), (92, 7, 12), (131, 9, 3), (135, 9, 8), (149, 8, 12), (207, 12, 12))}
        binary = builder.item_table(items)
        self.assertEqual(struct.unpack_from("<H", binary)[0], 225)
        self.assertEqual(len(binary), 2 + 225 * 38)

        def record(i):
            start = 2 + (i - 1) * 38
            return binary[start:start + 38]

        self.assertEqual(record(206), bytes(38))
        sword = record(1)
        self.assertEqual(sword[2:14], b"\xa4\x68" + bytes(10))
        self.assertEqual(struct.unpack_from("<hBxbxxb", sword, 17), (-7, 85, -4, -2))
        self.assertEqual(struct.unpack_from("<IH", record(135), 31), (1, 0x3F))
        self.assertEqual(struct.unpack_from("<I", record(131), 31)[0], 0)
        heal = record(207)
        self.assertEqual(struct.unpack_from("<H", heal)[0], 207)
        self.assertEqual(struct.unpack_from("<BBBh", heal, 14), (12, 1, 1, 50))
        self.assertEqual(heal[19:25], bytes(6))
        self.assertEqual(struct.unpack_from("<BH", heal, 25), (33, 300))
        self.assertEqual(struct.unpack_from("<I", heal, 31)[0], 3)
        items[207][25] = 9
        with self.assertRaisesRegex(ValueError, "expected direct HP recovery"):
            builder.item_table(items)


class CampaignTablesTest(unittest.TestCase):
    def test_promotion_adds_unused_player_slot_without_changing_roster_identity(self):
        catalogue = {97: {"ne_appearance_candidates": {"PMAN": 63}},
                     101: {"ne_appearance_candidates": {"PMAN": 67}}}
        roster = {63: 97, 150: 101}
        owners, branches = builder.promotion_slots(catalogue, [[97, 101], [101]], roster)
        self.assertEqual(owners, {63: 97, 67: 101, 150: 101})
        self.assertEqual(branches, {63: (67,), 67: (63,), 150: (63,)})
        self.assertEqual(roster, {63: 97, 150: 101})
        binary = builder.kind_table({97: class_source(97), 101: class_source(101)}, owners,
                                    {97: (), 101: ()}, appearance_count=150, campaign=True, promotions=branches)
        start, = struct.unpack_from("<I", binary)
        self.assertEqual(binary[start + 62 * 8:start + 63 * 8], bytes([67]) + bytes(7))

    def test_growth_uses_s1_baseline_and_stat_order_for_the_runtime_slot(self):
        levels = [(20 + i * 2, 1, 7 + i, 14, 9, 8, 3, 10) for i in range(10)]
        pal = bytearray(920)
        binary = builder.install_growth(b"host", pal, {97: {"source_levels": levels}}, {2: 97}, 2)
        base = struct.unpack_from("<I", pal, 904)[0] - 18
        self.assertEqual(binary[:base], b"host")
        self.assertEqual(struct.unpack_from("<9h", binary, base + 2 + 216 + 50),
                         (20, 1, 0, 9, 8, 14, 10, 7, 3))
        self.assertEqual(struct.unpack_from("<6h", binary, base + 2 + 108 + 7 * 12), (0, 1, 9, 9, 0, 0))

    def test_original_sprite_alias_keeps_distinct_class_and_terrain(self):
        _, stage, _, appearances, prg = source_roster()
        units = []
        for ident, behavior in ((88, 0), (44, 0), (2, 2), (1, 0)):
            raw = bytearray(85)
            struct.pack_into("<H", raw, 0x0E, 1 + (ident - 1) * 10)
            raw[0x38] = behavior
            struct.pack_into("<hH", raw, 0x3F, -2, 207)
            struct.pack_into("<H", raw, 0x4D, 225)
            units.append(builder.s1.source_unit(raw))
        stage.update(units=units, source_header={"music": 1},
                     events=[{"lines": [{"speaker": 27, "music_before": 4, "music_after": 0}]}])
        prg = bytearray(prg)
        struct.pack_into("<HHI", prg, 2 + 43 * 8, 30, 70, 100)
        prg[2 + 171 * 8 + 43 * 200] = 7
        classes = {item: class_source(item) for item in (1, 2, 44, 88)}
        owners, rosters, aliases, items, portraits, music = builder.campaign_stage_slots([stage], classes, appearances, prg)
        self.assertEqual(aliases, {172: 44})
        self.assertEqual(owners, {44: 44, 76: 1, 77: 2, 172: 88})
        self.assertEqual([(row["bank"], row["class"], row["terrain_row"], row["source_terrain_row"], row["source_kill_xp"])
                          for row in rosters[1]], [("PMAN", 172, 172, 88, -2), ("PMAN", 44, 44, 44, -2),
                                                   ("EMAN", 77, 77, 2, -2), ("EMAN", 76, 76, 1, -2)])
        self.assertEqual((items, portraits, music), ([2, 131, 207, 225], [27, 48, 49], [1, 4]))
        output = builder.campaign_prg_index(prg, aliases)
        self.assertEqual(struct.unpack_from("<H", output)[0], 172)
        self.assertEqual(struct.unpack_from("<HHI", output, 2 + 171 * 8), (30, 70, 100))
        self.assertEqual(output[2 + 172 * 8 + 171 * 200], 7)
        terrain = dict(ground_columns=23, object_columns=13, columns=[
            dict(source_name_bytes=[65], class_values=[(j, 0, 0) for j in range(1, 110)]) for _ in range(36)])
        movement = builder.s1.terrain_movement_table(terrain)
        translated = builder.terrain_table(movement, terrain, owners, appearance_count=172)
        self.assertEqual((translated[6 + 43 * 108], translated[6 + 171 * 108]), (44, 88))
        self.assertEqual(translated[6 + 172 * 108:], movement[6 + 109 * 108:])

    def test_unsupported_actions_and_item_effects_cannot_dispatch_by_same_number(self):
        actions = source_actions()
        actions["records"][6][0] = 4
        actions["records"][7][0] = 22
        records, audit = builder.campaign_action_rows(actions, {1, 5})
        self.assertEqual([row[0] for row in records[1]], list(range(1, 8)))
        self.assertEqual([row[0] for row in records[5]], [5])
        self.assertEqual(audit[5][1]["runtime_types"], [])
        items = {ident: item_source(ident, 12, 11) for ident in range(1, 226)}
        items[212][25] = 11
        items[225][25] = 33  # NOT the NE recovery effect with the same number.
        table, unsupported = builder.campaign_item_table(items)
        self.assertEqual(struct.unpack_from("<H", table)[0], 225)
        start = lambda i: 2 + (i - 1) * 38
        self.assertEqual((table[start(212) + 15], table[start(212) + 25]), (1, 34))
        self.assertEqual((table[start(225) + 15], table[start(225) + 25]), (0, 0))
        self.assertEqual(unsupported[225]["source_effect"], 33)
        self.assertEqual(struct.unpack_from("<I", table, start(225) + 31)[0], (1 << 22) - 1)

    def test_campaign_requires_original_and_cannot_be_a_preview(self):
        with self.assertRaisesRegex(ValueError, "requires the original"):
            builder.build(Path(), full_campaign=True)
        with self.assertRaisesRegex(ValueError, "mutually exclusive"):
            builder.build(Path(), stage_three=True, full_campaign=True)


if __name__ == "__main__":
    unittest.main()
