import importlib.util
import struct
import unittest
from pathlib import Path


def load_tool(name):
    spec = importlib.util.spec_from_file_location(name.replace("-", "_"), Path(__file__).with_name(name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


s1 = load_tool("export-s1-content")
compiler = load_tool("compile-s1-stages")


def sample_stage(payload_delta=0):
    roster = bytearray(85)
    struct.pack_into("<H12sHbbhh", roster, 0, 1, b"Hero", 20, -1, 0, 4, 7)
    struct.pack_into("<H", roster, 0x41, 19)
    texts = struct.pack("<6H", 4, 6, 4, 5, 1, 2)
    texts += b"One\0Brief\0Win\0" + struct.pack("<h", 0) + b"Lose\0" + struct.pack("<2h", 1, 23)
    line = struct.pack("<3h12s2H", 1, 2, 0, b"Hero", 0, 4) + b"Hi!\0"
    payload_at = 26 + len(roster) + len(texts) + 4 + 16
    events = struct.pack("<HHBB3hI2H", 1, 16 + len(line), 1, 4, 1, 0, 0,
                         payload_at + payload_delta, len(line), 1) + line
    section_at = payload_at + len(line)
    header = struct.pack("<HII6HI", 1, 26, len(roster), 1, 1, 2, 0, 0, 1, section_at)
    return header + roster + texts + events + struct.pack("<HHh", 3, 1, -1)


class S1ExportTest(unittest.TestCase):
    def test_stage_with_dialogue_and_auxiliary_section(self):
        stage, = s1.stage_list(sample_stage(), 1)
        self.assertEqual(stage["source_defeat_conditions"], (1, 23))
        self.assertEqual(stage["defeat"], "Lose")
        unit, = stage["units"]
        self.assertEqual((unit["source_class"], unit["level"], unit["x"], unit["y"]), (2, 10, 4, 7))
        self.assertEqual(unit["source_items"], (19, 0, 0, 0, 0, 0))
        self.assertEqual(stage["events"][0]["source_flag"], 4)
        self.assertEqual(stage["events"][0]["lines"], [
            {"speaker": 1, "music_before": 2, "music_after": 0, "name": "Hero", "text": "Hi!"},
        ])
        self.assertEqual(stage["sections"], [{"source_type": 3, "values": (-1,)}])

    def test_rejects_dialogue_payload_pointing_into_directory(self):
        with self.assertRaisesRegex(ValueError, "invalid event payload"):
            list(s1.stage_list(sample_stage(payload_delta=-1), 1))

    def test_preserves_unsupported_condition_instead_of_weakening_rule(self):
        stage = {"source_victory_conditions": [0, 3], "source_defeat_conditions": [1, 21, 90]}
        converted, unmapped = s1.ne_conditions(stage)
        self.assertEqual(converted, {"defeat_conditions": [1, 101, 170]})
        self.assertEqual(unmapped["victory"], [3])
        stage["source_victory_conditions"] = [21]
        self.assertEqual(s1.ne_conditions(stage)[0]["victory_conditions"], [[33], []])

    def test_dialogue_keeps_first_and_only_maps_victory_completion_flags(self):
        def event(kind, flag, operand):
            return {"source_type": kind, "source_flag": flag, "source_operands": [operand, 0, 0],
                    "lines": [{"text": "Hi!"}]}

        events = [event(1, 0, 1), event(1, 0, 1), event(1, 0, 2), event(2, 3, 0), event(2, 0, 0)]
        converted = list(s1.ne_event_candidates(events))
        self.assertEqual([(e["source_index"], e["type"], e["operands"]) for e in converted],
                         [(0, 1, [1, 0, 0, 0]), (2, 1, [2, 0, 0, 0]), (3, 2, [0, 0, 0, 0])])
        self.assertEqual(converted[-1]["completion_flag"], 3)
        self.assertEqual(list(s1.ne_event_candidates([event(1, 3, 1)])), [])
        self.assertEqual(list(s1.shadowed_dialogue_events(events)), [1, 4])
        source = {"events": events[:3], "ne_candidate": {"events": converted[:2], "shadowed_events": [1]}}
        self.assertEqual([e["operands"][0] for e in compiler.ordered_events(source, {})], [1, 2])

    def test_level_rows_follow_packed_one_based_class_and_level(self):
        roster = bytearray(85)
        struct.pack_into("<H", roster, 0x0E, 20)
        struct.pack_into("<6h", roster, 0x16, 5, -2, 0, 1, 3, 4)
        rows = s1.level_baselines(struct.pack("<H", 20) + bytes(19 * 16)
                                 + struct.pack("<8h", 35, 10, 8, 14, 18, 8, 400, 13), 2)
        self.assertEqual(s1.unit_base_stats(s1.source_unit(roster), rows),
                         {"hp": 40, "mp": 8, "sp": 8, "reaction": 15, "attack": 21, "defense": 12, "fencing": 400, "tactics": 13})

    def test_stage_compiler_keeps_roster_and_rejects_unmapped_event(self):
        stage, = s1.stage_list(sample_stage(), 1)
        conditions, unmapped = s1.ne_conditions(stage)
        stage["ne_candidate"] = {**conditions, "unmapped_conditions": unmapped, "events": []}
        stage["units"][0]["source_base_stats"] = dict(hp=44, mp=8, reaction=9, attack=10, defense=11, fencing=5, tactics=12)
        header = dict(map=1, music=2, next_stage=0, alternate_stage=0, mode=0, flags=[0]*3, reserved=[0]*8)
        unit = dict(role=1, **{"class": 97}, allegiance=0, roles=[0]*3, behavior=0, pose=1, action_points=8,
                    stats={"st": 12, "sp": 3}, kill_xp=0, equipment=[3, 0, 0, 0, 0, 0], inventory=[17, 0, 0, 0], learned=[0]*11)
        mapping = dict(header=header, sections=[], units=[unit], events={})
        with self.assertRaisesRegex(ValueError, "event mapping at index 0"):
            compiler.compile_stage(stage, mapping)
        mapping["events"]["0"] = [dict(type=1, condition=0, operands=[1, 0, 0, 0], completion_flag=3, reserved=0,
                                        lines=stage["events"][0]["lines"])]
        converted = compiler.compile_stage(stage, mapping)
        record = bytes(converted["units"][0]["record"])
        self.assertEqual(struct.unpack_from("<2H", record, 16), (97, 10))
        self.assertEqual(struct.unpack_from("<2h", record, 23), (4, 7))
        self.assertEqual(struct.unpack_from("<4h", record, 27), (44, 8, 12, 3))
        self.assertEqual(converted["units"][0]["inventory"], [17, 0, 0, 0])
        self.assertEqual(converted["events"][0]["completion_flag"], 3)
        mapping["events"]["0"][0]["completion_flag"] = 81
        with self.assertRaisesRegex(ValueError, "integer in 0..80"):
            compiler.compile_stage(stage, mapping)

    def test_source_loadout_keeps_last_equipped_item_and_duplicate_pool_items(self):
        catalogue = [{"source_type": kind} for kind in (1, 6, 9, 12)]
        self.assertEqual(s1.source_loadout([1, 4, 2, 0, 3, 4], catalogue),
                         {"equipment": [2, 0, 0, 3, 0, 0], "pool": [4, 4]})
        with self.assertRaisesRegex(ValueError, "outside catalogue"):
            s1.source_loadout([5], catalogue)

    def test_stage_rewards_translate_item_ids_and_preserve_duplicates(self):
        source = {"sections": [{"source_type": 3, "values": [1000]}, {"source_type": 4, "values": [2, 2]}]}
        self.assertEqual(compiler.stage_sections(source, {}, {"2": 42}),
                         [{"type": 3, "values": [1000]}, {"type": 4, "values": [42, 42]}])
        with self.assertRaisesRegex(ValueError, "NE item mapping for S1 item 2"):
            compiler.stage_sections(source, {}, {})

    def test_battle_appearance_uses_original_bank_specific_fallbacks(self):
        self.assertEqual([s1.source_battle_appearance(ident, True, 75) for ident in (74, 75, 76, 96, 97, 109)],
                         [74, 61, 44, 62, 63, 75])
        self.assertEqual([s1.source_battle_appearance(ident, False, 96) for ident in (75, 96, 97)], [75, 96, 44])

    def test_battle_groups_rebase_second_bank_and_preserve_frames(self):
        index = struct.pack("<3HI", 1, 1, 0, 6) + bytes([1, 0] * 4).ljust(100, b"\0")
        frame = struct.pack("<4B", 1, 0, 0, 0) + b"\0\x81\x7f"
        cel = struct.pack("<HIH", 1, 8, len(frame)) + frame
        sequence, sprites, appearances = s1.battle_groups([("PMAN", index, cel), ("EMAN", index, cel)])
        self.assertEqual(struct.unpack_from("<H", sequence, 12), (1,))
        self.assertEqual(sequence[218:226], bytes([1, 0] * 4))
        self.assertEqual(appearances[1]["ne_appearance"], 2)
        self.assertEqual(struct.unpack_from("<IHb", sprites, 9), (16 + len(frame), len(frame), 0))
        self.assertEqual(sprites[16:], frame * 2)
        with self.assertRaisesRegex(ValueError, "invalid extent"):
            s1.validate_battle_frame(frame[:-1], "test")

    def test_class_spells_follow_only_the_first_inheritance_path(self):
        classes = [{"source_record": [0] * 22 + [group, count]} for group, count in ((1, 2), (8, 2), (9, 1))]
        self.assertEqual(s1.class_learned_spells(3, classes, [(2, 3), (1, 3)]), [50, 51, 59])
        self.assertEqual(s1.class_learned_spells(1, classes, []), [1, 2])

    def test_roster_spell_translation_does_not_assume_matching_bit_layout(self):
        raw = bytearray(85)
        struct.pack_into("<9H", raw, 0x26, 1, 0, 0, 0, 0, 0, 0, 256, 32)
        spells = s1.unit_roster_spells(raw)
        self.assertEqual(spells, [1, 58, 64])
        with self.assertRaisesRegex(ValueError, "Missing NE spell mapping for S1 spell 58"):
            compiler.translate_spells(spells, {"1": [2, 1]})
        masks = compiler.translate_spells(spells, {"1": [2, 1], "58": [2, 7], "64": [11, 16]})
        self.assertEqual(masks, [0, 65] + [0] * 8 + [32768])

    def test_terrain_ground_codes_use_decimal_nibbles_and_keep_special_objects(self):
        row = b"\x01Road\0\0\0\0" + struct.pack("<Bbb", 2, -5, 7) * 109
        data = struct.pack("<HH", 23, 13) + row * 36
        terrain = s1.terrain_catalogue(data, 1)
        self.assertEqual(terrain["columns"][23]["layer"], "object")
        self.assertEqual(terrain["columns"][23]["class_values"], [(2, -5, 7)])
        terrain["columns"][0]["class_values"] += [(3, 8, -9)]
        for column in terrain["columns"][1:]:
            column["class_values"] += [(4, 0, 0)]
        target = s1.terrain_movement_table(terrain)
        self.assertEqual(struct.unpack_from("<3H", target), (36, 23, 13))
        self.assertEqual(struct.unpack_from("<Bbb", target, 6 + 36 * 3), (3, 8, -9))
        self.assertEqual(target[6 + 2 * 36 * 3:6 + 2 * 36 * 3 + 11], b"Road".ljust(11, b"\0"))
        values = struct.pack("<8H", 3, 2, 0, 0x0023, 0x0300, 0, 0x030B, 0x000F)
        bindings = s1.source_terrain_bindings(values, terrain)
        self.assertEqual([binding["column"] for binding in bindings["ground"]], [23, None, None])
        self.assertEqual(bindings["object"], [{"source_code": 11, "category": 3, "column": 11},
                                                {"source_code": 15, "category": 0, "column": None}])

    def test_map_archive_registers_all_groups_and_empty_backdrops(self):
        groups = [bytes([value]) * (value + 1) for value in range(7)]
        archive, palette = s1.map_import_archive(groups, bytes([63]) * 768)
        self.assertEqual(palette[:6], b"\0\0\0???")
        self.assertEqual(archive[28:], b"".join(groups) + bytes(2))
        for index, group in enumerate([*groups, bytes(2)]):
            offset, length = struct.unpack_from("<II", palette, 1320 + index * 8)
            bias = 10 + index
            self.assertEqual(archive[offset - bias:offset + length - 2 * bias], group)

    def test_map_keeps_global_mapping_and_widens_directory(self):
        sprite_a, sprite_b = b"abcde", b"abcdef"
        cells = struct.pack("<BHH", 1, 2, 0) + bytes(299 * 5)
        directory = struct.pack("<3HIH", 1, 0, 1, 0, len(sprite_b))
        record = struct.pack("<8H", 10, 15, 300, 32, 16, 8, 0, 0)         + cells + directory + bytes(8)
        mapped, = s1.map_records(s1.ne_table([record]), [[sprite_a, sprite_b], [sprite_a], [sprite_a]])
        self.assertEqual(mapped[28:28 + len(cells)], cells)
        tail = mapped[28 + len(cells):]
        self.assertEqual(struct.unpack_from("<3HII", tail), (1, 0, 1, 0, len(sprite_b)))
        self.assertEqual(tail[14:], bytes(8))


if __name__ == "__main__":
    unittest.main()
