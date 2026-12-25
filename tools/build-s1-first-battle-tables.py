r"""Build local S1 tables and an audit; this does not install a campaign.

Example: python -B S2NE\tools\build-s1-first-battle-tables.py S2NE\analysis\content-imports\s1\import S2NE\out\s1-first-battle-tables
Add --source-root ..\SUPER to verify and include the scoped neutral matchups.
Add --full-campaign with --source-root for stages 1..52 and their connectivity tables.
The new output directory contains derived local game data. Do not publish it.
"""

import argparse
import hashlib
import importlib
import json
import struct
import sys
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
s1 = importlib.import_module("export-s1-content")

CLASSES = {1, 2, 5, 97}
# Expected (equipment type, DOS eligibility selector) for scoped IDs.
ITEM_LAYOUT = {1: (1, 7), 2: (1, 7), 92: (7, 12), 131: (9, 3),
               135: (9, 8), 149: (8, 12), 207: (12, 12)}
SLOTS = {(1, "PMAN"), (1, "EMAN"), (2, "EMAN"), (5, "PMAN"), (97, "PMAN")}
BANK_COUNTS = {"PMAN": 75, "EMAN": 96}
CLASS_COUNT, ITEM_COUNT = 109, 225
CAMPAIGN_STAGES = tuple(range(1, 53))
KIND_SIZE, ITEM_SIZE = 37, 38
ACTION_COUNT, ACTION_SIZE = 176, 23
TERRAIN_HEADER = (36, 23, 13)
STAGE = "source-stages/stage-1.json"

# DOS 2594C: DWORD selectors in the 14-entry array. 22ADF / 235A8 read
# selector[item +18h]; role 1 adds {0, 6, 12, 13}, already redundant for
# family 1 and these seven items. This is not a mask stored in the S1 item.
FAMILY_SELECTORS = {1: {4, 6, 7, 8, 11, 12}, 2: {0, 6, 7, 11, 12}, 3: {3, 7, 11}, 4: {1, 7, 11},
                    5: {2, 10, 11, 12}, 9: {5, 7, 11}}
STAGE_THREE_ITEMS = {31: (3, 3), 91: (7, 3), 96: (7, 8)}
INTERLUDE_ITEMS = {3: (1, 7), 19: (2, 2), 49: (4, 4), 78: (6, 6), 103: (7, 8), 106: (7, 2), 113: (7, 8),
                   132: (9, 3), 138: (9, 8), 139: (9, 6), 150: (8, 12), 151: (8, 12), 152: (8, 8), 153: (8, 6)}

FIELD_EVIDENCE = {
    "KINDSP": {
        "00h..0Ch name": "S1 DAT1 24-byte record (57752); copy only pre-NUL name bytes, not stale tail",
        "0Eh experience threshold": "S1 +0Bh WORD copied to unit +11Eh (1118B), consumed by 1E3EF/2AA32",
        "11h family": "S1 +0Eh is the family read by 2594C and 5398D; retain its number, not an NE family conversion",
        "12h movement type": "S1 +0Fh read by 315F2; NOT the equipment family",
        "15h base movement": "S1 signed +13h copied to unit +138h/+54h (1118B); no NE scaling inferred",
    },
    "ITEMSP": {
        "00h id, 02h..0Dh name, 0Eh type": "S1 DAT2 28-byte record (5794A); slots/pool at 1118B",
        "0Fh usable": "S1 +0Fh == 1 selects direct item use in 22ADF",
        "10h range": "For scoped swords S1 +10h == 1 means melee (3BF3C); for direct item 207 it is the target radius (3BC77/36E0D)",
        "11h attack or amount": "S1 signed +11h WORD; 29B51 adds equipment attack; 3BCF4 uses it as HP amount for effect 8",
        "13h weapon accuracy": "S1 signed +13h weapon accuracy, multiplied by action accuracy /100 at 53783",
        "15h defense, 18h movement": "S1 signed +15h and +17h, added by 29B51; no NE scaling inferred",
        "19h effect": "S1 effect 8 = capped HP recovery (3BCF4 +67h, +143h); runtime ItemUse case 33. Zero-effect gear stays zero",
        "1Ah price": "S1 unsigned +1Ah WORD price (65507); runtime Shop::try_price",
        "1Fh family mask": "S1 +18h selector interpreted by 2594C/22ADF/235A8; only scoped families; runtime Equipment::eligible",
        "23h restrictions": "Adapter constant 0x3F: permit all runtime alignment/gender bins for scoped items. DOS checks these via the selector, not NE flags",
    },
    "actions": {
        "source": "DAT1 +1Eh points to 109 (first,count) pairs and then 176 17-byte rows (57752/2D594)",
        "00h dispatch": "DOS type 1 remains generic when armed (3BF3C/53783). Adapter emits runtime 1 (bare) and 2 (sword) only for this scope; Events::action_equipment_allowed makes them mutually exclusive. Do not enable DOS row rewriting on these pre-dispatched rows.",
        "01h..09h name": "Preserve DOS action name bytes from the first NUL-terminated field",
        "0Ah pose": "DOS 15819 at loc_15C58 and runtime Battle::present_attack add pose*4 to the facing sequence",
        "0Bh damage coefficient, 0Ch accuracy": "Signed bytes, respectively /10 (5398D) and % (53783); copied as data, not proof of equivalent runtime damage/hit formulas",
        "0Dh/0Eh range": "3BF3C gives these scoped actions one tile for bare hand or sword (+10h == 1 in item); runtime action_range uses [1,1] or the weapon override",
        "0Fh..16h effects/shape": "No ancillary effect data is translated; zeros mean no explicit status/effect/sound/shape override, not equivalent audiovisual feedback",
        "type 3": "4E7E9 selects this pose for spell IDs 50..64; 2D594/52F0D/54E60 skip it for physical actions. It is not a duel or NE type 3. No cast row emitted.",
    },
    "DOS combat": {
        "DEX/reaction vs tactics": "1118B applies roster +1Ch to zero-based UPLEVEL word 3 -> live reaction +13Ah; UPLEVEL word 7 -> live tactics +142h. Runtime stage +35 maps reaction to Unit::strikeback; 530A2 uses both units' tactics for DOS physical hit, not a fixed DEX bonus or defender reaction substitution.",
        "forward hit (530A2, 53783, 5388D)": "d = attacker height - defender height; t = trunc((attacker tactics*(100+attacker terrain attack)-defender tactics*(100+defender terrain defense))/100) + 5*d + (10 if d>0 else 0) + mode bonus (5 for 2, 10 for 3). Base b=trunc(action[0Ch]*weapon_accuracy/100), bare-hand accuracy 90. If t<0 use trunc((450*b+100*t)/500); if t>0 use trunc((180*b+100*t)/200); else trunc(90*b/100). Clamp 1..99; subtract trunc(hit*defender weapon[16h]/100), apply defender ability bit 1 (x7/10), clamp 1..100, then status/equipment overrides. 521D5 is a separate path with 536FF HP-conditioned tactics and a final x12/10.",
        "forward damage (530A2, 53BB1, 5398D)": "53BB1 scales live attack by 18/10 or 14/10 for categories 1 or 2 (halved if defender +123h bit 3); otherwise live attack. Subtract live defense, multiply by (1000 + clamp(d,-8,4)*(250 if d>=0 else 125) + 10*(terrain attack-terrain defense) + proficiency)/1000, clamp to at least 1. Then multiply by (10+mode)/10 for categories 0..2, (8+mode)/10 for 3, (4+mode)/10 for 4; mode is 0/3/6. Multiply by action[0Bh]/10; apply attacker +123h bit 2 (add half), then DOS compression at 50/100/200/300 and add min(15, floor(DOS combat value/50)); 530A2 adds positive original height advantage. Use truncation toward zero at each signed division.",
    },
    "DAT6": "S1 57A86/315F2 use source class rows; runtime Battle::s1_terrain_effect uses appearance rows, Map::create uses KINDSP +16h for name offset",
    "appearance": "S1 57168/573C2 choose PMAN/EMAN; 1204E maps class to bank-relative sprite. Export concatenates PMAN then EMAN",
}

