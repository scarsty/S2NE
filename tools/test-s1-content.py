import importlib.util
import struct
import unittest
import zlib
from pathlib import Path


def load_tool(name):
    spec = importlib.util.spec_from_file_location(name.replace("-", "_"), Path(__file__).with_name(name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


s1 = load_tool("export-s1-content")
compiler = load_tool("compile-s1-stages")
media = load_tool("export-s1-media")


class S1MediaTest(unittest.TestCase):
    def test_xmi_timing_and_note_duration(self):
        def chunk(kind, body):
            return kind + struct.pack(">I", len(body)) + body + b"\0" * (len(body) & 1)

        evnt = bytes.fromhex("04 06 90 3c 7f 08 03 c0 05 02 ff 2f 00")
        xmi = chunk(b"FORM", b"XDIR") + chunk(b"CAT ", b"XMID" + chunk(b"FORM", b"XMID" + chunk(b"EVNT", evnt)))
        self.assertEqual(media.midi_from_xmi(xmi)[22:], bytes.fromhex("00 ff 51 03 07 a1 20 0a 90 3c 7f 03 c0 05 05 80 3c 00 00 ff 2f 00"))
        with self.assertRaisesRegex(ValueError, "extent"):
            media.midi_from_xmi(xmi[:-2])

    def test_portrait_transparency_retains_literal_black(self):
        cel = struct.pack("<HH", 2, 0) + b"\x00\x81\x00\x81\x01"
        png = media.cel_png(cel, b"\0" * 3 + b"\x3f\0\x10" + b"\0" * 762, "portrait", transparent=True)
        size, kind = struct.unpack_from(">I4s", png, 33)
        self.assertEqual(kind, b"IDAT")
        self.assertEqual(zlib.decompress(png[41:41 + size]), bytes.fromhex("00 00000000 000000ff ff0040ff"))

    def test_flc_normalizes_copy_chunk_and_preserves_ring(self):
        copy = struct.pack("<IH", 64004, 16) + bytes(64000)
        frame = struct.pack("<IHH8x", 16 + len(copy), 0xf1fa, 1) + copy
        ring = struct.pack("<IHH8x", 16, 0xf1fa, 0)
        fli = struct.pack("<I7H110x", 128 + len(frame) + len(ring), 0xaf11, 1, 320, 200, 8, 3, 2) + frame + ring
        flc = media.fli_to_flc(fli)
        self.assertEqual(struct.unpack_from("<HH", flc, 4), (0xaf12, 1))
        self.assertEqual(struct.unpack_from("<I", flc, 16)[0], 29)
        self.assertEqual(struct.unpack_from("<I", flc, 144)[0], 64006)
        self.assertTrue(flc.endswith(ring))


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


class S1CampaignCompileTest(unittest.TestCase):
    def test_treasure_directory_skips_shops_and_uses_first_matching_chapter(self):
        shop = struct.pack("<HHIHHIHHIHH", 1, 2, 28, 1, 1, 29, 1, 2, 31, 1, 1)
        self.assertEqual(compiler.treasure_tables(shop + bytes([99, 4, 9, 8]), {4: 14, 9: 19}), {1: [14, 19]})
        with self.assertRaisesRegex(ValueError, "treasure row"):
            compiler.treasure_tables(shop + bytes([99, 4]), {4: 14})

    def test_side_stage_rejoins_primary_campaign_without_a_loop(self):
        def stage(next_stage, alternate=0):
            return {"header": {"next_stage": next_stage, "alternate_stage": alternate}}

        stages = {1: stage(2, 36), 2: stage(52), 36: stage(2), 52: stage(0)}
        compiler.validate_campaign_routes(stages)
        stages[36] = stage(1)
        compiler.validate_campaign_routes(stages)
        stages[36] = stage(36)
        with self.assertRaisesRegex(ValueError, "stage 36 cannot reach the finale"):
            compiler.validate_campaign_routes(stages)
        stages[1] = stage(2)
        with self.assertRaisesRegex(ValueError, r"cannot reach \[36\] from stage 1"):
            compiler.validate_campaign_routes(stages)

    def test_preserves_route_and_audits_unavailable_runtime_semantics(self):
        stage, = s1.stage_list(sample_stage(), 1)
        stage.update(id=25, source_victory_conditions=[0, 4], source_defeat_conditions=[0, 1, 46])
        stage["source_header"].update(next_stage=26, side_stage=45)
        stage["sections"] = [{"source_type": 1, "values": [9]}, {"source_type": 2, "values": [11]}]
        stage["events"][0]["source_operands"] = [1, 0, 0]
        stage["events"].append({"source_type": 2, "source_flag": 0, "source_operands": [0, 5, 2],
                                "lines": stage["events"][0]["lines"]})
        stage["ne_candidate"] = {"unmapped_conditions": {"victory": [4], "defeat": [0]}, "events": []}
        stage["units"][0].update(source_base_stats=dict(hp=44, mp=8, reaction=9, attack=10, defense=11, fencing=5, tactics=12, sp=3),
                                 source_loadout={"equipment": [19, 0, 0, 0, 0, 0], "pool": []},
                                 source_initial_spells=[36])
        rows = [{"source_role": 1, "source_class": 2, "class": 172, "movement": 5, "source_kill_xp": 0}]
        converted, limits = compiler.compile_campaign_stage(stage, rows, [19])
        self.assertEqual((converted["header"]["next_stage"], converted["header"]["alternate_stage"]), (26, 45))
        self.assertEqual(converted["victory_conditions"], [[], []])
        self.assertEqual(converted["defeat_conditions"], [1, 126])
        self.assertEqual(converted["sections"], [{"type": 1, "values": [9]}])
        self.assertEqual((converted["events"][0]["completion_flag"], converted["events"][1]["type"]), (24, 2))
        self.assertEqual(converted["events"][1]["lines"], stage["events"][1]["lines"])
        self.assertEqual(struct.unpack_from("<H", bytes(converted["units"][0]["record"]), 16), (172,))
        by_kind = {limit["kind"]: limit for limit in limits}
        self.assertEqual(by_kind["automatic_victory_disabled"]["source"], [0, 4])
        self.assertEqual(by_kind["unmapped_departure_section"]["source"]["values"], [11])
        self.assertEqual(by_kind["unmapped_initial_spells"]["source"], [36])
        with self.assertRaisesRegex(ValueError, "roster slot 0"):
            compiler.compile_campaign_stage(stage, [rows[0] | {"source_role": 2}], [19])
        with self.assertRaisesRegex(ValueError, "mapping for S1 item 19"):
            compiler.compile_campaign_stage(stage, rows, [])

    def test_finale_choice_preserves_dialogue_and_both_endings(self):
        def event(kind, flag, operand, text):
            return {"source_type": kind, "source_flag": flag, "source_operands": [operand, 0, 0],
                    "lines": [{"text": text}]}

        events = [event(1, 16, 1, "Intro"), event(7, 0, 17, "Stay"), event(7, 0, 18, "Leave")]
        converted = compiler.finale_choice(events)
        opening, choice = converted["0"]
        self.assertEqual((opening["type"], opening["completion_flag"], choice["type"], choice["operands"][0]), (1, 16, 5, 16))
        for i in (1, 2):
            branch, = converted[str(i)]
            self.assertEqual((branch["condition"], branch["completion_flag"], branch["lines"]),
                             (i, 16 + i, events[i]["lines"]))
        with self.assertRaisesRegex(ValueError, "finale dialogue signatures"):
            compiler.finale_choice([events[0], events[2], events[1]])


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

    def test_first_battle_flag_dialogue_waits_for_victory_completion(self):
        victory = dict(source_type=2, source_flag=10, source_operands=[0, 0, 0], lines=[{"text": "Won"}])
        aftermath = dict(source_type=7, source_flag=0, source_operands=[10, 0, 0], lines=[{"text": "After"}])
        events = [victory, aftermath]
        source = dict(id=1, events=events, ne_candidate={"events": list(s1.ne_event_candidates(events))})
        converted = compiler.ordered_events(source, {})
        self.assertEqual((converted[0]["type"], converted[0]["completion_flag"]), (2, 10))
        self.assertEqual((converted[1]["type"], converted[1]["operands"], converted[1]["lines"]),
                         (240, [10, 0, 0, 0], aftermath["lines"]))
        with self.assertRaisesRegex(ValueError, "index 1"):
            compiler.ordered_events(dict(source, id=25), {})

    def test_first_battle_attack_dialogue_preserves_directed_pair(self):
        event = dict(source_type=5, source_flag=0, source_operands=[0, 21, 3], lines=[{"text": "Challenge"}])
        source = dict(id=1, events=[event], ne_candidate={"events": []})
        result = compiler.ordered_events(source, {}, {3: 42, 21: 81})[0]
        self.assertEqual((result["type"], result["operands"], result["lines"]),
                         (241, [81, 42, 0, 0], event["lines"]))
        with self.assertRaisesRegex(ValueError, "index 0"):
            compiler.ordered_events(dict(source, events=[dict(event, source_flag=7)]), {})

    def test_dat1_actions_follow_directory_not_class_record_offsets(self):
        header = bytearray(36)
        struct.pack_into("<IH", header, 0x1E, 36, 2)
        rows = bytes(range(34))
        data = header + struct.pack("<4H", 0, 1, 1, 1) + rows
        self.assertEqual(s1.class_actions(data, 2),
                         {"ranges": [[0, 1], [1, 1]], "records": [list(rows[:17]), list(rows[17:])]})
        struct.pack_into("<H", data, 42, 2)
        with self.assertRaisesRegex(ValueError, "class 2"):
            s1.class_actions(data, 2)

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
                    stats={"st": 12, "sp": 3}, kill_xp=0, equipment=[3, 0, 0, 0, 0, 0], learned=[0]*11)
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
        self.assertEqual(converted["events"][0]["completion_flag"], 3)
        source_unit = stage["units"][0]
        source_unit["source_record"][0x4D] = 19
        source_unit["source_loadout"] = {"pool": [20, 20]}
        with self.assertRaisesRegex(ValueError, "mapping for S1 item 20"):
            compiler.compile_stage(stage, mapping)
        mapping["items"] = {"19": 17, "20": 18}
        converted = compiler.compile_stage(stage, mapping)
        self.assertEqual(converted["units"][0]["s1_drops"], [17, 0, 0, 0])
        self.assertEqual(converted["units"][0]["inventory"], [0, 0, 0, 0])
        self.assertEqual(converted["sections"], [{"type": 256, "values": [0, 18, 0, 18]}])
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

    def test_death_dialogue_uses_victim_instead_of_source_death_mode(self):
        event = {"source_type": 4, "source_flag": 10, "source_operands": [2, 23, 0], "lines": [{"speaker": 23}]}
        self.assertEqual(compiler.death_event(event, {23: 42}),
                         {"type": 3, "condition": 2, "operands": [42, 0, 0, 0], "completion_flag": 10,
                          "reserved": 0, "lines": event["lines"]})
        event["source_operands"][0] = 1
        self.assertEqual(compiler.death_event(event, {23: 42})["condition"], 7)
        event["source_operands"][0] = 3
        self.assertIsNone(compiler.death_event(event, {23: 42}))

    def test_second_stage_recruitment_requires_the_original_three_roles(self):
        source = {"id": 2, "sections": [{"source_type": 1, "values": [4, 5, 6]}],
                  "units": [{"source_id": ident} for ident in (1, 4, 5, 6)]}
        mapping = {"units": [{"role": ident} for ident in (1, 4, 5, 6)]}
        self.assertEqual(compiler.stage_sections(source, mapping, {}), [{"type": 1, "values": [4, 5, 6]}])
        mapping["units"][1]["role"] = 2
        with self.assertRaisesRegex(ValueError, "Missing S1 stage 2 recruitment roles"):
            compiler.stage_sections(source, mapping, {})

    def test_interlude_recruits_only_the_original_ally(self):
        source = {"id": 48, "sections": [{"source_type": 1, "values": [7]}],
                  "units": [{"source_id": 7}, {"source_id": 10}]}
        mapping = {"units": [{"role": 7}, {"role": 10}]}
        self.assertEqual(compiler.stage_sections(source, mapping, {}), [{"type": 1, "values": [7]}])
        source["sections"][0]["values"] = [10]
        with self.assertRaisesRegex(ValueError, "Unexpected S1 stage 48 recruitment roles"):
            compiler.stage_sections(source, mapping, {})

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

    def test_original_terrain_combines_ground_and_objects_with_special_results(self):
        columns = [{"class_values": [values]} for values in ((3, -7, 9), (5, 4, -2), (255, 1, 0))]
        terrain = {"ground_columns": 1, "object_columns": 2, "columns": columns, "bindings": {
            "ground": [{"category": 0, "column": 1}, {"category": 3, "column": None}],
            "object": [{"category": category, "source_code": code} for category, code in
                       ((0, 1), (3, 1), (5, 1), (0, 15), (0, 2), (0, 0))]}}
        effect = s1.source_terrain_effect
        self.assertEqual(effect(terrain, 1, 3, 1, 1), (1, (8, -3, 7)))
        self.assertEqual(effect(terrain, 1, 3, 2, airborne=True), (0, (0, 0, 0)))
        self.assertEqual(effect(terrain, 1, 9, 1), (0, (0, 0, 0)))
        self.assertEqual(effect(terrain, 1, 3, 1, 2), (3, (3, -7, 9)))
        self.assertEqual(effect(terrain, 1, 6, 1, 2), (2, (3, -7, 9)))
        self.assertEqual(effect(terrain, 1, 6, 1, 3), (0, (3, -7, 9)))
        self.assertEqual(effect(terrain, 1, 3, 1, 4), (1, (3, -7, 9)))
        self.assertEqual(effect(terrain, 1, 3, 1, 5), (0, (3, -7, 9)))
        self.assertEqual(effect(terrain, 1, 3, 1, 5, airborne=True), (1, (2, -6, 9)))
        self.assertEqual(effect(terrain, 1, 3, 1, 6), (1, (6, -14, 18)))

    def test_map_archive_registers_all_groups_and_empty_backdrops(self):
        groups = [bytes([value]) * (value + 1) for value in range(7)]
        archive, palette = s1.map_import_archive(groups, bytes([63]) * 768)
        self.assertEqual(palette[:6], b"\0\0\0???")
        self.assertEqual(archive[28:], b"".join(groups) + bytes(2))
        for index, group in enumerate([*groups, bytes(2)]):
            offset, length = struct.unpack_from("<II", palette, 1320 + index * 8)
            bias = 10 + index
            self.assertEqual(archive[offset - bias:offset + length - 2 * bias], group)

    def test_first_battle_index_keeps_banks_loot_and_native_script_hooks(self):
        raw = bytearray(85)
        struct.pack_into("<h4H", raw, 0x4B, 0, 2, 0, 0, 0)
        struct.pack_into("<h", raw, 0x3F, 7)
        unit = dict(source_id=1, source_class=1, source_behavior=0, x=0, y=1, first_turn=3, last_turn=0,
                    source_record=raw, source_loadout={"pool": [3, 3]}, source_items=[3, 3], source_initial_spells=[50])
        events = [dict(source_type=5, source_flag=0, source_operands=[0, 21, 1], lines=[],
                       source_attack_trigger={"attacker": 1, "defender": 21}),
                  dict(source_type=2, source_flag=10, source_operands=[0, 0, 0], lines=[]),
                  dict(source_type=7, source_flag=0, source_operands=[10, 0, 0], lines=[])]
        stage = dict(id=1, source_header={"map": 1, "music": 6}, sections=[{"source_type": 4, "values": [9]}],
                     units=[unit, dict(unit, source_id=0, source_behavior=3, source_loadout={"pool": []})],
                     events=events, ne_candidate={"shadowed_events": []})
        klass = dict(source_movement=6, source_record=[0] * 10 + [48, 0, 0, 0, 0, 3],
                     ne_appearance_candidates={"PMAN": 1, "EMAN": 76})
        record = struct.pack("<8H", 1, 1, 2, 32, 16, 8, 0, 1) + bytes(12)
        record += struct.pack("<BHHBHH3H", 1, 85, 0, 2, 13, 21, 0, 1, 0x8000)
        index = s1.first_battle_index(stage, record, [klass])
        self.assertEqual([(u["bank"], u["prg_appearance"], u["source_kill_xp"], u["source_drops"])
                          for u in index["roster"]], [("PMAN", 1, 7, [2]), ("EMAN", 76, 7, [2])])
        self.assertEqual(index["source_shared_pools"], {"PMAN": {3: 2}, "EMAN": {}})
        self.assertEqual(index["source_portrait_ids"], [1, 48])
        self.assertEqual(index["source_item_ids"], [2, 3, 9])
        self.assertEqual(index["map"]["source_special_codes"], {0x8000: 1})
        self.assertEqual([e["trigger"] for e in index["events"]], ["attack_exchange", "victory", "postbattle_flag"])
        self.assertEqual(index["events"][0]["defender"], 21)
        self.assertEqual(index["events"][1]["sets_flag"], index["events"][2]["requires_flag"])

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