BLOCKERS = {
    "actions": "Ordinary action rows are layout candidates only; runtime still uses NE hit/damage, counter, range/elevation, action costs and feedback. DOS type 3 is retained in the audit only; spell execution and attack-exchange event handling are separate work.",
    "matchup": "DAT1 +18h holds 22 family entries with 31-byte stride (9 name bytes plus 22 category bytes). Local DAT1 at 3392 has physical source categories 0,0 / 0,0 for attacker/defender families 1,2 (53BB1/5398D); zero means no family adjustment, not no mode adjustment. source-actions.json does not contain this matrix. A 2x2 zero/neutral table is valid only after verifying DAT1; the builder omits it unless given --source-root.",
    "progression": "S1 class/level baselines are exported, but the runtime growth table, progression/promotion/inheritance, class abilities and ability/category labels are not adapted here. Branches and names are empty; report/promotion UI cannot be assumed to load.",
    "class_fields": "Proficiency scaling, kind attribute and spell training are not proven. Combat value uses a neutral 10/10 runtime multiplier, not an inferred DOS class coefficient. Other unmapped fields remain zero placeholders.",
    "items": "No S1 icons/help, impact sound, dodge modifier/rules, auto-equip rank or general role-based legality translation. For item 131 neither scoped family enables selector 3. Item 207's amount/range/effect is mapped; inventory, targeting parity and in-battle application are not verified.",
    "integration": "No stage records or campaign pack, no spells 50/51/59, shared pool, death-drop, reward, action-point policy or full S1 battle/AI rules. The existing packer reads the source-order DAT6; a caller must use the appearance-order DAT6 from this output, not the original input file.",
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def catalogue(entries, count, width, label):
    require(isinstance(entries, list) and len(entries) == count, f"Unexpected S1 {label} count")
    records = {}
    for i, entry in enumerate(entries, 1):
        raw = bytes(entry["source_record"])
        require(entry["source_id"] == i and len(raw) == width, f"Invalid S1 {label} record {i}")
        if label == "item":
            require(struct.unpack_from("<H", raw)[0] == i, f"S1 item {i} has the wrong embedded ID")
        records[i] = raw
    return records


def validate_appearances(appearances, prg_index):
    total = sum(BANK_COUNTS.values())
    require(len(prg_index) >= 2 and struct.unpack_from("<H", prg_index)[0] == total
            and len(prg_index) == 2 + total * 208, "Invalid S1 PRG group 1 appearance directory")
    expected = [(bank, relative, i) for i, (bank, relative) in enumerate(
        ((bank, relative) for bank, count in BANK_COUNTS.items() for relative in range(1, count + 1)), 1)]
    require([(a["bank"], a["source_appearance"], a["ne_appearance"]) for a in appearances] == expected,
            "S1 appearance catalogue does not match the PMAN/EMAN PRG layout")


def source_appearance(ident, bank):
    relative = s1.source_battle_appearance(ident, bank == "PMAN", BANK_COUNTS[bank])
    return relative + (0 if bank == "PMAN" else BANK_COUNTS["PMAN"])


def stage_slots(index, stage, classes, appearances, prg_index):
    require(index["format"] == "s1-first-battle-import-v1" and index["stage"] == stage["id"] == 1
            and index["source_stage"] == STAGE, "Expected the S1 first-battle index and stage")
    validate_appearances(appearances, prg_index)
    slots, owners, rows, referenced = {}, {}, [], set()
    bank = "PMAN"
    for slot, (unit, entry) in enumerate(zip(stage["units"], index["roster"], strict=True)):
        raw = bytes(unit["source_record"])
        require(len(raw) == 85, f"Invalid S1 roster record at slot {slot}")
        role, = struct.unpack_from("<H", raw)
        packed, = struct.unpack_from("<H", raw, 0x0E)
        ident = (packed - 1) // 10 + 1 if packed else 1
        if raw[0x38] in (2, 3):
            bank = "EMAN"
        key = ident, bank
        require(key in SLOTS, f"Unmapped S1 class/bank at roster slot {slot}: {key}")
        appearance = source_appearance(ident, bank)
        require(1 <= appearance <= CLASS_COUNT, f"PRG appearance {appearance} exceeds DAT6 row count")
        movement_type = classes[ident][0x0F]
        movement, = struct.unpack_from("<b", classes[ident], 0x13)
        require((unit["source_id"], unit["source_class"]) == (role, ident)
                and (entry["role"], entry["class"], entry["bank"], entry["prg_appearance"],
                     entry["movement"], entry["movement_type"]) == (role, ident, bank, appearance, movement, movement_type),
                f"S1 class/appearance index disagrees with roster slot {slot}")
        require(owners.setdefault(appearance, ident) == ident, f"PRG appearance {appearance} aliases distinct S1 classes")
        slots[key] = appearance
        referenced.update(x for x in struct.unpack_from("<6H", raw, 0x41) if x)
        drops = [x for x in struct.unpack_from("<4H", raw, 0x4D) if x]
        require(entry["source_drops"] == drops, f"S1 source drops disagree at roster slot {slot}")
        referenced.update(drops)
        rows.append({"slot": slot, "source_role": role, "source_class": ident, "bank": bank,
                     "class": appearance, "terrain_row": appearance, "source_terrain_row": ident})
    referenced.update(x for section in stage["sections"] if section["source_type"] == 4
                      for x in section["values"] if x > 0)
    require(set(slots) == SLOTS and set(owners.values()) == CLASSES, "Incomplete S1 first-battle class coverage")
    require(referenced == ITEM_LAYOUT.keys() and index["source_item_ids"] == sorted(referenced),
            "S1 first-battle item dependencies disagree with the supported set")
    return owners, rows


def campaign_stage_slots(stages, classes, appearances, prg_index, character_mapping=None):
    validate_appearances(appearances, prg_index)
    rosters, referenced, portraits, music = {}, set(), set(), set()
    for stage in stages:
        chapter = stage["id"]
        require(chapter not in rosters, f"Duplicate S1 campaign stage {chapter}")
        rows, stage_items, bank = [], set(), "PMAN"
        for slot, unit in enumerate(stage["units"]):
            raw = bytes(unit["source_record"])
            require(len(raw) == 85, f"Invalid S1 stage {chapter} roster slot {slot}")
            decoded = s1.source_unit(raw)
            ident, role, behavior = (decoded[key] for key in ("source_class", "source_id", "source_behavior"))
            require((unit["source_class"], unit["source_id"], unit["source_behavior"], tuple(unit["source_items"]))
                    == (ident, role, behavior, decoded["source_items"]) and ident in classes,
                    f"Invalid S1 stage {chapter} roster identity at slot {slot}")
            if behavior in (2, 3):
                bank = "EMAN"
            source_slot = source_appearance(ident, bank)
            row = classes[ident]
            drops = [item for item in struct.unpack_from("<4H", raw, 0x4D) if item]
            stage_items.update(decoded["source_items"])
            stage_items.update(drops)
            portraits.add(role or row[0x0A])
            rows.append({"slot": slot, "source_role": role, "source_class": ident, "bank": bank,
                         "source_appearance": source_slot, "source_terrain_row": ident,
                         "movement": struct.unpack_from("<b", row, 0x13)[0], "movement_type": row[0x0F],
                         "source_kill_xp": struct.unpack_from("<h", raw, 0x3F)[0], "source_drops": drops})
        stage_items.update(item for section in stage["sections"] if section["source_type"] == 4
                           for item in section["values"] if item > 0)
        require(all(0 <= item <= ITEM_COUNT for item in stage_items), f"S1 stage {chapter} references an invalid item")
        referenced.update(stage_items - {0})
        music.add(stage["source_header"]["music"])
        for event in stage["events"]:
            for line in event["lines"]:
                portraits.add(line["speaker"])
                music.update((line["music_before"], line["music_after"]))
        rosters[chapter] = rows

    total = len(appearances)
    owners, slots, aliases = {}, {}, {}
    for source_slot, ident in sorted({(row["source_appearance"], row["source_class"])
                                      for rows in rosters.values() for row in rows}):
        runtime = source_slot
        if source_slot in owners:
            runtime = total + len(aliases) + 1
            aliases[runtime] = source_slot
        owners[runtime] = ident
        slots[source_slot, ident] = runtime
    role_aliases = {}
    for rows in rosters.values():
        for row in rows:
            row["terrain_row"] = row["class"] = slots[row["source_appearance"], row["source_class"]]

    # Keep the original class slot available for NPCs and give each recruitable
    # role a private slot whose animation points at the workbook-selected visual.
    # A shared class slot cannot represent both the original male monk and the
    # female monk replacement without changing one of them globally.
    if character_mapping:
        for rows in rosters.values():
            for row in rows:
                mapped = character_mapping.get(str(row["source_role"]))
                if not mapped:
                    continue
                visual = int(mapped.get("visual_class_by_role", {}).get(
                    str(row["source_role"]), row["source_appearance"]))
                key = (row["source_role"], row["source_class"], visual)
                runtime = role_aliases.get(key)
                if runtime is None:
                    runtime = total + len(role_aliases) + 1
                    role_aliases[key] = runtime
                    aliases[runtime] = visual
                    owners[runtime] = row["source_class"]
                row["terrain_row"] = row["class"] = runtime

    return owners, rosters, aliases, sorted(referenced), sorted(i for i in portraits if i > 0), sorted(i for i in music if i > 0)


def campaign_prg_index(prg_index, aliases):
    count, = struct.unpack_from("<H", prg_index)
    start = 2 + count * 8
    directory, sequences = prg_index[2:start], prg_index[start:]
    require(len(sequences) == count * 200, "Invalid S1 PRG animation sequence extent")
    entries = tuple(sorted(aliases.items()))
    require(all(runtime == count + i and 1 <= source <= count
                for i, (runtime, source) in enumerate(entries, 1)), "Invalid S1 PRG appearance alias")
    return b"".join((struct.pack("<H", count + len(entries)), directory,
                     *(directory[8 * (source - 1):8 * source] for _, source in entries), sequences,
                     *(sequences[200 * (source - 1):200 * source] for _, source in entries)))


def kind_record(source, *, campaign=False):
    families = range(1, 23) if campaign else FAMILY_SELECTORS
    require(source[0x0E] in families and 0 < source[0x13] < 128,
            "Unmapped S1 family or base movement")
    record = bytearray(KIND_SIZE)
    name = source[:11].split(b"\0", 1)[0]
    record[:len(name)] = name
    # DOS 1D4B2 reads DAT1 class +0Ah when the unit has no role ID.
    record[13] = source[0x0A]
    record[14:16] = source[0x0B:0x0D]
    record[17:19] = source[0x0E:0x10]
    record[21] = source[0x13]
    record[0x21] = 10  # Neutral in the shared combat-value formula, which divides this factor by 10.
    return record


def source_action_rows(actions):
    ranges, records = actions["ranges"], [bytes(row) for row in actions["records"]]
    require(len(ranges) == CLASS_COUNT and len(records) == ACTION_COUNT and all(len(row) == 17 for row in records),
            "Invalid S1 DAT1 action catalogue extent")
    for ident, (first, count) in enumerate(ranges, 1):
        require(type(first) is int and type(count) is int and 0 <= first <= first + count <= len(records),
                f"Invalid S1 DAT1 action range for class {ident}")
    return ranges, records


def action_rows(actions, classes, story_only=()):
    ranges, records = source_action_rows(actions)
    translated, audit = {}, {}
    for ident in sorted(classes):
        first, count = ranges[ident - 1]
        if ident in story_only:
            translated[ident] = ()
            continue
        expected = {5: [1, 3], 18: [1, 2]}.get(ident, [1])
        require([row[0] for row in records[first:first + count]] == expected,
                f"Unexpected first-battle action types for S1 class {ident}")
        row = records[first]
        require(row[10:] == b"\x01\x0a\x64\0\0\0\0", f"Unmapped physical action payload for S1 class {ident}")
        name = row[1:10].split(b"\0", 1)[0].ljust(9, b"\0")
        body = name + row[10:13] + b"\1\1" + bytes(8)
        translated[ident] = (b"\1" + body, b"\2" + body)
        audit[ident] = [{"source_index": i, "source_row_hex": records[i].hex(" "),
                         "runtime_types": [1, 2] if i == first else []}
                        for i in range(first, first + count)]
    return translated, audit


def campaign_action_rows(actions, classes):
    ranges, records = source_action_rows(actions)
    translated, audit = {}, {}
    for ident in sorted(classes):
        first, count = ranges[ident - 1]
        translated[ident], audit[ident] = [], []
        for i in range(first, first + count):
            row = records[i]
            # DOS 2D594/3BF3C: type 1 works with any ordinary weapon;
            # type 4 is bow-only. Do not dispatch other DOS types as NE types.
            runtime_types = {1: range(1, 8), 4: (5,)}.get(row[0], ())
            name = row[1:10].split(b"\0", 1)[0].ljust(9, b"\0")
            start, end = (row[13], row[14]) if row[13] else (1, 1)
            if runtime_types:
                require(1 <= start <= end < 128, f"Invalid S1 standard action range for class {ident}")
                body = name + row[10:13] + bytes((start, end)) + bytes(8)
                translated[ident].extend(bytes((dispatch,)) + body for dispatch in runtime_types)
            audit[ident].append({"source_index": i, "source_row_hex": row.hex(" "), "runtime_types": list(runtime_types)})
    return translated, audit


def source_matchup(dat1, actions):
    require(len(dat1) >= 36 and s1.class_actions(dat1, CLASS_COUNT) == actions,
            "Original DAT1 and source-actions.json disagree")
    start, count = struct.unpack_from("<IH", dat1, 24)
    end, = struct.unpack_from("<I", dat1, 30)
    require(count == 22 and 36 <= start < end and end - start == count * (9 + count),
            "Unexpected S1 DAT1 matchup directory extent")
    return start, [list(dat1[i + 9:i + 9 + count]) for i in range(start, end, 9 + count)]


def matchup_table(dat1, actions, families=(1, 2)):
    start, source_rows = source_matchup(dat1, actions)
    rows = [[source_rows[a - 1][b - 1] for b in families] for a in families]
    # Only actual category zero is representable as a neutral NE adjustment here.
    require(not any(map(any, rows)), f"Non-neutral S1 matchup categories cannot be translated: {[value for row in rows for value in row]}")
    return bytes(max(families) ** 2), {"dat1_offset": start, "row_stride": 9 + len(source_rows), "source_families": list(families),
                                       "source_categories": rows, "runtime_adjustments": rows}


def promotion_slots(catalogue, chains, roster_owners, *, return_to_base=True):
    players = {row[0]: catalogue[row[0]]["ne_appearance_candidates"]["PMAN"] for row in chains}
    source_routes = {source: targets for source, *targets in chains}
    routes = {source: tuple(players[target] for target in targets) for source, targets in source_routes.items()}
    if return_to_base:
        successors = {target for targets in source_routes.values() for target in targets}
        roots = defaultdict(set)
        for root in source_routes.keys() - successors:
            pending, seen = [root], set()
            while pending:
                ident = pending.pop()
                if ident in seen:
                    continue
                seen.add(ident)
                targets = source_routes[ident]
                if not targets and ident != root:
                    roots[ident].add(root)
                pending.extend(targets)
        for ident, bases in roots.items():
            require(len(bases) == 1, f"Ambiguous S1 base class for terminal class {ident}")
            routes[ident] = (players[next(iter(bases))],)
    owners = dict(roster_owners)
    for ident, slot in players.items():
        require(owners.setdefault(slot, ident) == ident, f"S1 promotion slot collision: {slot}")
    return owners, {slot: routes[ident] for slot, ident in owners.items() if routes.get(ident)}


def install_growth(binary, pal, catalogue, owners, count):
    formulas, baselines = bytearray(), bytearray()

    def stat_order(row):
        hp, mp, sp, reaction, attack, defense, fencing, tactics = row
        return hp, mp, 0, attack, defense, reaction, tactics, sp, fencing

    for slot in range(1, count + 1):
        entry = catalogue.get(owners.get(slot))
        base, last = (stat_order(entry["source_levels"][i]) for i in (0, 9)) if entry else ((0,) * 9,) * 2
        for first, final in zip(base, last, strict=True):
            formulas.extend(struct.pack("<6h", 0, 1, final - first, 9, 0, 0))
        baselines.extend(struct.pack("<9h32x", *base))
    growth = struct.pack("<H", count) + formulas + baselines
    struct.pack_into("<II", pal, 904, len(binary) + 18, len(growth) + 18)
    return binary + growth


def kind_table(classes, owners, actions, matchup=b"", matchup_width=None, *, appearance_count=CLASS_COUNT,
               campaign=False, promotions=None, overrides=None):
    header = bytearray(34)
    branches = bytearray(appearance_count * 8)
    for slot, targets in (promotions or {}).items():
        require(1 <= slot <= appearance_count and len(targets) <= 8 and
                all(1 <= target <= appearance_count for target in targets), "Invalid S1 promotion branch")
        start = (slot - 1) * 8
        branches[start:start + len(targets)] = bytes(targets)
    records_at = len(header) + len(branches)
    matchup_at = records_at + appearance_count * KIND_SIZE
    actions_at = matchup_at + len(matchup)
    struct.pack_into("<IH", header, 0, len(header), appearance_count)
    struct.pack_into("<IH", header, 6, records_at, 0)  # No ability names.
    struct.pack_into("<IH", header, 12, records_at, 0)  # No category names.
    struct.pack_into("<IH", header, 18, records_at, appearance_count)
    families = matchup_width
    if families is None:
        families = max(classes[ident][0x0E] for ident in owners.values()) if owners and matchup else 0
    require(len(matchup) == families * families, "Invalid translated S1 matchup extent")
    struct.pack_into("<IH", header, 24, matchup_at, families)
    struct.pack_into("<I", header, 30, actions_at)
    overrides = overrides or {}
    records = [overrides.get(i, kind_record(classes[owners[i]], campaign=campaign) if i in owners
                              else bytes(KIND_SIZE)) for i in range(1, appearance_count + 1)]
    directory, payload, locations = bytearray(appearance_count * 4), [], {}
    for appearance, ident in sorted(owners.items()):
        action_override = overrides.get(("action", appearance))
        if action_override is not None:
            actions[ident] = action_override
        if ident not in locations:
            locations[ident] = len(payload)
            payload.extend(actions[ident])
        struct.pack_into("<HH", directory, (appearance - 1) * 4, locations[ident], len(actions[ident]))
    return b"".join([header, branches, *records, matchup, directory, *payload])


def item_record(ident, source, layout=ITEM_LAYOUT, families=(1, 2)):
    kind, use, reach = source[14:17]
    selector, effect = source[0x18:0x1A]
    require((kind, selector) == layout[ident], f"Unexpected S1 item {ident} type/selector")
    if ident == 207:
        require((use, reach, effect) == (1, 1, 8), "S1 item 207 is not the expected direct HP recovery item")
    else:
        require(use == effect == 0 and (reach > 0 if kind in range(1, 7) else reach == 0),
                f"Unmapped S1 item {ident} range/use/effect")
    record = bytearray(ITEM_SIZE)
    record[:2] = source[:2]
    name = source[2:14].split(b"\0", 1)[0]
    record[2:2 + len(name)] = name
    record[14:19] = source[14:19]
    if kind in range(1, 7):
        record[19] = source[0x13]
    if not use:
        record[21], record[24] = source[0x15], source[0x17]
    record[25] = 33 if ident == 207 else 0
    record[26:28] = source[0x1A:0x1C]
    mask = sum(1 << (family - 1) for family in families if selector in FAMILY_SELECTORS[family])
    struct.pack_into("<IH", record, 31, mask, 0x3F)
    return record


def item_table(items, layout=ITEM_LAYOUT, families=(1, 2)):
    records = [item_record(i, items[i], layout, families) if i in layout else bytes(ITEM_SIZE)
               for i in range(1, ITEM_COUNT + 1)]
    return struct.pack("<H", ITEM_COUNT) + b"".join(records)


def campaign_family_selectors(family):
    # DOS 2594C enables selector 11 for everybody and selector 7 outside 5..8.
    extras = {1: {4, 6, 8}, 2: {0, 6}, 3: {3}, 4: {1}, 5: {2, 10}, 6: {2, 10},
              7: {2, 9}, 8: {2, 9}, 9: {5}, 11: {4, 6, 8}, 13: {4, 6}, 14: {4, 6}}
    result = {11} | extras.get(family, set())
    if family not in (5, 6, 7, 8):
        result.add(7)
    if family in (2, 5, 6, 7, 8):
        result.add(12)
    return result


def campaign_item_table(items):
    records, unsupported = [], {}
    for ident in range(1, ITEM_COUNT + 1):
        source = items[ident]
        kind, usable, reach = source[14:17]
        selector, effect = source[24:26]
        require(1 <= kind <= 12 and usable in (0, 1) and 1 <= selector <= 14,
                f"Unexpected S1 campaign item layout at {ident}")
        record = bytearray(ITEM_SIZE)
        record[:2] = source[:2]
        record[2:14] = source[2:14].split(b"\0", 1)[0].ljust(12, b"\0")
        record[14] = kind
        record[16:19] = source[16:19]
        if kind <= 6:
            record[19] = source[19]
        if not usable:
            record[21], record[24] = source[21], source[23]
        # DOS 3BCF4: HP/MP capped recovery with a source amount, or 60 MP.
        runtime_effect = {6: 6, 8: 33, 11: 34}.get(effect) if usable else None
        if runtime_effect is not None:
            record[15], record[25] = usable, runtime_effect
        elif effect or usable:
            unsupported[ident] = {"source_type": kind, "direct_use": bool(usable),
                                  "source_effect": effect, "source_reach": reach}
        record[26:28] = source[26:28]
        # Role-specific exceptions cannot be stored in a static family mask.
        mask = sum(1 << (family - 1) for family in range(1, 23) if selector in campaign_family_selectors(family))
        struct.pack_into("<IH", record, 31, mask, 0x3F)
        records.append(record)
    return struct.pack("<H", ITEM_COUNT) + b"".join(records), unsupported


def terrain_table(movement, terrain, owners, *, appearance_count=CLASS_COUNT):
    stride, _, _ = TERRAIN_HEADER
    row_size = stride * 3
    names_at = 6 + CLASS_COUNT * row_size
    require(len(movement) == names_at + stride * 11 and struct.unpack_from("<3H", movement) == TERRAIN_HEADER,
            "Invalid S1 DAT6 terrain dimensions, source rows, or names")
    require(movement == s1.terrain_movement_table(terrain), "S1 DAT6 disagrees with original terrain export")
    rows = [movement[i:i + row_size] for i in range(6, names_at, row_size)]
    blocked = b"\xff\0\0" * stride
    return b"".join([movement[:6], *(rows[owners[i] - 1] if i in owners else blocked
                                    for i in range(1, appearance_count + 1)), movement[names_at:]])


def campaign_tables(load, read, source_root, hashes, classes, items, character_mapping=None):
    dat1, dat2, dat3 = s1.dat_entries(source_root, (1, 2, 3))
    hashes.update({f"original S1 DAT{i}": digest(data) for i, data in enumerate((dat1, dat2, dat3), 1)})
    for original, exported, label in ((s1.classes(dat1), classes, "classes"), (s1.items(dat2), items, "items")):
        require({row["source_id"]: bytes(row["source_record"]) for row in original} == exported,
                f"Original S1 and source-{label}.json disagree")
    terrain = load("source-terrain.json")
    require(all(terrain.get(key) == value for key, value in json.loads(json.dumps(
                s1.terrain_catalogue(dat3, CLASS_COUNT))).items()), "Original S1 DAT3 and source-terrain.json disagree")
    stage_data = (source_root / "STAGE.BIN").read_bytes()
    level_data = (source_root / "UPLEVEL.BIN").read_bytes()
    hashes.update({"original S1 STAGE.BIN": digest(stage_data), "original S1 UPLEVEL.BIN": digest(level_data)})
    levels = s1.level_baselines(level_data, CLASS_COUNT)
    stages = list(s1.stage_list(stage_data, 0xffff))
    require(tuple(stage["id"] for stage in stages) == CAMPAIGN_STAGES, "Original S1 campaign must have stages 1..52")
    for stage in stages:
        exported = load(f"source-stages/stage-{stage['id']}.json")
        stage_fields = json.loads(json.dumps({key: value for key, value in stage.items() if key != "units"}))
        require(all(exported.get(key) == value for key, value in stage_fields.items())
                and len(exported["units"]) == len(stage["units"]),
                f"Original S1 stage {stage['id']} header, roster extent, or script differs from export")
        for slot, (unit, candidate) in enumerate(zip(stage["units"], exported["units"], strict=True)):
            unit_fields = json.loads(json.dumps(unit))
            require(all(candidate.get(key) == value for key, value in unit_fields.items())
                    and candidate["source_base_stats"] == s1.unit_base_stats(unit, levels),
                    f"Original S1 stage {stage['id']} roster record {slot} differs from export")
    prg_index = read("prg-group-1.bin")
    appearances = load("source-appearances.json")
    banks = []
    for bank in BANK_COUNTS:
        resources = []
        for suffix in ("IND", "CEL"):
            name = f"{bank}.{suffix}"
            data = (source_root / name).read_bytes()
            hashes[f"original S1 {name}"] = digest(data)
            resources.append(data)
        banks.append((bank, *resources))
    original_index, original_frames, original_appearances = s1.battle_groups(banks)
    require(prg_index == original_index and read("prg-group-2.bin") == original_frames
            and appearances == original_appearances, "Original S1 appearance banks and export disagree")
    owners, rosters, aliases, references, portraits, music = campaign_stage_slots(
        stages, classes, appearances, prg_index, character_mapping)
    source_actions = load("source-actions.json")
    catalogue = {row["source_id"]: row for row in load("source-classes.json")}
    chains = s1.class_chains(dat1, CLASS_COUNT)["promotions"]
    require(json.loads(json.dumps(chains)) == load("source-class-chains.json")["promotions"] and
            all(row["source_levels"] == json.loads(json.dumps(levels[(ident - 1) * 10:ident * 10]))
                for ident, row in catalogue.items()), "Original S1 and exported promotion or level tables disagree")
    class_owners, promotions = promotion_slots(catalogue, chains, owners)
    portraits = sorted((set(portraits) | {classes[ident][0x0A] for ident in class_owners.values()}) - {0})
    media_index = {"source_portrait_ids": portraits, "source_music_ids": music}
    media = s1.first_battle_assets(source_root, media_index)
    actions, action_audit = campaign_action_rows(source_actions, set(class_owners.values()))
    offset, matchup = source_matchup(dat1, source_actions)
    width = len(matchup)
    count = len(appearances) + len(aliases)
    item_binary, unsupported_items = campaign_item_table(items)
    # DOS categories drive different attack paths; they are not signed NE bonuses.
    # Use a known neutral compatibility matrix so ordinary attack paths can load.
    overrides = {}
    generic_route_slots = {}
    dr_catalogue = None
    external_root = Path(__file__).resolve().parents[3]
    for bank, filename in (("DR", "dr"), ("NE", "ne")):
        path = external_root / filename / "KINDSP.BIN"
        if not path.is_file():
            continue
        raw = path.read_bytes()
        external_count = struct.unpack_from("<H", raw, 4)[0]
        record_at = struct.unpack_from("<I", raw, 18)[0]
        action_at = struct.unpack_from("<I", raw, 30)[0]
        ranges = [struct.unpack_from("<HH", raw, action_at + i * 4) for i in range(external_count)]
        external_actions = raw[action_at + external_count * 4:]
        if not character_mapping:
            continue
        if bank == "DR":
            dr_path = external_root / "S2NE" / "analysis" / "content-imports" / "dr" / "legacy-preview" / "classes.json"
            dr_catalogue = {row["source_id"]: row for row in json.loads(dr_path.read_text(encoding="utf-8-sig"))["records"]}
        for role, mapped in character_mapping.items():
            if mapped.get("bank") != bank:
                continue
            source_class = mapped.get("legacy_initial_class", mapped.get("initial_class"))
            runtime_class = int(mapped["initial_class"])
            visual = mapped.get("visual_class_by_role", {}).get(str(role))
            slots = [row["class"] for rows in rosters.values() for row in rows
                     if row["source_role"] == int(role) and row["source_class"] == source_class]
            if not slots or not visual or runtime_class > external_count:
                continue
            record = raw[record_at + (runtime_class - 1) * KIND_SIZE:record_at + runtime_class * KIND_SIZE]
            first, length = ranges[runtime_class - 1]
            action = external_actions[first * ACTION_SIZE:(first + length) * ACTION_SIZE]
            for slot in set(slots):
                overrides[slot] = record
                overrides[("action", slot)] = action
                if bank != "DR" or dr_catalogue is None:
                    continue
                route = dr_catalogue.get(runtime_class, {}).get("promotion_targets", [])
                target_slots = []
                for target in route:
                    if target == runtime_class:
                        target_slots.append(slot)
                        continue
                    key = (bank, target, visual)
                    target_slot = generic_route_slots.get(key)
                    if target_slot is None:
                        target_slot = count + len(generic_route_slots) + 1
                        generic_route_slots[key] = target_slot
                        target_record = raw[record_at + (target - 1) * KIND_SIZE:record_at + target * KIND_SIZE]
                        target_first, target_length = ranges[target - 1]
                        target_action = external_actions[target_first * ACTION_SIZE:(target_first + target_length) * ACTION_SIZE]
                        overrides[target_slot] = target_record
                        overrides[("action", target_slot)] = target_action
                        aliases[target_slot] = visual
                        class_owners[target_slot] = source_class
                    target_slots.append(target_slot)
                if target_slots:
                    promotions[slot] = tuple(target_slots)
    count += len(generic_route_slots)
    outputs = {"KINDSP.BIN": kind_table(classes, class_owners, actions, bytes(width ** 2), width,
                                        appearance_count=count, campaign=True, promotions=promotions,
                                        overrides=overrides),
               "ITEMSP.BIN": item_binary, "ITEMHLSP.BIN": b"\0\0",
               "s1-movement-table.bin": terrain_table(read("s1-movement-table.bin"), terrain, class_owners, appearance_count=count),
               "prg-group-1.bin": campaign_prg_index(prg_index, aliases)}
    blockers = BLOCKERS | {
        "progression": "Original fixed promotion routes use the shared runtime promotion rules; growth uses average DOS level gains. DOS spell inheritance and exact promotion stat rules are not adapted.",
        "actions": "Only DOS standard physical type 1 and bow-only type 4 are emitted. Other rows and ancillary modifiers are audit-only. S1 IDs are not equivalent to NE special weapon/class IDs; runtime attack/AI, shape, reaction and damage parity are not asserted.",
        "matchup": "Original 22x22 DOS category matrix retained in audit. Runtime adjustments are explicitly neutral for connectivity, not an NE or DOS balance table.",
        "items": "Original identities and basic fields are present. Only capped HP/MP recovery is adapted. Unmapped direct use is disabled; passive effects, item help/icons, auto-equip rank, and role-specific legality are not adapted.",
        "integration": "Force-win connectivity tables only. Requires S1 PRG, matching appearance-ordered DAT6, S1 portraits/music, and separately compiled stages. Shared NE shell UI/binaries are not produced here; spells, pools, drops, rewards and other S1 runtime rules are not implemented by these tables.",
    }
    report = {"format": "s1-campaign-tables-v1", "status": "connectivity-only", "stages": list(CAMPAIGN_STAGES),
              "source_sha256": hashes, "output_sha256": {key: digest(value) for key, value in outputs.items()},
              "stage_rosters": rosters, "appearance_to_source_class": dict(sorted(owners.items())),
              "appearance_aliases": aliases, "class_slot_owners": dict(sorted(class_owners.items())),
              "promotion_targets": promotions, "items": {item: item for item in sorted(items)},
              "referenced_item_ids": references, **media_index, "media_sha256": {name: digest(asset) for name, asset in media.items()},
              "unsupported_items": unsupported_items, "source_actions": action_audit,
              "matchup": {"dat1_offset": offset, "source_categories": matchup, "runtime_adjustments": "all zero"},
              "layout": {"appearance_slots": count, "item_slots": ITEM_COUNT,
                         "unsupported_slots": "Zeroed unused KINDSP rows and denied DAT6 costs (0xFF)."},
              "blockers": blockers}
    return outputs, report


def build(export, source_root=None, *, stage_three=False, full_campaign=False, character_mapping=None):
    require(not (stage_three and full_campaign), "Preview and full campaign are mutually exclusive")
    require(not full_campaign or source_root is not None, "Full S1 campaign requires the original source root")
    hashes = {}

    def read(name):
        data = (export / name).read_bytes()
        hashes[name] = digest(data)
        return data

    def load(name):
        return json.loads(read(name))

    classes = catalogue(load("source-classes.json"), CLASS_COUNT, 24, "class")
    items = catalogue(load("source-items.json"), ITEM_COUNT, 28, "item")
    if full_campaign:
        return campaign_tables(load, read, source_root, hashes, classes, items, character_mapping)
    owners, roster = stage_slots(load("first-battle/index.json"), load(STAGE), classes,
                                 load("source-appearances.json"), read("prg-group-1.bin"))
    layout = ITEM_LAYOUT
    story_only = set()
    if stage_three:
        require(source_root is not None, "Local preview requires verified DOS matchup data")
        for appearance, ident in {2: 2, 18: 18}.items():
            require(owners.setdefault(appearance, ident) == ident, "Stage 3 appearance collides with stage 1")
        layout = ITEM_LAYOUT | STAGE_THREE_ITEMS | INTERLUDE_ITEMS
        story_appearances = {3: 3, 7: 7, 8: 8, 13: 13, 19: 19, 32: 32, 65: 99}
        story_only = set(story_appearances.values())
        for appearance, ident in story_appearances.items():
            require(owners.setdefault(appearance, ident) == ident, "Interlude appearance collides with battle data")
    families = sorted({classes[ident][0x0E] for ident in owners.values()})
    combat_families = sorted({classes[ident][0x0E] for ident in owners.values() if ident not in story_only})
    source_actions = load("source-actions.json")
    actions, action_audit = action_rows(source_actions, set(owners.values()), story_only)
    matchup, matchup_audit = b"", None
    blockers = BLOCKERS.copy()
    if source_root is not None:
        dat1, = s1.dat_entries(source_root, [1])
        hashes["original S1 DAT1"] = digest(dat1)
        require(all(bytes(row["source_record"]) == classes[row["source_id"]]
                    for row in s1.classes(dat1)) and struct.unpack_from("<H", dat1, 22)[0] == CLASS_COUNT,
                "Original DAT1 and source-classes.json disagree")
        matchup, matchup_audit = matchup_table(dat1, source_actions, combat_families)
        blockers["matchup"] = (f"Verified neutral matchups for combat families {combat_families}. DOS attack scaling is not adapted.")
    width = max(combat_families) if matchup else 0
    outputs = {"KINDSP.BIN": kind_table(classes, owners, actions, matchup, width), "ITEMSP.BIN": item_table(items, layout, families),
               "s1-movement-table.bin": terrain_table(read("s1-movement-table.bin"), load("source-terrain.json"), owners)}
    report = {"format": "s1-first-battle-tables-v2", "status": "blocked-not-playable", "stage": 1,
              "source_sha256": hashes, "output_sha256": {key: digest(value) for key, value in outputs.items()},
              "roster": roster, "appearance_to_source_class": dict(sorted(owners.items())),
              "items": {ident: ident for ident in sorted(ITEM_LAYOUT)}, "field_evidence": FIELD_EVIDENCE,
              "source_actions": action_audit, "matchup": matchup_audit,
              "layout": {"appearance_slots": CLASS_COUNT, "item_slots": ITEM_COUNT,
                         "unsupported_slots": "Zeroed KINDSP/ITEMSP; denied terrain costs (0xFF) for unmapped appearances",
                         "ida": "analysis/ida/s1/SUPER.EXE.asm (IDA linear addresses)"},
              "blockers": blockers}
    return outputs, report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("export", type=Path, help="read-only local S1 export directory")
    parser.add_argument("output", type=Path, help="new staging directory outside the S1 installation")
    parser.add_argument("--source-root", type=Path, help="read-only original S1 installation; verify source tables")
    parser.add_argument("--full-campaign", action="store_true", help="stage all 52 chapters' connectivity tables")
    args = parser.parse_args()
    try:
        export, output = args.export.resolve(), args.output.resolve()
        source_root = args.source_root.resolve() if args.source_root is not None else None
        require(not output.is_relative_to(export.parent) and
                (source_root is None or not output.is_relative_to(source_root)),
                "Choose staging output outside the S1 input parent directory and original installation")
        outputs, report = build(export, source_root, full_campaign=args.full_campaign)
        output.mkdir()
        for name, data in outputs.items():
            (output / name).write_bytes(data)
        (output / "audit.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    except (OSError, KeyError, TypeError, ValueError, struct.error) as error:
        parser.error(str(error))
    if args.full_campaign:
        print(f"Staged S1 connectivity tables for {len(report['stages'])} chapters in {output}; see audit.json for blockers.")
    else:
        print(f"Staged 4 S1 classes in 5 appearance slots and 7 items in {output}; see audit.json for blockers.")


if __name__ == "__main__":
    main()
